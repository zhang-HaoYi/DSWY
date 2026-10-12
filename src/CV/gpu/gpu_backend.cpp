/**
 * @file gpu_backend.cpp
 * @brief CV GPU 后端实现
 *
 * 提供 GPU 加速的图像处理功能，包括：
 * - Lanczos 图像放大
 * - CAS 锐化
 * - 光流计算
 * - 运动补偿
 * - 帧混合
 *
 * 后端具体头文件在此编译单元中安全包含，不污染公有接口
 */

#define CV_FRAME_GPU_COMPILATION
#include "CV/gpu/gpu_backend_decl.h"

#include <rhi/rhi.h>
#include <rhi/compute_shader.h>
#include <rhi/active_device.h>
#include <rhi/force_register_all.h>
#include <message/print.hpp>

// 半精度转换工具单源（AI/CV 共享 core/fp16.h，禁双份实现——ρ² 单源同款）：
// float_to_half_bits / half_bits_to_float 原本内联于本文件（R2 光流链 rg16f 化），
// 已抽至该头供 AI 模块 fp16 混合精度与 CV 侧共用，数学逐 token 未改
#include "AI/neural_network/core/fp16.h"

// 后端具体头文件（仅在编译单元中可见，不暴露到公有头）
#ifdef _WIN32
#include <rhi/directx12/dx12_device.h>
#include <rhi/directx12/dx12_command.h>
#include <rhi/directx12/dx12_texture_staging.h>
#include <d3d12.h>
#endif

#include <rhi/opengl/gl_context.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <list>
#include <unordered_map>

namespace CV {
namespace gpu {

// ========== 纹理/staging 缓存（R3：LRU；R9：容量 64 + 中间纹理独立槽位段） ==========
// 位置说明：定义在 CV::gpu 命名空间（对应 gpu_backend_decl.h 的前置声明，
// 二者必须为同一类型），而非匿名命名空间——否则访问器经头文件声明返回的
// 是另一个不完整类型，传引用给匿名命名空间内的 impl 时类型不匹配

// 线程安全说明：GpuBackend（经 ComputeManager 单例）当前为单线程使用，
// 缓存不加锁；若将来多线程并发调用算子，须在调用侧串行化或为缓存加锁

// 极简 LRU 缓存：std::list 保序（队首 = 最近使用）+ unordered_map 索引。
// 命中即移到队首；容量超限淘汰队尾（最久未用）。值按 unique_ptr 持有，
// 淘汰即析构（纹理对象随其释放 GL/显存资源）
template <typename Key, typename Value>
class lru_cache {
public:
    explicit lru_cache(size_t capacity) : m_capacity(capacity) {}

    Value* find(const Key& key) {
        auto it = m_map.find(key);
        if (it == m_map.end()) return nullptr;
        m_items.splice(m_items.begin(), m_items, it->second);
        return &it->second->second;
    }

    template <typename Factory>
    Value& get_or_create(const Key& key, Factory&& make) {
        if (Value* hit = find(key)) return *hit;
        if (m_items.size() >= m_capacity) {
            m_map.erase(m_items.back().first);
            m_items.pop_back();
        }
        m_items.emplace_front(key, make());
        m_map.emplace(key, m_items.begin());
        return m_items.front().second;
    }

    void clear() {
        m_map.clear();
        m_items.clear();
    }

private:
    size_t m_capacity;
    std::list<std::pair<Key, Value>> m_items;
    std::unordered_map<Key, typename std::list<std::pair<Key, Value>>::iterator> m_map;
};

// 缓存键：w(20位) | h(20位) | 格式(8位) | 槽位(8位) 编码进 64 位。
// 槽位区分同一次调用内并存的资源（如光流 prev/curr 两张输入、warp 的
// flow/flow_back 两张输入），防止同尺寸同格式的多张纹理被复用为同一对象；
// 跨调用/跨算子同槽位复用安全（输出已读回、输入重新上传覆盖）。
// R9：槽位由 4 位扩为 8 位（0..255）——插帧中间纹理入缓存需要独立编码段
// （64 起逐层段、128 起逐中间帧段，见 make_layer_slot/make_frame_slot），
// 通用槽位段（0..15）编码不变
inline uint64_t make_tex_cache_key(int width, int height, rhi::texture_format format,
                                   uint32_t slot) {
    return (static_cast<uint64_t>(static_cast<uint32_t>(width) & 0xFFFFF) << 40) |
           (static_cast<uint64_t>(static_cast<uint32_t>(height) & 0xFFFFF) << 20) |
           (static_cast<uint64_t>(static_cast<uint32_t>(format) & 0xFF) << 8) |
           static_cast<uint64_t>(slot & 0xFF);
}

// LRU 容量（R9：8 → 32 → 64）：插帧合并中间纹理入缓存后，单次调用最大并存键数
// 40（levels==4、N=4、apply_median=true、occlusion_aware=true、low_res_backward=
// true 最坏情况，见 make_layer_slot/make_frame_slot/make_vis_slot/
// make_low_res_bwd_slot 处对照表；R1 前为 38，R1 新增反向整图流 + 中值输出 2 键）。
// 32 时余量仅 2，而缓存为全库共享——与其他算子
// （放大/CAS 等）混用时其残留键会挤占余量，可能把插帧在用对象驱逐出去；调用
// 中途触发 LRU 驱逐，被驱逐对象立即析构而后续批仍持有引用即悬垂（get_or_create
// 驱逐语义见 lru_cache）。64 = 插帧最大并存 40 键 + 其他算子残留余量；显存代价
// 可控：64 张 640×480 RGBA8 纹理上限约 100-150MB，可接受
constexpr size_t k_tex_cache_capacity = 64;

struct gpu_texture_cache {
    // GL 侧：RHI 纹理缓存（槽位 = 绑定点，0/1 为通用输入/输出；光流金字塔
    // refine 层另用 2 = initial_flow 输入、3 = refine 流输出；R9 起插帧中间
    // 纹理另用 64+/128+/160+（R10 可见性图）独立编码段，见 make_layer_slot/
    // make_frame_slot/make_vis_slot）
    lru_cache<uint64_t, std::unique_ptr<rhi::texture>> gl_textures{k_tex_cache_capacity};
#ifdef _WIN32
    // DX12 侧：staging 纹理缓存（槽位 = 绑定点<<1 | 读回位；读回位区分同
    // 绑定点的 upload/readback 两种 staging，见 acquire_dx12_staging；R9 起
    // 插帧中间纹理另用 64+/128+/160+（R10 可见性图）独立编码段）
    lru_cache<uint64_t, std::unique_ptr<rhi::directx12::dx12_texture_staging>>
        dx12_stagings{k_tex_cache_capacity};
#endif

    // shutdown 时统一清空（持有对象在 device 释放前析构）
    void clear() {
        gl_textures.clear();
#ifdef _WIN32
        dx12_stagings.clear();
#endif
    }
};

namespace {

// ========== 通用辅助函数（匿名命名空间） ==========

cv::Mat convert_to_rgba(const cv::Mat& input) {
    if (input.channels() == 3) {
        cv::Mat rgba;
        cv::cvtColor(input, rgba, cv::COLOR_BGR2RGBA);
        return rgba;
    } else if (input.channels() == 1) {
        cv::Mat rgba;
        cv::cvtColor(input, rgba, cv::COLOR_GRAY2RGBA);
        return rgba;
    }
    return input;
}

cv::Mat convert_back_from_rgba(const cv::Mat& output, int original_channels) {
    if (original_channels == 3) {
        cv::Mat bgr;
        cv::cvtColor(output, bgr, cv::COLOR_RGBA2BGR);
        return bgr;
    } else if (original_channels == 1) {
        cv::Mat gray;
        cv::cvtColor(output, gray, cv::COLOR_RGBA2GRAY);
        return gray;
    }
    return output;
}

// ========== R2 半精度转换工具（光流链 rg16f 化的 CPU 边界配对转换） ==========
//
// 光流中间纹理全链 rg32f → rg16f（FP16 存储，FP32 计算不变）：带宽减半。
// 公共 API 语义保持 CV_32FC2（compute_optical_flow 返回 / motion_compensate
// 接受），CPU 上传/读回边界处成对转换。
// 精度说明：半精度尾数 10 bit，光流值域 ±128px（金字塔有效搜索上限）远离
// half 溢出边界（65504）；±0.5 亚像素修正的量化步长约 0.0005px（2^-11），
// 位移误差 < 0.01px，质量可接受；着色器内累加（SAD/中值/一致性 err）仍为
// FP32，仅存储量化。

// float → IEEE 754 binary16（uint16 位型，RNE 舍入，含 denormal/inf/nan）
inline uint16_t float_to_half_bits(float value) {
    uint32_t x;
    std::memcpy(&x, &value, sizeof(x));
    const uint32_t sign = (x >> 16) & 0x8000u;
    const uint32_t exp32 = (x >> 23) & 0xFFu;
    const uint32_t man32 = x & 0x7FFFFFu;
    uint32_t h;
    if (exp32 == 0xFFu) {
        // inf → 0x7C00；nan → quiet nan 0x7E00（光流值域不会触达，防御性保留）
        h = 0x7C00u | ((man32 != 0u) ? 0x0200u : 0u);
    } else {
        const int32_t e = static_cast<int32_t>(exp32) - 127 + 15;
        if (e >= 31) {
            h = 0x7C00u; // 溢出 → inf
        } else if (e > 0) {
            // 规格数：RNE（舍入位 + 偶数规则），进位溢出到指数截断后为 inf，可接受
            uint32_t man = man32 >> 13;
            const uint32_t rest = man32 & 0x1FFFu;
            if (rest > 0x1000u || (rest == 0x1000u && (man & 1u) != 0u)) ++man;
            h = (static_cast<uint32_t>(e) << 10) | man;
        } else if (e >= -10) {
            // 半精度 denormal（R2 修复轮）：值 = full × 2^(E-23)（full = 隐含 1
            // 补回的 24bit 尾数，E = e-15），目标 man10 = 值 / 2^-24
            // = full >> (14 - e)，RNE 舍入；
            // 本分支域 e ∈ [-10, 0] 保证 shift = 14-e ∈ [14, 24] < 32，无移位 UB；
            // 下溢（e < -10，值 < 2^-25）在 else 分支返回 ±0；
            // 进位边界：e=0（值域 [2^-15, 2^-14)）时商最大 1023，RNE 进位得
            // 1024 = 0x0400——恰为最小规格化数位型（指数 1、尾数 0），自然连续
            // 无需特判，不会溢回 0x0000（dm 以 uint32 参与进位后才截断位型）
            const int32_t shift_signed = 14 - e;
            if (shift_signed <= 0 || shift_signed >= 32) {
                h = 0u; // 防御：本分支域不可达，保守返回 ±0
            } else {
                const uint32_t shift = static_cast<uint32_t>(shift_signed);
                const uint32_t full = man32 | 0x800000u;
                const uint32_t man = full >> shift;
                const uint32_t rest = full & ((1u << shift) - 1u);
                const uint32_t half = 1u << (shift - 1u);
                uint32_t dm = man;
                if (rest > half || (rest == half && (man & 1u) != 0u)) ++dm;
                h = dm; // dm ≤ 1024：进位到 0x0400 即最小规格化数，位型正确
            }
        } else {
            h = 0u; // 下溢 → ±0
        }
    }
    return static_cast<uint16_t>(sign | h);
}

// IEEE 754 binary16（uint16 位型）→ float（含 denormal 规格化/inf/nan）
inline float half_bits_to_float(uint16_t h) {
    const uint32_t sign = (static_cast<uint32_t>(h) & 0x8000u) << 16;
    const uint32_t exp = (static_cast<uint32_t>(h) >> 10) & 0x1Fu;
    const uint32_t man = static_cast<uint32_t>(h) & 0x03FFu;
    uint32_t bits;
    if (exp == 0u) {
        if (man == 0u) {
            bits = sign; // ±0
        } else {
            // denormal 规格化：左移至隐含 1（bit10）浮出，指数 = e + 114
            int32_t e = -1;
            uint32_t m = man;
            while ((m & 0x0400u) == 0u) { m <<= 1; --e; }
            bits = sign | (static_cast<uint32_t>(e + 114) << 23) |
                   ((m & 0x03FFu) << 13);
        }
    } else if (exp == 31u) {
        bits = sign | 0x7F800000u | (man << 13); // inf/nan
    } else {
        bits = sign | ((exp - 15u + 127u) << 23) | (man << 13);
    }
    float out;
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

// CV_32FC2 → CV_16FC2（上传前转半精度；连续内存逐分量转换，
// 非连续 Mat 先 clone 连续化——逐分量裸指针遍历依赖行连续布局）
inline cv::Mat convert_flow_to_half(const cv::Mat& flow) {
    const cv::Mat src = flow.isContinuous() ? flow : flow.clone();
    cv::Mat half_flow(src.rows, src.cols, CV_16FC2);
    const int total = src.rows * src.cols * 2;
    const float* src_ptr = src.ptr<float>();
    uint16_t* dst = reinterpret_cast<uint16_t*>(half_flow.data);
    for (int i = 0; i < total; ++i) {
        dst[i] = float_to_half_bits(src_ptr[i]);
    }
    return half_flow;
}

// CV_16FC2 → CV_32FC2（读回后转单精度，恢复公共 API 语义；
// 非连续 Mat 先 clone 连续化——逐分量裸指针遍历依赖行连续布局）
inline cv::Mat convert_flow_to_float(const cv::Mat& half_flow) {
    const cv::Mat src = half_flow.isContinuous() ? half_flow : half_flow.clone();
    cv::Mat flow(src.rows, src.cols, CV_32FC2);
    const int total = src.rows * src.cols * 2;
    const uint16_t* src_ptr = reinterpret_cast<const uint16_t*>(src.data);
    float* dst = flow.ptr<float>();
    for (int i = 0; i < total; ++i) {
        dst[i] = half_bits_to_float(src_ptr[i]);
    }
    return flow;
}

// ========== R9 中间纹理缓存槽位编码（GL/DX12 共用，对照表） ==========
// 通用槽位段（既有，互不重叠）：DX12 slot = 绑定点<<1|读回位（0..7）；GL slot =
// 绑定点（0..3）。R9 起插帧中间纹理入缓存，从两个独立编码段取槽位：
// 【R2 单算专用段】16..63 空闲带（DX12 单算光流层间 GPU 链）：flow_out L0
//   readback = 44、flow_out 上层 = 48+l（48..51）、init_flow = 52+l（52..54）；
//   与通用段 0..15、逐层段 64+ 互不重叠，且读回型/上传型不同槽位，规避
//   同键不同 staging 类型的冲突
//
// 【逐层段】slot = 64 + level*16 + direction*8 + kind*2 + readback
//   level 0..3（金字塔层索引）、direction 0=正向/1=反向、readback 恒 0（全 upload 型），
//   kind：0=层帧输入(rgba8)、1=层流输出(rg16f)、2=refine 初值(rg16f)、
//   3=median 输出(rg16f)（R2 光流链全链 rg32f→rg16f 半精度）
//   实际占用：kind0 仅 level 1..2（L0 帧即 prev/curr，走通用段槽位 0/2）、
//   kind1 level 0..2、kind2 level 0..levels-2、kind3 仅 level 0（整图，median 仅 L0 做）
// 【逐中间帧段】slot = 128 + index*8 + kind*4 + direction
//   index 0..3（中间帧索引，N = factor-1）、
//   kind：0=warp 输出(rgba8 upload)、1=blend 输出(rgba8 readback 型)；
//   direction：0=warp prev(正向)/1=warp curr(反向)，blend 无方向恒 0
//   （warp/blend 输出整图尺寸、w/h 参与键天然区分于逐层段各层尺寸）
// 【可见性图段】slot = 160 + kind（R10，R13 起两槽位均为单张 rg32f：
//   kind 0=visMap 原始输出（⑦½ 一致性批写）、kind 1=visMap 中值输出（⑦¾
//   vis 中值批写、遮挡 blend 读）——R13 由「两张 r32f 正反各一」改为
//   「正反两通道打包进单张 rg32f」以复用 flow_median 算子，槽位语义随之
//   从 direction 改为 kind，占用 160..161 不变，与通用段 0..15、逐层段
//   64..126、逐帧段 128..157 互不重叠）
//
// 最大并存键数验证（levels==4、N=4、apply_median=true、occlusion_aware=true
// 最坏组合，R13；R1 low_res_backward=true 再 +2：反向整图流 + 反向中值输出）：
//   prev/curr 2（通用段）+ 层帧 6 + 层流 8 + 初值 6 + median 2 + warp 8 + blend 4
//   + vis 2（visMap 原始/中值各 1）+ R1 低分辨率反向流 2
//   = 40 < LRU 容量 64 ✓（levels==3 → 34；levels==2 → 28；levels==1 → 20；
//   apply_median=false 再 -2；occlusion_aware=false 再 -2；N=1 → 31；
//   各槽位值域 64..127 / 128..157 / 160..161 / 164..165 与通用段 0..15 互不
//   重叠，不冲突）
// N > 4（factor > 5，公开 API 未设上限）：index 超出逐帧段编码范围，且总键数
//   将超容量 → 逐帧输出退回局部持有（R7 行为），逐层纹理仍入缓存（数量与 N 无关）
inline uint32_t make_layer_slot(uint32_t level, uint32_t direction, uint32_t kind) {
    return 64u + level * 16u + direction * 8u + kind * 2u;
}
inline uint32_t make_frame_slot(uint32_t index, uint32_t kind, uint32_t direction) {
    return 128u + index * 8u + kind * 4u + direction;
}
// 可见性图段入口（R10，R13 起参数语义为 kind：0=visMap 原始输出、1=visMap
// 中值输出，均为单张 rg32f 整图尺寸——正反两通道打包 x=vis_fwd/y=vis_bwd）
inline uint32_t make_vis_slot(uint32_t kind) {
    return 160u + kind;
}
// 【低分辨率反向流段】（R1）：slot = 164 + kind，仅 DX12 合并插帧
// low_res_backward=true 且 multi_level 时占用——
//   kind 0 = flow_bwd_full（反向整图流 rg32f，顶层 full-search 输出一次
//           upsample 到整图，替代反向逐层链）；
//   kind 1 = flow_bwd_median（apply_median 时对 flow_bwd_full 的中值输出，
//           warp 反向分支/一致性批读）
// 与通用段 0..15、逐层段 64..127、逐帧段 128..157、可见性段 160..161 互不重叠
inline uint32_t make_low_res_bwd_slot(uint32_t kind) {
    return 164u + kind;
}
// 逐帧输出入缓存的中帧数上限（index 0..3 对应槽位 128..157；N 超限走局部持有）
constexpr size_t k_max_cached_middle_frames = 4;

// 取 GL 缓存纹理（RHI 纹理路径）：命中复用，未命中经 device 创建
// storage 用途纹理；返回引用供 bind_storage_image 取 unique_ptr 地址
std::unique_ptr<rhi::texture>& acquire_gl_texture(gpu_texture_cache& cache,
                                                  rhi::device* device,
                                                  int width, int height,
                                                  rhi::texture_format format,
                                                  uint32_t binding) {
    const uint64_t key = make_tex_cache_key(width, height, format, binding);
    return cache.gl_textures.get_or_create(key, [&]() {
        rhi::extents3d extents{static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1};
        return device->create_texture(rhi::texture_type::texture_2d, format, extents,
                                      1, 1, rhi::texture_usage::storage);
    });
}

#ifdef _WIN32
// 取 DX12 缓存 staging（显式槽位版，R9 中间纹理编码段入口）：命中复用未命中
// 新建；复用前提：upload staging 上次使用后已归位 COMMON（见 record_retire_upload），
// readback 型则要求上次 record_download 闭环归位 COMMON。返回对象引用（缓存持有
// unique_ptr，生命周期覆盖调用栈）
rhi::directx12::dx12_texture_staging& acquire_dx12_staging_slot(
    gpu_texture_cache& cache, ID3D12Device* d3d12_device,
    int width, int height, rhi::texture_format format, uint32_t slot, bool readback) {
    const uint64_t key = make_tex_cache_key(width, height, format, slot);
    return *cache.dx12_stagings.get_or_create(key, [&]() {
        rhi::directx12::texture_staging_desc desc;
        desc.width = static_cast<uint32_t>(width);
        desc.height = static_cast<uint32_t>(height);
        desc.format = format;
        desc.staging_type = readback ? rhi::directx12::texture_staging_type::readback
                                     : rhi::directx12::texture_staging_type::upload;
        return std::make_unique<rhi::directx12::dx12_texture_staging>(d3d12_device, desc);
    });
}

// 取 DX12 缓存 staging（通用段入口，槽位 = 绑定点<<1 | 读回位），转发显式槽位版。
// 调用侧 auto& 直接推导为 dx12_texture_staging&，upload/record/readback 无需再解一层
rhi::directx12::dx12_texture_staging& acquire_dx12_staging(
    gpu_texture_cache& cache, ID3D12Device* d3d12_device,
    int width, int height, rhi::texture_format format, uint32_t binding, bool readback) {
    return acquire_dx12_staging_slot(cache, d3d12_device, width, height, format,
                                     (binding << 1) | (readback ? 1u : 0u), readback);
}
#endif

// ========== Tile 切分规划（R2：大图 dispatch 组数保护） ==========

// 纹理边长硬上限（两个后端共用；DX12 保留纹理上限）
// 注意：tile 切分只解决 dispatch 组数与单次提交粒度，不解决纹理创建上限，
// 超纹理上限仍硬拒绝回退 CPU（最后防线）
constexpr int k_max_texture_dimension = 16384;

// 保守单 tile 边长上限：16×16 本地组下单 tile 仅 ceil(2048/16)=128 组，
// 远低于 GL_MAX_COMPUTE_WORK_GROUP_COUNT（Y 常见 65535），
// 设备组数上限未知（0）时亦绝对安全
constexpr int k_conservative_tile_dim = 2048;

// Tile 网格规划结果：tile_w/tile_h 为单 tile 边长（≤ 上限），
// tiles_x/tiles_y 为两方向 tile 数（边缘 tile 实际尺寸由调用方取 min 收缩）
struct tile_grid {
    int tile_w = 0;
    int tile_h = 0;
    int tiles_x = 0;
    int tiles_y = 0;
};

// 按上限 max_tile_dim 规划覆盖 width×height 的 tile 网格
// （上限异常 ≤ 0 时回退整图单 tile，行为退化为整图一次 dispatch）
tile_grid make_tile_grid(int width, int height, int max_tile_dim) {
    tile_grid grid;
    grid.tile_w = (max_tile_dim > 0) ? std::min(max_tile_dim, width) : width;
    grid.tile_h = (max_tile_dim > 0) ? std::min(max_tile_dim, height) : height;
    grid.tiles_x = (grid.tile_w > 0) ? (width + grid.tile_w - 1) / grid.tile_w : 1;
    grid.tiles_y = (grid.tile_h > 0) ? (height + grid.tile_h - 1) / grid.tile_h : 1;
    return grid;
}

// 单方向 tile 边长上限：保守 2048 与纹理上限取小，设备上报的调度组数上限
// （max_compute_work_group_count，0=未知）非零时再按 组数×本地组 收紧一次
// （X/Y 两个有效轴都检查）；local_size 须与 create_pipelines 的本地组一致
inline int make_max_tile_dim(const rhi::device* device, int local_size, int texture_cap) {
    int tile_dim = std::min(k_conservative_tile_dim,
                            texture_cap > 0 ? texture_cap : k_max_texture_dimension);
    if (device) {
        const rhi::device_info info = device->get_device_info();
        for (int axis = 0; axis < 2; ++axis) {
            const uint32_t count = info.max_compute_work_group_count[axis];
            if (count > 0) {
                tile_dim = std::min(tile_dim, static_cast<int>(count) * local_size);
            }
        }
    }
    return std::max(tile_dim, 1);
}

// 查询 GL 最大纹理边长（GL_MAX_TEXTURE_SIZE；查询失败按共用上限兜底）
inline int query_gl_max_texture_size() {
    GLint max_size = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_size);
    return max_size > 0 ? max_size : k_max_texture_dimension;
}

// ========== Push Constants 构造（GL/DX12 共用，按各自 HLSL cbuffer b0 布局） ==========

// float 按位拷入 uint32_t（根常量/推送常量为原始 32 位值复制，浮点参数须位转换）
inline uint32_t float_to_bits(float value) {
    static_assert(sizeof(float) == sizeof(uint32_t), "float 须为 32 位");
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

// UpscaleParams（cbuffer b0）共 9 个 int：5 个窗口参数 + 4 个 tile 参数
// （追加在尾部），顺序与 HLSL cbuffer 声明严格一致
inline std::vector<uint32_t> make_upscale_push_constants(
    int src_width, int src_height, int dst_width, int dst_height, int window_size,
    int tile_offset_x, int tile_offset_y, int tile_end_x, int tile_end_y) {
    return {
        static_cast<uint32_t>(src_width),
        static_cast<uint32_t>(src_height),
        static_cast<uint32_t>(dst_width),
        static_cast<uint32_t>(dst_height),
        static_cast<uint32_t>(window_size),
        static_cast<uint32_t>(tile_offset_x),
        static_cast<uint32_t>(tile_offset_y),
        static_cast<uint32_t>(tile_end_x),
        static_cast<uint32_t>(tile_end_y)
    };
}

// FlowParams（cbuffer b0）共 9 个：width/height/block_size + 4 个 tile 参数
// （7 个 int 在前），max_disp（float，按位拷入）+ flow_subpixel（int 0/1，
// R11 亚像素抛物线拟合开关）收尾
inline std::vector<uint32_t> make_flow_push_constants(
    int width, int height, int block_size, float max_disp,
    int tile_offset_x, int tile_offset_y, int tile_end_x, int tile_end_y,
    bool flow_subpixel = true) {
    return {
        static_cast<uint32_t>(width),
        static_cast<uint32_t>(height),
        static_cast<uint32_t>(block_size),
        static_cast<uint32_t>(tile_offset_x),
        static_cast<uint32_t>(tile_offset_y),
        static_cast<uint32_t>(tile_end_x),
        static_cast<uint32_t>(tile_end_y),
        float_to_bits(max_disp),
        static_cast<uint32_t>(flow_subpixel ? 1 : 0)
    };
}

// FlowRefineParams（cbuffer b0，R4）共 10 个 int：width/height/block_size/
// search_radius + 4 个 tile 参数 + flow_subpixel（R11 亚像素拟合开关 0/1）
// + refine_static_skip（R1 静态像素跳过开关 0/1）收尾，顺序与 HLSL cbuffer
// 声明及 GLSL push_constant_1_0..1_9 严格一致
inline std::vector<uint32_t> make_flow_refine_push_constants(
    int width, int height, int block_size, int search_radius,
    int tile_offset_x, int tile_offset_y, int tile_end_x, int tile_end_y,
    bool flow_subpixel = true, bool refine_static_skip = true) {
    return {
        static_cast<uint32_t>(width),
        static_cast<uint32_t>(height),
        static_cast<uint32_t>(block_size),
        static_cast<uint32_t>(search_radius),
        static_cast<uint32_t>(tile_offset_x),
        static_cast<uint32_t>(tile_offset_y),
        static_cast<uint32_t>(tile_end_x),
        static_cast<uint32_t>(tile_end_y),
        static_cast<uint32_t>(flow_subpixel ? 1 : 0),
        static_cast<uint32_t>(refine_static_skip ? 1 : 0)
    };
}

// FlowUpsampleParams（cbuffer b0，R5）共 8 个 int：上层/本层尺寸 + 4 个 tile
// 参数（无 float 参数），顺序与 flow_upsample_shader.h 的 HLSL cbuffer
// 声明及 GLSL push_constant_1_0..1_7 严格一致（GL/DX12 共用）
inline std::vector<uint32_t> make_flow_upsample_push_constants(
    int src_width, int src_height, int dst_width, int dst_height,
    int tile_offset_x, int tile_offset_y, int tile_end_x, int tile_end_y) {
    return {
        static_cast<uint32_t>(src_width),
        static_cast<uint32_t>(src_height),
        static_cast<uint32_t>(dst_width),
        static_cast<uint32_t>(dst_height),
        static_cast<uint32_t>(tile_offset_x),
        static_cast<uint32_t>(tile_offset_y),
        static_cast<uint32_t>(tile_end_x),
        static_cast<uint32_t>(tile_end_y)
    };
}

// FlowMedianParams（cbuffer b0，R8）共 6 个 int：流场尺寸 + 4 个 tile 参数
// （无 float 参数），顺序与 flow_median_shader.h 的 HLSL cbuffer 声明及
// GLSL push_constant_1_0..1_5 严格一致（GL/DX12 共用）
inline std::vector<uint32_t> make_flow_median_push_constants(
    int width, int height,
    int tile_offset_x, int tile_offset_y, int tile_end_x, int tile_end_y) {
    return {
        static_cast<uint32_t>(width),
        static_cast<uint32_t>(height),
        static_cast<uint32_t>(tile_offset_x),
        static_cast<uint32_t>(tile_offset_y),
        static_cast<uint32_t>(tile_end_x),
        static_cast<uint32_t>(tile_end_y)
    };
}

// FlowConsistencyParams（cbuffer b0，R10）共 6 个 int：流场/可见性图尺寸 +
// 4 个 tile 参数（无 float 参数），顺序与 flow_consistency_shader.h 的
// HLSL cbuffer 声明及 GLSL push_constant_1_0..1_5 严格一致（GL/DX12 共用）
inline std::vector<uint32_t> make_flow_consistency_push_constants(
    int width, int height,
    int tile_offset_x, int tile_offset_y, int tile_end_x, int tile_end_y) {
    return {
        static_cast<uint32_t>(width),
        static_cast<uint32_t>(height),
        static_cast<uint32_t>(tile_offset_x),
        static_cast<uint32_t>(tile_offset_y),
        static_cast<uint32_t>(tile_end_x),
        static_cast<uint32_t>(tile_end_y)
    };
}

// BlendOcclusionParams（cbuffer b0，R10）共 9 个：width/height + 4 个 tile
// 参数（6 个 int 在前），time_ratio（float，按位拷入）+ hole_filling/
// edge_aware_blend（int 0/1，R3 空洞填充/边缘感知软切换开关）收尾；与
// frame_blend_occlusion_shader.h 的 cbuffer / push_constant_1_0..1_8 布局
// 严格一致（vis 权重由着色器按可见性图自算，仅传 t 与两开关）
inline std::vector<uint32_t> make_blend_occlusion_push_constants(
    int width, int height, float time_ratio,
    int tile_offset_x, int tile_offset_y, int tile_end_x, int tile_end_y,
    bool hole_filling = true, bool edge_aware_blend = true) {
    return {
        static_cast<uint32_t>(width),
        static_cast<uint32_t>(height),
        static_cast<uint32_t>(tile_offset_x),
        static_cast<uint32_t>(tile_offset_y),
        static_cast<uint32_t>(tile_end_x),
        static_cast<uint32_t>(tile_end_y),
        float_to_bits(time_ratio),
        static_cast<uint32_t>(hole_filling ? 1 : 0),
        static_cast<uint32_t>(edge_aware_blend ? 1 : 0)
    };
}

// ========== 光流粗到细金字塔辅助（R4，GL/DX12 两 impl 共用） ==========

// refine 层局部搜索半径（像素）：初值邻域 ±radius 内取 SAD 最小
constexpr int k_flow_refine_search_radius = 2;

// 金字塔单层最小边长：低于此值继续减层（着色器 8×8 本地组 + block 8 的实用下限）
constexpr int k_flow_min_level_dim = 32;

// 层数决策：先 clamp 到 [1, 4]，再按"最粗层每维 ≥ k_flow_min_level_dim"收缩。
// 层 l 尺寸 = 层 l-1 尺寸 pyrDown（(d+1)/2），与 build_pyramid 实际构造一致
inline int make_pyramid_levels(int requested, int width, int height) {
    int levels = std::clamp(requested, 1, 4);
    while (levels > 1) {
        int coarse_w = width;
        int coarse_h = height;
        for (int i = 0; i < levels - 1; ++i) {
            coarse_w = (coarse_w + 1) / 2;
            coarse_h = (coarse_h + 1) / 2;
        }
        if (coarse_w >= k_flow_min_level_dim && coarse_h >= k_flow_min_level_dim) break;
        --levels;
    }
    return levels;
}

// 块匹配块边长 clamp（R1）：config.block_size 参数化（R1 前硬编码 8），
// 非法值（<4、>16 或奇数）回退 8；full-search 与 refine 共用同一 clamp 结果，
// 保证同一调用内两着色器块窗口一致
inline int make_block_size(int requested) {
    if (requested < 4 || requested > 16 || (requested % 2) != 0) return 8;
    return requested;
}

// 构造 RGBA 金字塔各层：层 0 = 原图，层 l = 上一层 cv::pyrDown（支持 CV_8UC4）
inline std::vector<cv::Mat> build_pyramid(const cv::Mat& rgba0, int levels) {
    std::vector<cv::Mat> layers;
    layers.reserve(static_cast<size_t>(levels));
    layers.push_back(rgba0);
    for (int l = 1; l < levels; ++l) {
        cv::Mat down;
        cv::pyrDown(layers.back(), down);
        layers.push_back(std::move(down));
    }
    return layers;
}

// WarpParams（cbuffer b0）共 7 个：width/height + 4 个 tile 参数（6 个 int 在前），
// time_ratio（float，按位拷入）收尾
inline std::vector<uint32_t> make_warp_push_constants(
    int width, int height, float time_ratio,
    int tile_offset_x, int tile_offset_y, int tile_end_x, int tile_end_y) {
    return {
        static_cast<uint32_t>(width),
        static_cast<uint32_t>(height),
        static_cast<uint32_t>(tile_offset_x),
        static_cast<uint32_t>(tile_offset_y),
        static_cast<uint32_t>(tile_end_x),
        static_cast<uint32_t>(tile_end_y),
        float_to_bits(time_ratio)
    };
}

// BlendParams（cbuffer b0）共 9 个：width/height + 4 个 tile 参数（6 个 int 在前），
// weight1/weight2（float，按位拷入）+ hole_filling（int 0/1，R3 空洞填充开关）
// 收尾
inline std::vector<uint32_t> make_blend_push_constants(
    int width, int height, float weight1, float weight2,
    int tile_offset_x, int tile_offset_y, int tile_end_x, int tile_end_y,
    bool hole_filling = true) {
    return {
        static_cast<uint32_t>(width),
        static_cast<uint32_t>(height),
        static_cast<uint32_t>(tile_offset_x),
        static_cast<uint32_t>(tile_offset_y),
        static_cast<uint32_t>(tile_end_x),
        static_cast<uint32_t>(tile_end_y),
        float_to_bits(weight1),
        float_to_bits(weight2),
        static_cast<uint32_t>(hole_filling ? 1 : 0)
    };
}

// SharpenParams（cbuffer b0）共 8 个：width/height + 4 个 tile 参数（6 个 int 在前），
// sharpness/contrast（float，按位拷入）收尾；与 cas_sharpen_shader.h 的
// cbuffer / push_constant_1_0..1_7 布局严格一致
inline std::vector<uint32_t> make_sharpen_push_constants(
    int width, int height, float sharpness, float contrast,
    int tile_offset_x, int tile_offset_y, int tile_end_x, int tile_end_y) {
    return {
        static_cast<uint32_t>(width),
        static_cast<uint32_t>(height),
        static_cast<uint32_t>(tile_offset_x),
        static_cast<uint32_t>(tile_offset_y),
        static_cast<uint32_t>(tile_end_x),
        static_cast<uint32_t>(tile_end_y),
        float_to_bits(sharpness),
        float_to_bits(contrast)
    };
}

// ========== OpenGL 后端实现 ==========

cv::Mat upscale_opengl_impl(rhi::device* device,
                             rhi::compute_shader_dispatcher* lanczos_dispatcher,
                             gpu_texture_cache& cache,
                             const cv::Mat& input, int dst_width, int dst_height,
                             const CV::scaling::config& config) {
    if (input.empty() || dst_width <= 0 || dst_height <= 0) return cv::Mat();

    // 纹理尺寸硬上限检查（tile 切分不解决纹理创建上限，超限回退 CPU）
    const int max_texture_dim = query_gl_max_texture_size();
    if (dst_width > max_texture_dim || dst_height > max_texture_dim ||
        input.cols > max_texture_dim || input.rows > max_texture_dim) {
        print(MES::_war, "<CV_GPU> 图像尺寸超过GL纹理上限(" + std::to_string(max_texture_dim) +
              ")，回退到CPU处理: " + std::to_string(dst_width) + "x" + std::to_string(dst_height));
        return cv::Mat();
    }

    cv::Mat rgba = convert_to_rgba(input);
    int original_channels = input.channels();

    // RHI 纹理路径（R3/T1）：描述符集绑定替代立即生效的 glBindImageTexture 全局
    // 状态（批处理安全性前提——批内多个 dispatch 的绑定互不覆盖）；纹理走缓存
    auto& input_tex = acquire_gl_texture(cache, device, input.cols, input.rows,
                                         rhi::texture_format::r8g8b8a8_unorm, 0);
    auto& output_tex = acquire_gl_texture(cache, device, dst_width, dst_height,
                                          rhi::texture_format::r8g8b8a8_unorm, 1);
    if (!input_tex || !output_tex) {
        print(MES::_err, "<CV_GPU> 创建GL纹理失败");
        return cv::Mat();
    }
    // 输入纹理命中缓存仍须上传覆盖内容；输出纹理无需上传（dispatch 全覆盖写）
    input_tex->upload_data(rgba.data);

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    if (!lanczos_dispatcher->create_and_bind_descriptor_set(bindings)) {
        print(MES::_err, "<CV_GPU> 创建描述符集失败");
        return cv::Mat();
    }
    lanczos_dispatcher->bind_storage_image(0, &input_tex);
    lanczos_dispatcher->bind_storage_image(1, &output_tex);

    // tile 网格切分：dispatch 按 tile 分次提交（GL 立即模式逐 tile 顺序执行，
    // tile 数为 1 时与整图单次 dispatch 完全等价）
    const tile_grid grid = make_tile_grid(
        dst_width, dst_height, make_max_tile_dim(device, 16, max_texture_dim));
    for (int ty = 0; ty < grid.tiles_y; ++ty) {
        for (int tx = 0; tx < grid.tiles_x; ++tx) {
            const int offset_x = tx * grid.tile_w;
            const int offset_y = ty * grid.tile_h;
            const int end_x = std::min(offset_x + grid.tile_w, dst_width);
            const int end_y = std::min(offset_y + grid.tile_h, dst_height);

            lanczos_dispatcher->set_push_constants(make_upscale_push_constants(
                input.cols, input.rows, dst_width, dst_height, config.lanczos_window,
                offset_x, offset_y, end_x, end_y));

            auto result = lanczos_dispatcher->dispatch_global(end_x - offset_x, end_y - offset_y);
            if (!result.success) {
                print(MES::_err, "<CV_GPU> Lanczos dispatch failed: " + result.error_message);
                return cv::Mat();
            }
        }
    }

    // image 写对 CPU 读回可见（非批模式 dispatch 已全量同步，barrier 保证读回一致性）
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);

    cv::Mat output(dst_height, dst_width, CV_8UC4);
    if (!output_tex->readback_pixels(output.data, rhi::texture_format::r8g8b8a8_unorm,
                                     0, 0, static_cast<uint32_t>(dst_width),
                                     static_cast<uint32_t>(dst_height))) {
        print(MES::_err, "<CV_GPU> Lanczos 结果读回失败");
        return cv::Mat();
    }

    return convert_back_from_rgba(output, original_channels);
}

cv::Mat compute_optical_flow_opengl_impl(rhi::device* device,
                                          rhi::compute_shader_dispatcher* flow_dispatcher,
                                          rhi::compute_shader_dispatcher* flow_refine_dispatcher,
                                          gpu_texture_cache& cache,
                                          const cv::Mat& prev, const cv::Mat& curr,
                                          const CV::interpolation::config& config) {
    if (prev.empty() || curr.empty() || prev.size() != curr.size()) return cv::Mat();

    int width = prev.cols;
    int height = prev.rows;

    // 纹理尺寸硬上限检查（tile 切分不解决纹理创建上限，超限回退 CPU）
    const int max_texture_dim = query_gl_max_texture_size();
    if (width > max_texture_dim || height > max_texture_dim) {
        print(MES::_war, "<CV_GPU> 图像尺寸超过GL纹理上限(" + std::to_string(max_texture_dim) +
              ")，回退到CPU处理: " + std::to_string(width) + "x" + std::to_string(height));
        return cv::Mat();
    }

    // 粗到细金字塔（R4）：层数 clamp [1,4] 后按"每层至少 32×32"收缩；
    // levels==1 退化为单次全搜索（与 R1~R3 行为完全一致）
    const int levels = make_pyramid_levels(config.pyramid_levels, width, height);
    // 块匹配块边长（R1 参数化）：clamp [4,16] 且偶数，非法回退 8
    const int block_size = make_block_size(config.block_size);

    cv::Mat prev_rgba = convert_to_rgba(prev);
    cv::Mat curr_rgba = convert_to_rgba(curr);
    const std::vector<cv::Mat> prev_layers = build_pyramid(prev_rgba, levels);
    const std::vector<cv::Mat> curr_layers = build_pyramid(curr_rgba, levels);

    // 层级调度信息仅首次调用打印（P2b 降噪：插帧路径每帧两次光流，逐帧打
    // INFO 属重复噪声；按项目日志规约——详细流程用 _log、非重复关键点用 _inf——
    // 此处选"仅首次 _inf"提示层级行为，后续调用不再打印）
    static bool pyramid_info_logged = false;
    if (levels >= 2 && !pyramid_info_logged) {
        pyramid_info_logged = true;
        std::string dims;
        for (int l = levels - 1; l >= 0; --l) {
            dims += std::to_string(prev_layers[l].cols) + "x" +
                    std::to_string(prev_layers[l].rows);
            if (l > 0) dims += " -> ";
        }
        print(MES::_inf, "<CV_GPU> 光流金字塔: levels=" + std::to_string(levels) +
              " [" + dims + "]（顶层全搜索，其余层细化）");
    }

    // 逐层执行：顶层 full-search，下层 refine（初值 = 上层 flow ×2 双线性上采样）；
    // 层间经 CPU 读回上采样（实现简单优先，读回开销可接受）
    cv::Mat flow;
    for (int level = levels - 1; level >= 0; --level) {
        const cv::Mat& prev_l = prev_layers[static_cast<size_t>(level)];
        const cv::Mat& curr_l = curr_layers[static_cast<size_t>(level)];
        const int lw = prev_l.cols;
        const int lh = prev_l.rows;
        // 上层 flow 已存在 → 本层走 refine
        const bool refine = !flow.empty();

        cv::Mat initial_flow;
        if (refine) {
            cv::resize(flow, initial_flow, cv::Size(lw, lh), 0, 0, cv::INTER_LINEAR);
            initial_flow *= 2.0;  // 分辨率加倍，对应位移加倍
        }

        // 槽位 0/1 = prev/curr；binding 2 在 full-search 为 flow 输出、
        // 在 refine 为 initial_flow 输入（同 binding 不同层尺寸，缓存 key 不冲突）
        // R2：光流纹理 rg32f → rg16f（与着色器 image 格式限定符严格一致，
        // 全链半精度 FP16 存储；层间仍 CPU 上采样——GL 单算路径本轮不 GPU 化）
        auto& prev_tex = acquire_gl_texture(cache, device, lw, lh,
                                            rhi::texture_format::r8g8b8a8_unorm, 0);
        auto& curr_tex = acquire_gl_texture(cache, device, lw, lh,
                                            rhi::texture_format::r8g8b8a8_unorm, 1);
        auto& bind2_tex = acquire_gl_texture(cache, device, lw, lh,
                                             rhi::texture_format::r16g16_float, 2);
        if (!prev_tex || !curr_tex || !bind2_tex) {
            print(MES::_err, "<CV_GPU> 创建GL纹理失败");
            return cv::Mat();
        }
        prev_tex->upload_data(prev_l.data);
        curr_tex->upload_data(curr_l.data);

        rhi::compute_shader_dispatcher* disp = nullptr;
        if (refine) {
            // 初值流转半精度上传（公共流 Mat 为 CV_32FC2，边界处成对转换）
            cv::Mat initial_flow_half = convert_flow_to_half(initial_flow);
            bind2_tex->upload_data(initial_flow_half.data);
            disp = flow_refine_dispatcher;
        } else {
            disp = flow_dispatcher;
        }
        // refine 输出走 binding 3 独立纹理，full-search 输出即 binding 2
        std::unique_ptr<rhi::texture>& out_tex = refine
            ? acquire_gl_texture(cache, device, lw, lh, rhi::texture_format::r16g16_float, 3)
            : bind2_tex;

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };
        if (refine) {
            bindings.push_back({3, rhi::descriptor_type::storage_image, 1,
                                static_cast<uint32_t>(rhi::shader_stage::compute)});
        }
        if (!disp->create_and_bind_descriptor_set(bindings)) {
            print(MES::_err, "<CV_GPU> 创建描述符集失败");
            return cv::Mat();
        }
        disp->bind_storage_image(0, &prev_tex);
        disp->bind_storage_image(1, &curr_tex);
        disp->bind_storage_image(2, &bind2_tex);
        if (refine) {
            disp->bind_storage_image(3, &out_tex);
        }

        // tile 网格切分：整图纹理常驻，块匹配采样 clamp 天然全局正确（本地组 8×8）
        const tile_grid grid = make_tile_grid(
            lw, lh, make_max_tile_dim(device, 8, max_texture_dim));
        for (int ty = 0; ty < grid.tiles_y; ++ty) {
            for (int tx = 0; tx < grid.tiles_x; ++tx) {
                const int offset_x = tx * grid.tile_w;
                const int offset_y = ty * grid.tile_h;
                const int end_x = std::min(offset_x + grid.tile_w, lw);
                const int end_y = std::min(offset_y + grid.tile_h, lh);

                if (refine) {
                    // FlowRefineParams：10 个 int（无 float），末两位 flow_subpixel/
                    // refine_static_skip；block_size 参数化（R1，clamp [4,16] 偶数）
                    disp->set_push_constants(make_flow_refine_push_constants(
                        lw, lh, block_size, k_flow_refine_search_radius,
                        offset_x, offset_y, end_x, end_y, config.flow_subpixel,
                        config.refine_static_skip));
                } else {
                    // FlowParams：块匹配参数与 DX12 路径一致 max_disp=16.0f；
                    // block_size 参数化（R1，clamp [4,16] 偶数）
                    disp->set_push_constants(make_flow_push_constants(
                        lw, lh, block_size, 16.0f, offset_x, offset_y, end_x, end_y,
                        config.flow_subpixel));
                }

                auto result = disp->dispatch_global(end_x - offset_x, end_y - offset_y);
                if (!result.success) {
                    print(MES::_err, "<CV_GPU> Optical flow dispatch failed: " + result.error_message);
                    return cv::Mat();
                }
            }
        }

        glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);

        // 光流 rg16f 纹理读回半精度 → 转 CV_32FC2（R2：FP16 存储、公共 API
        // 语义保持 FP32，边界处成对转换）
        cv::Mat layer_flow_half(lh, lw, CV_16FC2);
        if (!out_tex->readback_pixels(layer_flow_half.data, rhi::texture_format::r16g16_float,
                                      0, 0, static_cast<uint32_t>(lw),
                                      static_cast<uint32_t>(lh))) {
            print(MES::_err, "<CV_GPU> 光流结果读回失败");
            return cv::Mat();
        }
        flow = convert_flow_to_float(layer_flow_half);
    }

    return flow;
}

cv::Mat motion_compensate_opengl_impl(rhi::device* device,
                                       rhi::compute_shader_dispatcher* warp_dispatcher,
                                       gpu_texture_cache& cache,
                                       const cv::Mat& frame, const cv::Mat& flow,
                                       float time_ratio) {
    if (frame.empty() || flow.empty()) return cv::Mat();

    int width = frame.cols;
    int height = frame.rows;
    int original_channels = frame.channels();

    // 纹理尺寸硬上限检查（tile 切分不解决纹理创建上限，超限回退 CPU）
    const int max_texture_dim = query_gl_max_texture_size();
    if (width > max_texture_dim || height > max_texture_dim) {
        print(MES::_war, "<CV_GPU> 图像尺寸超过GL纹理上限(" + std::to_string(max_texture_dim) +
              ")，回退到CPU处理: " + std::to_string(width) + "x" + std::to_string(height));
        return cv::Mat();
    }

    cv::Mat frame_rgba = convert_to_rgba(frame);

    // RHI 纹理路径（R3/T1）：帧 rgba8 / 光流 rg16f 分别绑定；光流输入为
    // CV_32FC2（公共 API 语义），上传前转 CV_16FC2（R2 半精度，成对转换）
    auto& frame_tex = acquire_gl_texture(cache, device, width, height,
                                         rhi::texture_format::r8g8b8a8_unorm, 0);
    auto& flow_tex = acquire_gl_texture(cache, device, width, height,
                                        rhi::texture_format::r16g16_float, 1);
    auto& output_tex = acquire_gl_texture(cache, device, width, height,
                                          rhi::texture_format::r8g8b8a8_unorm, 2);
    if (!frame_tex || !flow_tex || !output_tex) {
        print(MES::_err, "<CV_GPU> 创建GL纹理失败");
        return cv::Mat();
    }
    frame_tex->upload_data(frame_rgba.data);
    cv::Mat flow_half = convert_flow_to_half(flow);
    flow_tex->upload_data(flow_half.data);

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    if (!warp_dispatcher->create_and_bind_descriptor_set(bindings)) {
        print(MES::_err, "<CV_GPU> 创建描述符集失败");
        return cv::Mat();
    }
    warp_dispatcher->bind_storage_image(0, &frame_tex);
    warp_dispatcher->bind_storage_image(1, &flow_tex);
    warp_dispatcher->bind_storage_image(2, &output_tex);

    // tile 网格切分：整图纹理常驻，扭曲采样 clamp 天然全局正确（本地组 16×16）
    const tile_grid grid = make_tile_grid(
        width, height, make_max_tile_dim(device, 16, max_texture_dim));
    for (int ty = 0; ty < grid.tiles_y; ++ty) {
        for (int tx = 0; tx < grid.tiles_x; ++tx) {
            const int offset_x = tx * grid.tile_w;
            const int offset_y = ty * grid.tile_h;
            const int end_x = std::min(offset_x + grid.tile_w, width);
            const int end_y = std::min(offset_y + grid.tile_h, height);

            warp_dispatcher->set_push_constants(make_warp_push_constants(
                width, height, time_ratio, offset_x, offset_y, end_x, end_y));

            auto result = warp_dispatcher->dispatch_global(end_x - offset_x, end_y - offset_y);
            if (!result.success) {
                print(MES::_err, "<CV_GPU> MotionCompensate dispatch failed: " + result.error_message);
                return cv::Mat();
            }
        }
    }

    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);

    cv::Mat output(height, width, CV_8UC4);
    if (!output_tex->readback_pixels(output.data, rhi::texture_format::r8g8b8a8_unorm,
                                     0, 0, static_cast<uint32_t>(width),
                                     static_cast<uint32_t>(height))) {
        print(MES::_err, "<CV_GPU> MotionCompensate 结果读回失败");
        return cv::Mat();
    }

    return convert_back_from_rgba(output, original_channels);
}

cv::Mat blend_frames_opengl_impl(rhi::device* device,
                                  rhi::compute_shader_dispatcher* blend_dispatcher,
                                  gpu_texture_cache& cache,
                                  const cv::Mat& frame1, const cv::Mat& frame2,
                                  float time_ratio) {
    if (frame1.empty() || frame2.empty() || frame1.size() != frame2.size()) return cv::Mat();

    int width = frame1.cols;
    int height = frame1.rows;
    int original_channels = frame1.channels();

    // 纹理尺寸硬上限检查（tile 切分不解决纹理创建上限，超限回退 CPU）
    const int max_texture_dim = query_gl_max_texture_size();
    if (width > max_texture_dim || height > max_texture_dim) {
        print(MES::_war, "<CV_GPU> 图像尺寸超过GL纹理上限(" + std::to_string(max_texture_dim) +
              ")，回退到CPU处理: " + std::to_string(width) + "x" + std::to_string(height));
        return cv::Mat();
    }

    cv::Mat frame1_rgba = convert_to_rgba(frame1);
    cv::Mat frame2_rgba = convert_to_rgba(frame2);

    float weight1 = 1.0f - time_ratio;
    float weight2 = time_ratio;

    // RHI 纹理路径（R3/T1）：槽位 0/1 区分两张同尺寸输入纹理
    auto& tex1 = acquire_gl_texture(cache, device, width, height,
                                    rhi::texture_format::r8g8b8a8_unorm, 0);
    auto& tex2 = acquire_gl_texture(cache, device, width, height,
                                    rhi::texture_format::r8g8b8a8_unorm, 1);
    auto& output_tex = acquire_gl_texture(cache, device, width, height,
                                          rhi::texture_format::r8g8b8a8_unorm, 2);
    if (!tex1 || !tex2 || !output_tex) {
        print(MES::_err, "<CV_GPU> 创建GL纹理失败");
        return cv::Mat();
    }
    tex1->upload_data(frame1_rgba.data);
    tex2->upload_data(frame2_rgba.data);

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    if (!blend_dispatcher->create_and_bind_descriptor_set(bindings)) {
        print(MES::_err, "<CV_GPU> 创建描述符集失败");
        return cv::Mat();
    }
    blend_dispatcher->bind_storage_image(0, &tex1);
    blend_dispatcher->bind_storage_image(1, &tex2);
    blend_dispatcher->bind_storage_image(2, &output_tex);

    // tile 网格切分：dispatch 按 tile 分次提交，全部完成后一次 barrier + 一次读回
    const tile_grid grid = make_tile_grid(
        width, height, make_max_tile_dim(device, 16, max_texture_dim));
    for (int ty = 0; ty < grid.tiles_y; ++ty) {
        for (int tx = 0; tx < grid.tiles_x; ++tx) {
            const int offset_x = tx * grid.tile_w;
            const int offset_y = ty * grid.tile_h;
            const int end_x = std::min(offset_x + grid.tile_w, width);
            const int end_y = std::min(offset_y + grid.tile_h, height);

            blend_dispatcher->set_push_constants(make_blend_push_constants(
                width, height, weight1, weight2, offset_x, offset_y, end_x, end_y,
                false)); // 独立公共 API 无 config，alpha 可能非有效性标记，保持旧行为

            auto result = blend_dispatcher->dispatch_global(end_x - offset_x, end_y - offset_y);
            if (!result.success) {
                print(MES::_err, "<CV_GPU> Blend dispatch failed: " + result.error_message);
                return cv::Mat();
            }
        }
    }

    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);

    cv::Mat output(height, width, CV_8UC4);
    if (!output_tex->readback_pixels(output.data, rhi::texture_format::r8g8b8a8_unorm,
                                     0, 0, static_cast<uint32_t>(width),
                                     static_cast<uint32_t>(height))) {
        print(MES::_err, "<CV_GPU> Blend 结果读回失败");
        return cv::Mat();
    }

    return convert_back_from_rgba(output, original_channels);
}

// ========== 批处理帧插值（R3/T3，GL 专用） ==========

// 两级扭曲 + 混合的批处理实现：
//   ① 两次光流仍各自同步读回（flow/flow_back 是后续 median 的 CPU 上传输入）
//   ② median1 + median2 录入批次（R8 新增，begin_batch → dispatch 仅录制 →
//      end_batch_submit 批尾一次同步）：正反光流各自 3×3 中值滤波，两者读
//      不同输入、写不同输出，批内无 image 写读依赖；warp 输入改为滤波后流
//   ③ warp1 + warp2 录入批次（批尾一次同步）：两者读不同输入、写不同输出，
//      批内无 image 写读依赖；【R12】ratio 传负值（-time_ratio /
//      -(1-time_ratio)）：gather 反向重构采样点为 coord − ratio·flow（减号），
//      warp 原语为加号，前向流须取负——传正 ratio 内容反向偏移 2t·d（鬼影/
//      面条根因，与 DX12 合并插帧路径同一修复）
//   ④ blend 独立同步执行——批内 image 写读依赖（warp 输出→blend 输入）无屏障
//      保障（rhi 批内 UAV barrier 仅覆盖 storage buffer，GL 描述符 image 绑定
//      不进 dirty 集合），故 blend 不与 warp 同批，待 warp 批尾同步后执行；
//      同理 median 输出→warp 输入亦为跨批写读依赖，median 独立成批
// 批内纹理由本函数局部持有至返回（批模式 dispatch 延迟到批尾执行绑定，纹理
// 对象须存活覆盖批执行；不走纹理缓存——批内 flow/flow_back、flow_median/
// flow_back_median、out1/out2、blend_out 需同时存活，缓存槽位键会把同槽位
// 纹理复用为同一对象）
cv::Mat generate_interpolated_frame_opengl_impl(
    rhi::device* device,
    rhi::compute_shader_dispatcher* flow_dispatcher,
    rhi::compute_shader_dispatcher* flow_refine_dispatcher,
    rhi::compute_shader_dispatcher* flow_median_dispatcher,
    rhi::compute_shader_dispatcher* warp_dispatcher,
    rhi::compute_shader_dispatcher* blend_dispatcher,
    gpu_texture_cache& cache,
    const cv::Mat& prev, const cv::Mat& curr,
    float time_ratio, const CV::interpolation::config& config) {
    if (prev.empty() || curr.empty() || prev.size() != curr.size()) return cv::Mat();

    int width = prev.cols;
    int height = prev.rows;
    int original_channels = prev.channels();

    // 纹理尺寸硬上限检查（tile 切分不解决纹理创建上限，超限回退 CPU）
    const int max_texture_dim = query_gl_max_texture_size();
    if (width > max_texture_dim || height > max_texture_dim) {
        print(MES::_war, "<CV_GPU> 图像尺寸超过GL纹理上限(" + std::to_string(max_texture_dim) +
              ")，回退到CPU处理: " + std::to_string(width) + "x" + std::to_string(height));
        return cv::Mat();
    }

    // ① 两次光流（各自同步读回）
    cv::Mat flow = compute_optical_flow_opengl_impl(device, flow_dispatcher,
                                                    flow_refine_dispatcher, cache,
                                                    prev, curr, config);
    if (flow.empty()) return cv::Mat();
    cv::Mat flow_back = compute_optical_flow_opengl_impl(device, flow_dispatcher,
                                                         flow_refine_dispatcher, cache,
                                                         curr, prev, config);
    if (flow_back.empty()) return cv::Mat();

    cv::Mat prev_rgba = convert_to_rgba(prev);
    cv::Mat curr_rgba = convert_to_rgba(curr);

    // 批内纹理（R9 起走纹理缓存，槽位见 make_layer_slot/make_frame_slot 对照表；
    // GL 纹理无状态闭环问题，命中后 upload_data 覆盖旧内容即可复用；缓存持有
    // 生命周期覆盖批尾执行，跨调用复用省去每帧重建）：
    //   prev/curr_tex：kind0 层帧输入（L0 即整图，dir0/dir1）
    //   flow/flow_back_tex：kind1 流输出（median 输入），dir0/dir1
    //   flow_median/back_median_tex：kind3 median 输出（warp 输入，R8），dir0/dir1
    //   out1/out2_tex：warp 输出（i=0 dir0/dir1）；blend_out_tex：blend 输出（i=0）
    auto& prev_tex = acquire_gl_texture(cache, device, width, height,
                                        rhi::texture_format::r8g8b8a8_unorm,
                                        make_layer_slot(0, 0, 0));
    auto& curr_tex = acquire_gl_texture(cache, device, width, height,
                                        rhi::texture_format::r8g8b8a8_unorm,
                                        make_layer_slot(0, 1, 0));
    // R2：光流/中值纹理 rg32f → rg16f（与着色器一致全链半精度）
    auto& flow_tex = acquire_gl_texture(cache, device, width, height,
                                        rhi::texture_format::r16g16_float,
                                        make_layer_slot(0, 0, 1));
    auto& flow_back_tex = acquire_gl_texture(cache, device, width, height,
                                             rhi::texture_format::r16g16_float,
                                             make_layer_slot(0, 1, 1));
    // R8：median 输出纹理（warp 输入），flow/flow_back 改为 median 输入
    auto& flow_median_tex = acquire_gl_texture(cache, device, width, height,
                                               rhi::texture_format::r16g16_float,
                                               make_layer_slot(0, 0, 3));
    auto& flow_back_median_tex = acquire_gl_texture(cache, device, width, height,
                                                    rhi::texture_format::r16g16_float,
                                                    make_layer_slot(0, 1, 3));
    auto& out1_tex = acquire_gl_texture(cache, device, width, height,
                                        rhi::texture_format::r8g8b8a8_unorm,
                                        make_frame_slot(0, 0, 0));
    auto& out2_tex = acquire_gl_texture(cache, device, width, height,
                                        rhi::texture_format::r8g8b8a8_unorm,
                                        make_frame_slot(0, 0, 1));
    auto& blend_out_tex = acquire_gl_texture(cache, device, width, height,
                                             rhi::texture_format::r8g8b8a8_unorm,
                                             make_frame_slot(0, 1, 0));
    if (!prev_tex || !curr_tex || !flow_tex || !flow_back_tex ||
        !flow_median_tex || !flow_back_median_tex ||
        !out1_tex || !out2_tex || !blend_out_tex) {
        print(MES::_err, "<CV_GPU> 批处理纹理创建失败");
        return cv::Mat();
    }
    // GL 命令流保序：录制期的 upload 命令先于批尾执行的 dispatch 生效
    prev_tex->upload_data(prev_rgba.data);
    curr_tex->upload_data(curr_rgba.data);
    // 光流上传前转半精度（compute_optical_flow 返回 CV_32FC2，成对转换）
    flow_tex->upload_data(convert_flow_to_half(flow).data);
    flow_back_tex->upload_data(convert_flow_to_half(flow_back).data);

    // tile 网格切分：整图纹理常驻，扭曲采样 clamp 全局正确（本地组 16×16）
    const tile_grid grid = make_tile_grid(
        width, height, make_max_tile_dim(device, 16, max_texture_dim));

    // ② median 批处理（R8）：正反光流各自 3×3 中值滤波（edge-preserving，
    // 抑制块匹配整数量化 + 逐像素独立 SAD 的孤立噪点 → 实机边缘抖动根因），
    // 滤波后的流再进 warp。批内两 dispatch 读/写各不相同的纹理（无批内写读
    // 依赖），输入 flow/flow_back 为录制期 upload（命令流保序先于 dispatch）；
    // 与 warp 分批原因同 blend：warp 读 median 输出为跨批 image 写读依赖，
    // 批间 end_batch_submit 同步保障
    flow_median_dispatcher->begin_batch();
    bool median_ok = true;
    std::string median_error;

    try {
        std::vector<rhi::descriptor_binding> median_bindings = {
            {0, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };
        for (int pass = 0; pass < 2 && median_ok; ++pass) {
            // 每 pass 独立 create_and_bind + bind（录制期按资源指纹各建/各复用
            // set，批尾执行按录制序逐 dispatch 绑定各自的 set）
            if (!flow_median_dispatcher->create_and_bind_descriptor_set(median_bindings)) {
                median_ok = false;
                median_error = "创建描述符集失败";
                break;
            }
            if (pass == 0) {
                flow_median_dispatcher->bind_storage_image(0, &flow_tex);
                flow_median_dispatcher->bind_storage_image(1, &flow_median_tex);
            } else {
                flow_median_dispatcher->bind_storage_image(0, &flow_back_tex);
                flow_median_dispatcher->bind_storage_image(1, &flow_back_median_tex);
            }
            // tile 网格与 warp 复用同一 grid（两者 local_size 均 16×16）
            for (int ty = 0; ty < grid.tiles_y && median_ok; ++ty) {
                for (int tx = 0; tx < grid.tiles_x && median_ok; ++tx) {
                    const int offset_x = tx * grid.tile_w;
                    const int offset_y = ty * grid.tile_h;
                    const int end_x = std::min(offset_x + grid.tile_w, width);
                    const int end_y = std::min(offset_y + grid.tile_h, height);

                    // FlowMedianParams：6 个 int（无 float）
                    flow_median_dispatcher->set_push_constants(
                        make_flow_median_push_constants(
                            width, height, offset_x, offset_y, end_x, end_y));

                    auto result = flow_median_dispatcher->dispatch_global(end_x - offset_x, end_y - offset_y);
                    if (!result.success) {
                        median_error = result.error_message;
                        median_ok = false;
                    }
                }
            }
        }
    }
    catch (const std::exception& e) {
        flow_median_dispatcher->end_batch_submit();
        print(MES::_err, "<CV_GPU> 批处理median阶段异常: " + std::string(e.what()));
        return cv::Mat();
    }
    catch (...) {
        flow_median_dispatcher->end_batch_submit();
        print(MES::_err, "<CV_GPU> 批处理median阶段发生未知异常");
        return cv::Mat();
    }
    // 无论成败都必须提交并退出批模式，避免 dispatcher 残留批录制状态
    auto median_batch_result = flow_median_dispatcher->end_batch_submit();
    if (!median_ok || !median_batch_result.success) {
        print(MES::_err, "<CV_GPU> 批处理median阶段失败: " +
              (median_error.empty() ? median_batch_result.error_message : median_error));
        return cv::Mat();
    }

    // ③ warp1 + warp2 批处理
    // 异常安全（R3）：录制段任何异常（如 bad_alloc）都必须退出批模式，否则
    // dispatcher 残留 batch_active_，后续 dispatch 会被静默录进残批。
    // end_batch_submit 幂等（非批模式直接返回，空批安全复位），异常路径统一调用
    warp_dispatcher->begin_batch();
    bool warp_ok = true;
    std::string warp_error;

    try {
        std::vector<rhi::descriptor_binding> warp_bindings = {
            {0, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };
        for (int pass = 0; pass < 2 && warp_ok; ++pass) {
            // 每个 pass 独立的 create_and_bind + bind_storage_image 序列：录制期
            // ensure_descriptor_set 按资源指纹各建/各复用 set（快照互不覆盖），
            // 批尾执行时按录制序逐 dispatch 绑定各自的 set
            if (!warp_dispatcher->create_and_bind_descriptor_set(warp_bindings)) {
                warp_ok = false;
                warp_error = "创建描述符集失败";
                break;
            }
            if (pass == 0) {
                // R8：warp 输入改为 median 滤波后的流
                warp_dispatcher->bind_storage_image(0, &prev_tex);
                warp_dispatcher->bind_storage_image(1, &flow_median_tex);
                warp_dispatcher->bind_storage_image(2, &out1_tex);
            } else {
                warp_dispatcher->bind_storage_image(0, &curr_tex);
                warp_dispatcher->bind_storage_image(1, &flow_back_median_tex);
                warp_dispatcher->bind_storage_image(2, &out2_tex);
            }
            // 【R12 符号修复】gather 反向重构：采样点为 coord − ratio·flow（减号），
            // warp 原语为加号，前向流须传负 ratio——pass 0 用 F_fwd warp prev 传
            // -time_ratio；pass 1 用 F_bwd warp curr 传 -(1-time_ratio)。传正
            // ratio 会使内容沿运动反向偏移 2t·d（鬼影/面条根因，与 DX12 合并
            // 插帧路径同一修复）
            const float ratio = (pass == 0) ? -time_ratio : -(1.0f - time_ratio);
            for (int ty = 0; ty < grid.tiles_y && warp_ok; ++ty) {
                for (int tx = 0; tx < grid.tiles_x && warp_ok; ++tx) {
                    const int offset_x = tx * grid.tile_w;
                    const int offset_y = ty * grid.tile_h;
                    const int end_x = std::min(offset_x + grid.tile_w, width);
                    const int end_y = std::min(offset_y + grid.tile_h, height);

                    warp_dispatcher->set_push_constants(make_warp_push_constants(
                        width, height, ratio, offset_x, offset_y, end_x, end_y));

                    auto result = warp_dispatcher->dispatch_global(end_x - offset_x, end_y - offset_y);
                    if (!result.success) {
                        warp_error = result.error_message;
                        warp_ok = false;
                    }
                }
            }
        }
    }
    catch (const std::exception& e) {
        warp_dispatcher->end_batch_submit();
        print(MES::_err, "<CV_GPU> 批处理warp阶段异常: " + std::string(e.what()));
        return cv::Mat();
    }
    catch (...) {
        warp_dispatcher->end_batch_submit();
        print(MES::_err, "<CV_GPU> 批处理warp阶段发生未知异常");
        return cv::Mat();
    }
    // 无论成败都必须提交并退出批模式，避免 dispatcher 残留批录制状态
    auto batch_result = warp_dispatcher->end_batch_submit();
    if (!warp_ok || !batch_result.success) {
        print(MES::_err, "<CV_GPU> 批处理warp阶段失败: " +
              (warp_error.empty() ? batch_result.error_message : warp_error));
        return cv::Mat();
    }

    // ④ blend 独立同步执行（原因见函数头注释）
    std::vector<rhi::descriptor_binding> blend_bindings = {
        {0, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {2, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    if (!blend_dispatcher->create_and_bind_descriptor_set(blend_bindings)) {
        print(MES::_err, "<CV_GPU> 创建描述符集失败");
        return cv::Mat();
    }
    blend_dispatcher->bind_storage_image(0, &out1_tex);
    blend_dispatcher->bind_storage_image(1, &out2_tex);
    blend_dispatcher->bind_storage_image(2, &blend_out_tex);

    const float weight1 = 1.0f - time_ratio;
    const float weight2 = time_ratio;
    for (int ty = 0; ty < grid.tiles_y; ++ty) {
        for (int tx = 0; tx < grid.tiles_x; ++tx) {
            const int offset_x = tx * grid.tile_w;
            const int offset_y = ty * grid.tile_h;
            const int end_x = std::min(offset_x + grid.tile_w, width);
            const int end_y = std::min(offset_y + grid.tile_h, height);

            blend_dispatcher->set_push_constants(make_blend_push_constants(
                width, height, weight1, weight2, offset_x, offset_y, end_x, end_y,
                config.hole_filling)); // R3：空洞填充开关（warp alpha 有效性标记）

            auto result = blend_dispatcher->dispatch_global(end_x - offset_x, end_y - offset_y);
            if (!result.success) {
                print(MES::_err, "<CV_GPU> Blend dispatch failed: " + result.error_message);
                return cv::Mat();
            }
        }
    }

    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);

    // ④ 读回 blend 输出（R9 起批内纹理由纹理缓存持有，生命期覆盖本函数与批尾）
    cv::Mat output(height, width, CV_8UC4);
    if (!blend_out_tex->readback_pixels(output.data, rhi::texture_format::r8g8b8a8_unorm,
                                        0, 0, static_cast<uint32_t>(width),
                                        static_cast<uint32_t>(height))) {
        print(MES::_err, "<CV_GPU> 批处理插值结果读回失败");
        return cv::Mat();
    }

    return convert_back_from_rgba(output, original_channels);
}

// ========== CAS 锐化（R3/T4，激活闲置的 m_cas_dispatcher；GL 路径，DX12 见 cas_sharpen_dx12_impl） ==========

cv::Mat cas_sharpen_opengl_impl(rhi::device* device,
                                 rhi::compute_shader_dispatcher* cas_dispatcher,
                                 gpu_texture_cache& cache,
                                 const cv::Mat& input,
                                 const CV::scaling::config& config) {
    if (input.empty()) return cv::Mat();

    // 参数夹取与 CPU 路径（cas_sharpen.cpp）对齐：sharpness∈[0,2]、contrast∈[0,1]
    const float sharpness = std::max(0.0f, std::min(2.0f, config.sharpness));
    const float contrast = std::max(0.0f, std::min(1.0f, config.contrast));

    int width = input.cols;
    int height = input.rows;
    int original_channels = input.channels();

    // 纹理尺寸硬上限检查（tile 切分不解决纹理创建上限，超限回退 CPU）
    const int max_texture_dim = query_gl_max_texture_size();
    if (width > max_texture_dim || height > max_texture_dim) {
        print(MES::_war, "<CV_GPU> 图像尺寸超过GL纹理上限(" + std::to_string(max_texture_dim) +
              ")，回退到CPU处理: " + std::to_string(width) + "x" + std::to_string(height));
        return cv::Mat();
    }

    cv::Mat rgba = convert_to_rgba(input);

    auto& input_tex = acquire_gl_texture(cache, device, width, height,
                                         rhi::texture_format::r8g8b8a8_unorm, 0);
    auto& output_tex = acquire_gl_texture(cache, device, width, height,
                                          rhi::texture_format::r8g8b8a8_unorm, 1);
    if (!input_tex || !output_tex) {
        print(MES::_err, "<CV_GPU> 创建GL纹理失败");
        return cv::Mat();
    }
    input_tex->upload_data(rgba.data);

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    if (!cas_dispatcher->create_and_bind_descriptor_set(bindings)) {
        print(MES::_err, "<CV_GPU> 创建描述符集失败");
        return cv::Mat();
    }
    cas_dispatcher->bind_storage_image(0, &input_tex);
    cas_dispatcher->bind_storage_image(1, &output_tex);

    // tile 网格切分：整图纹理常驻，3×3 邻域采样 clamp 天然全局正确（本地组 16×16）
    const tile_grid grid = make_tile_grid(
        width, height, make_max_tile_dim(device, 16, max_texture_dim));
    for (int ty = 0; ty < grid.tiles_y; ++ty) {
        for (int tx = 0; tx < grid.tiles_x; ++tx) {
            const int offset_x = tx * grid.tile_w;
            const int offset_y = ty * grid.tile_h;
            const int end_x = std::min(offset_x + grid.tile_w, width);
            const int end_y = std::min(offset_y + grid.tile_h, height);

            cas_dispatcher->set_push_constants(make_sharpen_push_constants(
                width, height, sharpness, contrast,
                offset_x, offset_y, end_x, end_y));

            auto result = cas_dispatcher->dispatch_global(end_x - offset_x, end_y - offset_y);
            if (!result.success) {
                print(MES::_err, "<CV_GPU> CAS dispatch failed: " + result.error_message);
                return cv::Mat();
            }
        }
    }

    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);

    cv::Mat output(height, width, CV_8UC4);
    if (!output_tex->readback_pixels(output.data, rhi::texture_format::r8g8b8a8_unorm,
                                     0, 0, static_cast<uint32_t>(width),
                                     static_cast<uint32_t>(height))) {
        print(MES::_err, "<CV_GPU> CAS 结果读回失败");
        return cv::Mat();
    }

    return convert_back_from_rgba(output, original_channels);
}

// ========== DX12 后端实现（Windows 平台） ==========

#ifdef _WIN32

// ========== DX12 公共脚手架 ==========
// 封装 upscale / 光流 / 运动补偿 / 帧混合 / CAS 锐化共用的 DX12 计算管线流程：
// 设备转换校验 → staging 纹理上传/读回
// （map/unmap 与逐行 memcpy 的行距对齐在脚手架内统一处理）→
// 三段式提交（分段 API，调用方按序编排）：
//   ① 外层命令缓冲 begin → record_upload + record_uav_transition → end
//      → submit_and_wait（上传拷贝与 UAV 过渡先落地，输入就绪）
//   ② dispatch（dispatch_global 非批模式内部自建命令缓冲提交并等待）
//   ③ 外层命令缓冲 begin → record_retire_upload（输入 staging UAV→COMMON 归位，
//      缓存复用前提）+ record_download（UAV→COMMON→COPY_SOURCE 拷回）→ end
//      → submit_and_wait → readback_staging 读回
// 注意：dispatch_global 在非批模式下自建命令缓冲立即执行，若与上传/读回
// 混录在同一外层 begin/end 内，GPU 上 dispatch 将先于上传执行，读回为空。
struct Dx12ComputeFramework {
    rhi::directx12::dx12_device* dx12_dev = nullptr;
    std::unique_ptr<rhi::command_buffer> cmd_buffer;
    rhi::directx12::dx12_command_buffer* dx12_cmd = nullptr;

    // 设备转换校验并从复用命令池创建命令缓冲区
    // 命令池由 GpuBackend 成员复用（R3/T2）：避免每次调用新建 pool；命令缓冲
    // 仍每次新建（D3D12 要求录制态干净；分配器在命令缓冲析构时归还池内复用，
    // 池须比其创建的命令缓冲存活更久——GpuBackend 成员声明序保证）
    bool create(rhi::device* device, const std::string& tag, rhi::command_pool* cmd_pool) {
        dx12_dev = dynamic_cast<rhi::directx12::dx12_device*>(device);
        if (!dx12_dev) {
            print(MES::_err, "<CV_GPU> " + tag + " DX12设备转换失败");
            return false;
        }

        if (!cmd_pool) {
            print(MES::_err, "<CV_GPU> " + tag + " 复用命令池未就绪");
            return false;
        }

        cmd_buffer = cmd_pool->create_command_buffer();
        if (!cmd_buffer) {
            print(MES::_err, "<CV_GPU> " + tag + " 创建命令缓冲区失败");
            return false;
        }

        dx12_cmd = dynamic_cast<rhi::directx12::dx12_command_buffer*>(cmd_buffer.get());
        if (!dx12_cmd) {
            print(MES::_err, "<CV_GPU> " + tag + " DX12命令缓冲区转换失败");
            return false;
        }
        return true;
    }

    // 上传 staging 纹理：map → 逐行 memcpy（行距对齐统一处理）→ unmap
    // src_row_bytes 为源数据每行字节数（不得超过上传行距）
    bool upload_staging(rhi::directx12::dx12_texture_staging& staging,
                        const uint8_t* src, size_t src_row_bytes,
                        const std::string& tag) {
        void* mapped = staging.map_upload_buffer();
        if (!mapped) {
            print(MES::_err, "<CV_GPU> " + tag + " 映射上传缓冲区失败");
            return false;
        }

        const size_t upload_row_pitch = staging.get_upload_row_pitch();
        const int height = static_cast<int>(staging.get_height());
        for (int y = 0; y < height; ++y) {
            std::memcpy(static_cast<uint8_t*>(mapped) + y * upload_row_pitch,
                        src + y * src_row_bytes, src_row_bytes);
        }
        staging.unmap_upload_buffer();
        return true;
    }

    // 录制上传命令：upload_to_gpu → transition_to_unordered_access
    // （storage_image 在 DX12 下按 UAV 语义绑定、HLSL 以 RWTexture2D 读写，
    // 输入纹理上传后须保持 UAV 状态而非 SRV，否则 debug layer 报状态不匹配）
    void record_upload(rhi::directx12::dx12_texture_staging& staging) {
        staging.upload_to_gpu(dx12_cmd->get_command_list());
        staging.transition_to_unordered_access(dx12_cmd->get_command_list());
    }

    // 录制 UAV 过渡（dispatch 的写目标纹理，COMMON→UNORDERED_ACCESS）
    void record_uav_transition(rhi::directx12::dx12_texture_staging& staging) {
        staging.transition_to_unordered_access(dx12_cmd->get_command_list());
    }

    // 录制 upload staging 的 UAV→COMMON 归位（第③段收尾）：本段执行时 staging
    // 处于 UAV（第①段 record_upload 结束于 UAV），状态严格匹配；归位后 staging
    // 可被缓存复用（下次 upload_to_gpu 的 COMMON 假设成立）
    void record_retire_upload(rhi::directx12::dx12_texture_staging& staging) {
        staging.transition_from_unordered_access(dx12_cmd->get_command_list(),
            D3D12_RESOURCE_STATE_COMMON);
    }

    // 执行 dispatch：非批模式下 dispatch_global 内部自建命令缓冲并提交等待，
    // 故必须在第 1 段上传命令缓冲提交完成后调用（此时输入/输出纹理均处于
    // UAV 状态）；失败时返回 false（外层命令缓冲未在录制，无需 end）
    bool dispatch(rhi::compute_shader_dispatcher* dispatcher,
                  uint32_t width, uint32_t height,
                  const std::string& shader_name) {
        auto result = dispatcher->dispatch_global(width, height);
        if (!result.success) {
            print(MES::_err, "<CV_GPU> " + shader_name + " dispatch failed: " + result.error_message);
            return false;
        }
        return true;
    }

    // 录制读回命令：transition_from_unordered_access(→COMMON) → download_from_gpu
    // download_from_gpu 内部自带 COMMON→COPY_SOURCE→拷贝→COMMON 的完整状态对，
    // 故 UAV 须先过渡回 COMMON 与其衔接，保证 StateBefore 与实际状态严格一致
    void record_download(rhi::directx12::dx12_texture_staging& staging) {
        staging.transition_from_unordered_access(dx12_cmd->get_command_list(),
            D3D12_RESOURCE_STATE_COMMON);
        staging.download_from_gpu(dx12_cmd->get_command_list());
    }

    // 提交并等待 GPU 完成
    bool submit_and_wait(const std::string& tag) {
        if (!dx12_cmd->submit_and_wait()) {
            print(MES::_err, "<CV_GPU> " + tag + " DX12提交命令失败");
            return false;
        }
        return true;
    }

    // 读回 staging 纹理：map_readback → 逐行拷出（行距对齐统一处理）→ unmap
    // dst_row_bytes 为目标数据每行字节数（不得超过回读行距）
    bool readback_staging(rhi::directx12::dx12_texture_staging& staging,
                          uint8_t* dst, size_t dst_row_bytes,
                          const std::string& tag) {
        const void* mapped = staging.map_readback_buffer();
        if (!mapped) {
            print(MES::_err, "<CV_GPU> " + tag + " 映射回读缓冲区失败");
            return false;
        }

        const size_t readback_row_pitch = staging.get_readback_row_pitch();
        const int height = static_cast<int>(staging.get_height());
        for (int y = 0; y < height; ++y) {
            std::memcpy(dst + y * dst_row_bytes,
                        static_cast<const uint8_t*>(mapped) + y * readback_row_pitch,
                        dst_row_bytes);
        }
        staging.unmap_readback_buffer();
        return true;
    }
};

// float_to_bits 与 make_xxx_push_constants 定义在公共区（文件头部匿名命名空间），
// GL / DX12 两条路径共用同一套 cbuffer 布局构造，避免双份维护漂移

cv::Mat upscale_dx12_impl(rhi::device* device,
                           rhi::compute_shader_dispatcher* lanczos_dispatcher,
                           rhi::command_pool* cmd_pool, gpu_texture_cache& cache,
                           const cv::Mat& input, int dst_width, int dst_height,
                           const CV::scaling::config& config) {
    if (input.empty() || dst_width <= 0 || dst_height <= 0) return cv::Mat();

    // 纹理尺寸硬上限检查（tile 切分不解决纹理创建上限，超限回退 CPU）
    if (dst_width > k_max_texture_dimension || dst_height > k_max_texture_dimension ||
        input.cols > k_max_texture_dimension || input.rows > k_max_texture_dimension) {
        print(MES::_war, "<CV_GPU> 图像尺寸超过GPU限制(" + std::to_string(k_max_texture_dimension) +
              ")，回退到CPU处理: " + std::to_string(dst_width) + "x" + std::to_string(dst_height));
        return cv::Mat();
    }

    try {
        Dx12ComputeFramework fw;
        if (!fw.create(device, "upscale", cmd_pool)) return cv::Mat();

        cv::Mat rgba = convert_to_rgba(input);
        int original_channels = input.channels();

        // staging 走缓存（R3/T2）：命中复用（map→memcpy→unmap 流程照旧），未命中新建
        auto& src_staging = acquire_dx12_staging(cache, fw.dx12_dev->get_d3d12_device(),
            input.cols, input.rows, rhi::texture_format::r8g8b8a8_unorm, 0, false);
        auto& dst_staging = acquire_dx12_staging(cache, fw.dx12_dev->get_d3d12_device(),
            dst_width, dst_height, rhi::texture_format::r8g8b8a8_unorm, 1, true);

        if (!fw.upload_staging(src_staging, rgba.data,
                               static_cast<size_t>(rgba.cols) * 4, "upscale")) {
            return cv::Mat();
        }

        auto src_tex = src_staging.create_texture_view(device);
        auto dst_tex = dst_staging.create_texture_view(device);

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };

        if (!lanczos_dispatcher->create_and_bind_descriptor_set(bindings)) {
            print(MES::_err, "<CV_GPU> 创建描述符集失败");
            return cv::Mat();
        }

        lanczos_dispatcher->bind_storage_image(0, &src_tex);
        lanczos_dispatcher->bind_storage_image(1, &dst_tex);

        // 三段式提交：① 上传输入 + 输出纹理 UAV 过渡，提交等待（输入就绪）
        fw.cmd_buffer->begin();
        fw.record_upload(src_staging);
        fw.record_uav_transition(dst_staging);
        fw.cmd_buffer->end();

        if (!fw.submit_and_wait("upscale")) return cv::Mat();

        // ② 逐 tile dispatch（非批模式每次 dispatch 自建命令缓冲提交等待，
        // 输入已就绪；tile 顺序执行，tile 数为 1 时与整图单次 dispatch 等价）
        const tile_grid grid = make_tile_grid(
            dst_width, dst_height, make_max_tile_dim(device, 16, k_max_texture_dimension));
        for (int ty = 0; ty < grid.tiles_y; ++ty) {
            for (int tx = 0; tx < grid.tiles_x; ++tx) {
                const int offset_x = tx * grid.tile_w;
                const int offset_y = ty * grid.tile_h;
                const int end_x = std::min(offset_x + grid.tile_w, dst_width);
                const int end_y = std::min(offset_y + grid.tile_h, dst_height);

                // UpscaleParams（cbuffer b0）共 9 个 int：5 个窗口参数 + 4 个 tile
                // 参数（追加在尾部），顺序与 HLSL cbuffer 声明严格一致（公共构造）
                lanczos_dispatcher->set_push_constants(make_upscale_push_constants(
                    input.cols, input.rows, dst_width, dst_height, config.lanczos_window,
                    offset_x, offset_y, end_x, end_y));

                if (!fw.dispatch(lanczos_dispatcher,
                                 static_cast<uint32_t>(end_x - offset_x),
                                 static_cast<uint32_t>(end_y - offset_y), "Lanczos")) {
                    return cv::Mat();
                }
            }
        }

        // ③ 输入 staging UAV→COMMON 归位（缓存复用前提）+ 输出纹理
        // UAV→COMMON→COPY_SOURCE 拷回读回缓冲，提交等待
        fw.cmd_buffer->begin();
        fw.record_retire_upload(src_staging);
        fw.record_download(dst_staging);
        fw.cmd_buffer->end();

        if (!fw.submit_and_wait("upscale")) return cv::Mat();

        cv::Mat output(dst_height, dst_width, CV_8UC4);
        if (!fw.readback_staging(dst_staging, output.data,
                                 static_cast<size_t>(output.cols) * 4, "upscale")) {
            return cv::Mat();
        }

        return convert_back_from_rgba(output, original_channels);
    }
    catch (const std::exception& e) {
        print(MES::_err, "<CV_GPU> DX12 upscale异常: " + std::string(e.what()));
        return cv::Mat();
    }
    catch (...) {
        print(MES::_err, "<CV_GPU> DX12 upscale发生未知异常");
        return cv::Mat();
    }
}

cv::Mat compute_optical_flow_dx12_impl(rhi::device* device,
                                        rhi::compute_shader_dispatcher* flow_dispatcher,
                                        rhi::compute_shader_dispatcher* flow_upsample_dispatcher,
                                        rhi::compute_shader_dispatcher* flow_refine_dispatcher,
                                        rhi::command_pool* cmd_pool, gpu_texture_cache& cache,
                                        const cv::Mat& prev, const cv::Mat& curr,
                                        const CV::interpolation::config& config) {
    if (prev.empty() || curr.empty() || prev.size() != curr.size()) {
        print(MES::_war, "<CV_GPU> 光流计算输入为空或尺寸不匹配");
        return cv::Mat();
    }

    int width = prev.cols;
    int height = prev.rows;

    // 纹理尺寸硬上限检查（tile 切分不解决纹理创建上限，超限回退 CPU）
    if (width > k_max_texture_dimension || height > k_max_texture_dimension) {
        print(MES::_war, "<CV_GPU> 图像尺寸超过GPU限制(" + std::to_string(k_max_texture_dimension) +
              ")，回退到CPU处理: " + std::to_string(width) + "x" + std::to_string(height));
        return cv::Mat();
    }

    // 粗到细金字塔（R4）：层数 clamp [1,4] 后按"每层至少 32×32"收缩；
    // levels==1 退化为单次全搜索（与 R1~R3 行为完全一致）
    const int levels = make_pyramid_levels(config.pyramid_levels, width, height);
    // 块匹配块边长（R1 参数化）：clamp [4,16] 且偶数，非法回退 8
    const int block_size = make_block_size(config.block_size);

    try {
        Dx12ComputeFramework fw;
        if (!fw.create(device, "光流计算", cmd_pool)) return cv::Mat();

        cv::Mat prev_rgba = convert_to_rgba(prev);
        cv::Mat curr_rgba = convert_to_rgba(curr);
        const std::vector<cv::Mat> prev_layers = build_pyramid(prev_rgba, levels);
        const std::vector<cv::Mat> curr_layers = build_pyramid(curr_rgba, levels);

        // 层级调度信息仅首次调用打印（P2b 降噪：插帧路径每帧两次光流，逐帧打
        // INFO 属重复噪声；按项目日志规约——详细流程用 _log、非重复关键点用 _inf
        // ——此处选"仅首次 _inf"提示层级行为，后续调用不再打印）
        static bool pyramid_info_logged = false;
        if (levels >= 2 && !pyramid_info_logged) {
            pyramid_info_logged = true;
            std::string dims;
            for (int l = levels - 1; l >= 0; --l) {
                dims += std::to_string(prev_layers[static_cast<size_t>(l)].cols) + "x" +
                        std::to_string(prev_layers[static_cast<size_t>(l)].rows);
                if (l > 0) dims += " -> ";
            }
            print(MES::_inf, "<CV_GPU> 光流金字塔: levels=" + std::to_string(levels) +
                  " [" + dims + "]（顶层全搜索，其余层细化）");
        }

        // R2 重构：层间 GPU 上采样（消除逐层 CPU 回读+上传）——顶层 full-search、
        // 其余层 upsample+refine 全程 GPU 内流转，仅最终 L0 流回读一次（公共 API
        // 返回 CV_32FC2，读回后半精度转单精度）。原路径每层"读回 → cv::resize ×2
        // → 上传初值"共 2×(levels-1) 次 CPU 往返 + 同步，现全部 GPU 内完成。
        // 光流纹理全链 rg16f（R2 半精度 FP16 存储；refine/upsample 读流 UAV load
        // 与原 rg32f 同属可选特性 TypedUAVLoadAdditionalFormats 的保证范围，
        // 调用方已按同一 flag 门控：不支持时强制 levels==1，不触及读流路径）。
        // staging 槽位：16..63 为 R2 单算专用段（通用段 0..15 与合并插帧逐层段
        // 64+ 之外，避免与合并路径同槽位不同 readback 型 staging 的缓存键冲突）——
        //   flow_out[l]：层 l 流输出；l==0 readback 型（槽 44，最终回读），
        //               l>=1 upload 型（槽 48+l）；
        //   init_flow[l]：层 l refine 初值（槽 52+l，upload 型，upsample 批写、
        //                 refine 批读，非批模式逐 dispatch 自提交天然跨提交同步）
        int level_w[4] = {width, 0, 0, 0};
        int level_h[4] = {height, 0, 0, 0};
        for (int l = 1; l < levels; ++l) {
            level_w[l] = (level_w[l - 1] + 1) / 2;
            level_h[l] = (level_h[l - 1] + 1) / 2;
        }
        const int top = levels - 1;  // 最粗层（full-search 层）索引

        std::vector<rhi::directx12::dx12_texture_staging*>
            prev_stg(static_cast<size_t>(levels)), curr_stg(static_cast<size_t>(levels)),
            flow_out(static_cast<size_t>(levels)), init_flow(static_cast<size_t>(levels - 1));
        bool staging_ok = true;
        for (int l = 0; l < levels; ++l) {
            prev_stg[l] = &acquire_dx12_staging_slot(
                cache, fw.dx12_dev->get_d3d12_device(), level_w[l], level_h[l],
                rhi::texture_format::r8g8b8a8_unorm, 0, false);
            curr_stg[l] = &acquire_dx12_staging_slot(
                cache, fw.dx12_dev->get_d3d12_device(), level_w[l], level_h[l],
                rhi::texture_format::r8g8b8a8_unorm, 1, false);
            // 各层帧尺寸不同，同槽位缓存 key 不冲突（key 含宽高与格式）
            flow_out[l] = &acquire_dx12_staging_slot(
                cache, fw.dx12_dev->get_d3d12_device(), level_w[l], level_h[l],
                rhi::texture_format::r16g16_float,
                (l == 0) ? 44u : static_cast<uint32_t>(48 + l), l == 0);
            if (l + 1 < levels) {
                init_flow[l] = &acquire_dx12_staging_slot(
                    cache, fw.dx12_dev->get_d3d12_device(), level_w[l], level_h[l],
                    rhi::texture_format::r16g16_float,
                    static_cast<uint32_t>(52 + l), false);
            }
            staging_ok = staging_ok && prev_stg[l] && curr_stg[l] && flow_out[l] &&
                         (l + 1 >= levels || init_flow[l]);
        }
        if (!staging_ok) {
            print(MES::_err, "<CV_GPU> 光流计算创建中间staging失败");
            return cv::Mat();
        }

        // ---- CPU 侧数据准备：各层帧内容写入上传缓冲（map 阶段，GPU 命令稍后） ----
        for (int l = 0; l < levels; ++l) {
            if (!fw.upload_staging(*prev_stg[l], prev_layers[static_cast<size_t>(l)].data,
                                   static_cast<size_t>(level_w[l]) * 4, "光流计算") ||
                !fw.upload_staging(*curr_stg[l], curr_layers[static_cast<size_t>(l)].data,
                                   static_cast<size_t>(level_w[l]) * 4, "光流计算")) {
                return cv::Mat();
            }
        }

        // 描述符布局（各批 pass 内经 create_and_bind_descriptor_set 复用声明）
        const std::vector<rhi::descriptor_binding> bindings_2 = {
            {0, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };
        const std::vector<rhi::descriptor_binding> bindings_3 = {
            {0, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };
        const std::vector<rhi::descriptor_binding> bindings_4 = {
            {0, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {3, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };

        // ---- ① 外层命令缓冲：各层帧上传 + 流/初值输出 UAV 过渡 → submit ----
        fw.cmd_buffer->begin();
        for (int l = 0; l < levels; ++l) {
            fw.record_upload(*prev_stg[l]);
            fw.record_upload(*curr_stg[l]);
        }
        for (int l = 0; l < levels; ++l) {
            fw.record_uav_transition(*flow_out[l]);
        }
        for (int l = 0; l + 1 < levels; ++l) {
            fw.record_uav_transition(*init_flow[l]);
        }
        fw.cmd_buffer->end();
        if (!fw.submit_and_wait("光流计算")) return cv::Mat();

        // ---- ② 顶层 full-search（L_top 帧 → flow_out[top]，非批模式逐 dispatch
        // 自提交等待；整图纹理常驻，块匹配采样 clamp 全局正确，本地组 8×8） ----
        {
            auto prev_tex = prev_stg[top]->create_texture_view(device);
            auto curr_tex = curr_stg[top]->create_texture_view(device);
            auto flow_tex = flow_out[top]->create_texture_view(device);
            if (!prev_tex || !curr_tex || !flow_tex) {
                print(MES::_err, "<CV_GPU> 光流计算创建纹理视图失败");
                return cv::Mat();
            }
            if (!flow_dispatcher->create_and_bind_descriptor_set(bindings_3)) {
                print(MES::_err, "<CV_GPU> 光流计算创建描述符集失败");
                return cv::Mat();
            }
            flow_dispatcher->bind_storage_image(0, &prev_tex);
            flow_dispatcher->bind_storage_image(1, &curr_tex);
            flow_dispatcher->bind_storage_image(2, &flow_tex);

            const tile_grid grid = make_tile_grid(
                level_w[top], level_h[top], make_max_tile_dim(device, 8, k_max_texture_dimension));
            for (int ty = 0; ty < grid.tiles_y; ++ty) {
                for (int tx = 0; tx < grid.tiles_x; ++tx) {
                    const int offset_x = tx * grid.tile_w;
                    const int offset_y = ty * grid.tile_h;
                    const int end_x = std::min(offset_x + grid.tile_w, level_w[top]);
                    const int end_y = std::min(offset_y + grid.tile_h, level_h[top]);
                    // FlowParams（cbuffer b0）：9 个，顺序与 HLSL cbuffer 严格一致
                    flow_dispatcher->set_push_constants(make_flow_push_constants(
                        level_w[top], level_h[top], block_size, 16.0f,
                        offset_x, offset_y, end_x, end_y, config.flow_subpixel));
                    if (!fw.dispatch(flow_dispatcher,
                                     static_cast<uint32_t>(end_x - offset_x),
                                     static_cast<uint32_t>(end_y - offset_y), "OpticalFlow")) {
                        return cv::Mat();
                    }
                }
            }
        }

        // ---- ③ 逐层 upsample + refine（自粗至细，全部 GPU 内流转） ----
        for (int l = top - 1; l >= 0; --l) {
            const int lw = level_w[l];
            const int lh = level_h[l];
            // upsample：上层流 ×2 双线性上采样为本层 refine 初值（流幅值随分辨率
            // 翻倍，与原 CPU resize×2 + *=2.0 语义一致；非批模式逐 dispatch 自
            // 提交等待，写 init 与后续 refine 读 init 跨提交同步）
            {
                auto src_tex = flow_out[static_cast<size_t>(l) + 1]->create_texture_view(device);
                auto dst_tex = init_flow[static_cast<size_t>(l)]->create_texture_view(device);
                if (!src_tex || !dst_tex) {
                    print(MES::_err, "<CV_GPU> 光流计算创建纹理视图失败");
                    return cv::Mat();
                }
                if (!flow_upsample_dispatcher->create_and_bind_descriptor_set(bindings_2)) {
                    print(MES::_err, "<CV_GPU> 光流计算创建描述符集失败");
                    return cv::Mat();
                }
                flow_upsample_dispatcher->bind_storage_image(0, &src_tex);
                flow_upsample_dispatcher->bind_storage_image(1, &dst_tex);

                const tile_grid grid = make_tile_grid(
                    lw, lh, make_max_tile_dim(device, 8, k_max_texture_dimension));
                for (int ty = 0; ty < grid.tiles_y; ++ty) {
                    for (int tx = 0; tx < grid.tiles_x; ++tx) {
                        const int offset_x = tx * grid.tile_w;
                        const int offset_y = ty * grid.tile_h;
                        const int end_x = std::min(offset_x + grid.tile_w, lw);
                        const int end_y = std::min(offset_y + grid.tile_h, lh);
                        flow_upsample_dispatcher->set_push_constants(
                            make_flow_upsample_push_constants(
                                level_w[l + 1], level_h[l + 1], lw, lh,
                                offset_x, offset_y, end_x, end_y));
                        if (!fw.dispatch(flow_upsample_dispatcher,
                                         static_cast<uint32_t>(end_x - offset_x),
                                         static_cast<uint32_t>(end_y - offset_y),
                                         "FlowUpsample")) {
                            return cv::Mat();
                        }
                    }
                }
            }
            // refine：本层帧 + 初值邻域 ±2 局部搜索精化本层流（初值流 rg16f UAV
            // load 依赖 TypedUAVLoadAdditionalFormats，调用方已门控 levels==1）
            {
                auto prev_tex = prev_stg[static_cast<size_t>(l)]->create_texture_view(device);
                auto curr_tex = curr_stg[static_cast<size_t>(l)]->create_texture_view(device);
                auto init_tex = init_flow[static_cast<size_t>(l)]->create_texture_view(device);
                auto flow_tex = flow_out[static_cast<size_t>(l)]->create_texture_view(device);
                if (!prev_tex || !curr_tex || !init_tex || !flow_tex) {
                    print(MES::_err, "<CV_GPU> 光流计算创建纹理视图失败");
                    return cv::Mat();
                }
                if (!flow_refine_dispatcher->create_and_bind_descriptor_set(bindings_4)) {
                    print(MES::_err, "<CV_GPU> 光流计算创建描述符集失败");
                    return cv::Mat();
                }
                flow_refine_dispatcher->bind_storage_image(0, &prev_tex);
                flow_refine_dispatcher->bind_storage_image(1, &curr_tex);
                flow_refine_dispatcher->bind_storage_image(2, &init_tex);
                flow_refine_dispatcher->bind_storage_image(3, &flow_tex);

                const tile_grid grid = make_tile_grid(
                    lw, lh, make_max_tile_dim(device, 8, k_max_texture_dimension));
                for (int ty = 0; ty < grid.tiles_y; ++ty) {
                    for (int tx = 0; tx < grid.tiles_x; ++tx) {
                        const int offset_x = tx * grid.tile_w;
                        const int offset_y = ty * grid.tile_h;
                        const int end_x = std::min(offset_x + grid.tile_w, lw);
                        const int end_y = std::min(offset_y + grid.tile_h, lh);
                        // FlowRefineParams（cbuffer b0）：10 个 int，顺序与 HLSL
                        // cbuffer 严格一致（公共构造），末两位 flow_subpixel/
                        // refine_static_skip；block_size 参数化（R1）
                        flow_refine_dispatcher->set_push_constants(
                            make_flow_refine_push_constants(
                                lw, lh, block_size, k_flow_refine_search_radius,
                                offset_x, offset_y, end_x, end_y, config.flow_subpixel,
                                config.refine_static_skip));
                        if (!fw.dispatch(flow_refine_dispatcher,
                                         static_cast<uint32_t>(end_x - offset_x),
                                         static_cast<uint32_t>(end_y - offset_y),
                                         "FlowRefine")) {
                            return cv::Mat();
                        }
                    }
                }
            }
        }

        // ---- ④ 归位 upload staging（UAV→COMMON，闭环后 staging 才可被缓存安全
        // 复用），随后 L0 流 UAV→COMMON→COPY_SOURCE 拷回读回缓冲，提交等待 ----
        fw.cmd_buffer->begin();
        for (int l = 0; l < levels; ++l) {
            fw.record_retire_upload(*prev_stg[l]);
            fw.record_retire_upload(*curr_stg[l]);
        }
        for (int l = 1; l < levels; ++l) {
            fw.record_retire_upload(*flow_out[l]);
        }
        for (int l = 0; l + 1 < levels; ++l) {
            fw.record_retire_upload(*init_flow[l]);
        }
        fw.record_download(*flow_out[0]);
        fw.cmd_buffer->end();
        if (!fw.submit_and_wait("光流计算")) return cv::Mat();

        // L0 流读回（rg16f 半精度）→ 转 CV_32FC2（公共 API 语义，成对转换）
        cv::Mat flow_half(height, width, CV_16FC2);
        if (!fw.readback_staging(*flow_out[0], flow_half.data,
                                 static_cast<size_t>(width) * 2 * sizeof(uint16_t),
                                 "光流计算")) {
            return cv::Mat();
        }
        return convert_flow_to_float(flow_half);
    }
    catch (const std::exception& e) {
        print(MES::_err, "<CV_GPU> DX12 光流计算异常: " + std::string(e.what()));
        return cv::Mat();
    }
    catch (...) {
        print(MES::_err, "<CV_GPU> DX12 光流计算发生未知异常");
        return cv::Mat();
    }
}

cv::Mat motion_compensate_dx12_impl(rhi::device* device,
                                     rhi::compute_shader_dispatcher* warp_dispatcher,
                                     rhi::command_pool* cmd_pool, gpu_texture_cache& cache,
                                     const cv::Mat& frame, const cv::Mat& flow,
                                     float time_ratio) {
    if (frame.empty() || flow.empty() || flow.size() != frame.size()) {
        print(MES::_war, "<CV_GPU> 运动补偿输入为空或光流尺寸不匹配");
        return cv::Mat();
    }

    int width = frame.cols;
    int height = frame.rows;

    // 纹理尺寸硬上限检查（tile 切分不解决纹理创建上限，超限回退 CPU）
    if (width > k_max_texture_dimension || height > k_max_texture_dimension) {
        print(MES::_war, "<CV_GPU> 图像尺寸超过GPU限制(" + std::to_string(k_max_texture_dimension) +
              ")，回退到CPU处理: " + std::to_string(width) + "x" + std::to_string(height));
        return cv::Mat();
    }

    try {
        Dx12ComputeFramework fw;
        if (!fw.create(device, "运动补偿", cmd_pool)) return cv::Mat();

        cv::Mat frame_rgba = convert_to_rgba(frame);
        int original_channels = frame.channels();

        // 光流输入用 rg16f（R16G16_FLOAT，R2 半精度）：与 HLSL RWTexture2D<float2>
        // 匹配，CV_32FC2 公共流上传前转 CV_16FC2（成对转换）。staging 走 LRU 缓存复用
        auto& frame_staging = acquire_dx12_staging(cache, fw.dx12_dev->get_d3d12_device(),
            width, height, rhi::texture_format::r8g8b8a8_unorm, 0, false);
        auto& flow_staging = acquire_dx12_staging(cache, fw.dx12_dev->get_d3d12_device(),
            width, height, rhi::texture_format::r16g16_float, 1, false);
        auto& dst_staging = acquire_dx12_staging(cache, fw.dx12_dev->get_d3d12_device(),
            width, height, rhi::texture_format::r8g8b8a8_unorm, 2, true);

        cv::Mat flow_half = convert_flow_to_half(flow);
        if (!fw.upload_staging(frame_staging, frame_rgba.data,
                               static_cast<size_t>(width) * 4, "运动补偿") ||
            !fw.upload_staging(flow_staging, flow_half.data,
                               static_cast<size_t>(width) * 2 * sizeof(uint16_t), "运动补偿")) {
            return cv::Mat();
        }

        auto frame_tex = frame_staging.create_texture_view(device);
        auto flow_tex = flow_staging.create_texture_view(device);
        auto dst_tex = dst_staging.create_texture_view(device);

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };

        if (!warp_dispatcher->create_and_bind_descriptor_set(bindings)) {
            print(MES::_err, "<CV_GPU> 运动补偿创建描述符集失败");
            return cv::Mat();
        }

        warp_dispatcher->bind_storage_image(0, &frame_tex);
        warp_dispatcher->bind_storage_image(1, &flow_tex);
        warp_dispatcher->bind_storage_image(2, &dst_tex);

        // 三段式提交：① 上传帧与光流 + 输出纹理 UAV 过渡，提交等待（输入就绪）
        fw.cmd_buffer->begin();
        fw.record_upload(frame_staging);
        fw.record_upload(flow_staging);
        fw.record_uav_transition(dst_staging);
        fw.cmd_buffer->end();

        if (!fw.submit_and_wait("运动补偿")) return cv::Mat();

        // ② 逐 tile dispatch（非批模式每次 dispatch 自建命令缓冲提交等待，
        // 输入已就绪；整图纹理常驻，扭曲采样 clamp 全局正确，本地组 16×16）
        const tile_grid grid = make_tile_grid(
            width, height, make_max_tile_dim(device, 16, k_max_texture_dimension));
        for (int ty = 0; ty < grid.tiles_y; ++ty) {
            for (int tx = 0; tx < grid.tiles_x; ++tx) {
                const int offset_x = tx * grid.tile_w;
                const int offset_y = ty * grid.tile_h;
                const int end_x = std::min(offset_x + grid.tile_w, width);
                const int end_y = std::min(offset_y + grid.tile_h, height);

                // WarpParams（cbuffer b0）共 7 个：width/height + 4 个 tile 参数
                // （6 个 int 在前），time_ratio（float，按位拷入）收尾，
                // 顺序与 HLSL cbuffer 声明严格一致（公共构造）
                warp_dispatcher->set_push_constants(make_warp_push_constants(
                    width, height, time_ratio, offset_x, offset_y, end_x, end_y));

                if (!fw.dispatch(warp_dispatcher,
                                 static_cast<uint32_t>(end_x - offset_x),
                                 static_cast<uint32_t>(end_y - offset_y), "MotionCompensate")) {
                    return cv::Mat();
                }
            }
        }

        // ③ 归位两个 upload staging（UAV→COMMON，闭环后 staging 才可被缓存安全复用），
        // 随后输出纹理 UAV→COMMON→COPY_SOURCE 拷回读回缓冲，提交等待
        fw.cmd_buffer->begin();
        fw.record_retire_upload(frame_staging);
        fw.record_retire_upload(flow_staging);
        fw.record_download(dst_staging);
        fw.cmd_buffer->end();

        if (!fw.submit_and_wait("运动补偿")) return cv::Mat();

        cv::Mat output(height, width, CV_8UC4);
        if (!fw.readback_staging(dst_staging, output.data,
                                 static_cast<size_t>(width) * 4, "运动补偿")) {
            return cv::Mat();
        }

        return convert_back_from_rgba(output, original_channels);
    }
    catch (const std::exception& e) {
        print(MES::_err, "<CV_GPU> DX12 运动补偿异常: " + std::string(e.what()));
        return cv::Mat();
    }
    catch (...) {
        print(MES::_err, "<CV_GPU> DX12 运动补偿发生未知异常");
        return cv::Mat();
    }
}

cv::Mat blend_frames_dx12_impl(rhi::device* device,
                                rhi::compute_shader_dispatcher* blend_dispatcher,
                                rhi::command_pool* cmd_pool, gpu_texture_cache& cache,
                                const cv::Mat& frame1, const cv::Mat& frame2,
                                float time_ratio) {
    if (frame1.empty() || frame2.empty() || frame1.size() != frame2.size()) {
        print(MES::_war, "<CV_GPU> 帧混合输入为空或尺寸不匹配");
        return cv::Mat();
    }

    int width = frame1.cols;
    int height = frame1.rows;

    // 纹理尺寸硬上限检查（tile 切分不解决纹理创建上限，超限回退 CPU）
    if (width > k_max_texture_dimension || height > k_max_texture_dimension) {
        print(MES::_war, "<CV_GPU> 图像尺寸超过GPU限制(" + std::to_string(k_max_texture_dimension) +
              ")，回退到CPU处理: " + std::to_string(width) + "x" + std::to_string(height));
        return cv::Mat();
    }

    try {
        Dx12ComputeFramework fw;
        if (!fw.create(device, "帧混合", cmd_pool)) return cv::Mat();

        cv::Mat frame1_rgba = convert_to_rgba(frame1);
        cv::Mat frame2_rgba = convert_to_rgba(frame2);
        int original_channels = frame1.channels();

        // staging 走 LRU 缓存复用；upload 复用前提是上次已归位 COMMON（第③段闭环）
        auto& frame1_staging = acquire_dx12_staging(cache, fw.dx12_dev->get_d3d12_device(),
            width, height, rhi::texture_format::r8g8b8a8_unorm, 0, false);
        auto& frame2_staging = acquire_dx12_staging(cache, fw.dx12_dev->get_d3d12_device(),
            width, height, rhi::texture_format::r8g8b8a8_unorm, 1, false);
        auto& dst_staging = acquire_dx12_staging(cache, fw.dx12_dev->get_d3d12_device(),
            width, height, rhi::texture_format::r8g8b8a8_unorm, 2, true);

        if (!fw.upload_staging(frame1_staging, frame1_rgba.data,
                               static_cast<size_t>(width) * 4, "帧混合") ||
            !fw.upload_staging(frame2_staging, frame2_rgba.data,
                               static_cast<size_t>(width) * 4, "帧混合")) {
            return cv::Mat();
        }

        auto frame1_tex = frame1_staging.create_texture_view(device);
        auto frame2_tex = frame2_staging.create_texture_view(device);
        auto dst_tex = dst_staging.create_texture_view(device);

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };

        if (!blend_dispatcher->create_and_bind_descriptor_set(bindings)) {
            print(MES::_err, "<CV_GPU> 帧混合创建描述符集失败");
            return cv::Mat();
        }

        blend_dispatcher->bind_storage_image(0, &frame1_tex);
        blend_dispatcher->bind_storage_image(1, &frame2_tex);
        blend_dispatcher->bind_storage_image(2, &dst_tex);

        // 三段式提交：① 上传双帧 + 输出纹理 UAV 过渡，提交等待（输入就绪）
        fw.cmd_buffer->begin();
        fw.record_upload(frame1_staging);
        fw.record_upload(frame2_staging);
        fw.record_uav_transition(dst_staging);
        fw.cmd_buffer->end();

        if (!fw.submit_and_wait("帧混合")) return cv::Mat();

        // ② 逐 tile dispatch（非批模式每次 dispatch 自建命令缓冲提交等待，
        // 输入已就绪；tile 顺序执行，本地组 16×16）
        const tile_grid grid = make_tile_grid(
            width, height, make_max_tile_dim(device, 16, k_max_texture_dimension));
        for (int ty = 0; ty < grid.tiles_y; ++ty) {
            for (int tx = 0; tx < grid.tiles_x; ++tx) {
                const int offset_x = tx * grid.tile_w;
                const int offset_y = ty * grid.tile_h;
                const int end_x = std::min(offset_x + grid.tile_w, width);
                const int end_y = std::min(offset_y + grid.tile_h, height);

                // BlendParams（cbuffer b0）共 9 个：width/height + 4 个 tile 参数
                // （6 个 int 在前），weight1/weight2（float，按位拷入）
                // + hole_filling 收尾，顺序与 HLSL cbuffer 声明严格一致（公共构造）；
                // 权重与 GL 路径一致；独立公共 API 无 config，保持旧行为
                blend_dispatcher->set_push_constants(make_blend_push_constants(
                    width, height, 1.0f - time_ratio, time_ratio,
                    offset_x, offset_y, end_x, end_y, false));

                if (!fw.dispatch(blend_dispatcher,
                                 static_cast<uint32_t>(end_x - offset_x),
                                 static_cast<uint32_t>(end_y - offset_y), "FrameBlend")) {
                    return cv::Mat();
                }
            }
        }

        // ③ 归位两个 upload staging（UAV→COMMON，闭环后 staging 才可被缓存安全复用），
        // 随后输出纹理 UAV→COMMON→COPY_SOURCE 拷回读回缓冲，提交等待
        fw.cmd_buffer->begin();
        fw.record_retire_upload(frame1_staging);
        fw.record_retire_upload(frame2_staging);
        fw.record_download(dst_staging);
        fw.cmd_buffer->end();

        if (!fw.submit_and_wait("帧混合")) return cv::Mat();

        cv::Mat output(height, width, CV_8UC4);
        if (!fw.readback_staging(dst_staging, output.data,
                                 static_cast<size_t>(width) * 4, "帧混合")) {
            return cv::Mat();
        }

        return convert_back_from_rgba(output, original_channels);
    }
    catch (const std::exception& e) {
        print(MES::_err, "<CV_GPU> DX12 帧混合异常: " + std::string(e.what()));
        return cv::Mat();
    }
    catch (...) {
        print(MES::_err, "<CV_GPU> DX12 帧混合发生未知异常");
        return cv::Mat();
    }
}

// CAS 锐化（R3/T4，激活闲置的 m_cas_dispatcher）：输入/输出同尺寸 rgba8，
// 3×3 邻域采样 clamp 全局正确（本地组 16×16），push constants 与 GL 路径共用
// make_sharpen_push_constants（公共构造，布局与 cbuffer 严格一致）
cv::Mat cas_sharpen_dx12_impl(rhi::device* device,
                               rhi::compute_shader_dispatcher* cas_dispatcher,
                               rhi::command_pool* cmd_pool, gpu_texture_cache& cache,
                               const cv::Mat& input,
                               const CV::scaling::config& config) {
    if (input.empty()) return cv::Mat();

    // 参数夹取与 CPU 路径（cas_sharpen.cpp）对齐：sharpness∈[0,2]、contrast∈[0,1]
    const float sharpness = std::max(0.0f, std::min(2.0f, config.sharpness));
    const float contrast = std::max(0.0f, std::min(1.0f, config.contrast));

    int width = input.cols;
    int height = input.rows;
    int original_channels = input.channels();

    // 纹理尺寸硬上限检查（tile 切分不解决纹理创建上限，超限回退 CPU）
    if (width > k_max_texture_dimension || height > k_max_texture_dimension) {
        print(MES::_war, "<CV_GPU> 图像尺寸超过GPU限制(" + std::to_string(k_max_texture_dimension) +
              ")，回退到CPU处理: " + std::to_string(width) + "x" + std::to_string(height));
        return cv::Mat();
    }

    try {
        Dx12ComputeFramework fw;
        if (!fw.create(device, "CAS锐化", cmd_pool)) return cv::Mat();

        cv::Mat rgba = convert_to_rgba(input);

        auto& src_staging = acquire_dx12_staging(cache, fw.dx12_dev->get_d3d12_device(),
            width, height, rhi::texture_format::r8g8b8a8_unorm, 0, false);
        auto& dst_staging = acquire_dx12_staging(cache, fw.dx12_dev->get_d3d12_device(),
            width, height, rhi::texture_format::r8g8b8a8_unorm, 1, true);

        if (!fw.upload_staging(src_staging, rgba.data,
                               static_cast<size_t>(width) * 4, "CAS锐化")) {
            return cv::Mat();
        }

        auto src_tex = src_staging.create_texture_view(device);
        auto dst_tex = dst_staging.create_texture_view(device);

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };

        if (!cas_dispatcher->create_and_bind_descriptor_set(bindings)) {
            print(MES::_err, "<CV_GPU> CAS锐化创建描述符集失败");
            return cv::Mat();
        }

        cas_dispatcher->bind_storage_image(0, &src_tex);
        cas_dispatcher->bind_storage_image(1, &dst_tex);

        // 三段式提交：① 上传输入 + 输出纹理 UAV 过渡，提交等待（输入就绪）
        fw.cmd_buffer->begin();
        fw.record_upload(src_staging);
        fw.record_uav_transition(dst_staging);
        fw.cmd_buffer->end();

        if (!fw.submit_and_wait("CAS锐化")) return cv::Mat();

        // ② 逐 tile dispatch（非批模式每次 dispatch 自建命令缓冲提交等待，
        // 输入已就绪；整图纹理常驻，3×3 邻域采样 clamp 全局正确，本地组 16×16）
        const tile_grid grid = make_tile_grid(
            width, height, make_max_tile_dim(device, 16, k_max_texture_dimension));
        for (int ty = 0; ty < grid.tiles_y; ++ty) {
            for (int tx = 0; tx < grid.tiles_x; ++tx) {
                const int offset_x = tx * grid.tile_w;
                const int offset_y = ty * grid.tile_h;
                const int end_x = std::min(offset_x + grid.tile_w, width);
                const int end_y = std::min(offset_y + grid.tile_h, height);

                cas_dispatcher->set_push_constants(make_sharpen_push_constants(
                    width, height, sharpness, contrast,
                    offset_x, offset_y, end_x, end_y));

                if (!fw.dispatch(cas_dispatcher,
                                 static_cast<uint32_t>(end_x - offset_x),
                                 static_cast<uint32_t>(end_y - offset_y), "CASSharpen")) {
                    return cv::Mat();
                }
            }
        }

        // ③ 输入 staging UAV→COMMON 归位（缓存复用前提）+ 输出纹理
        // UAV→COMMON→COPY_SOURCE 拷回读回缓冲，提交等待
        fw.cmd_buffer->begin();
        fw.record_retire_upload(src_staging);
        fw.record_download(dst_staging);
        fw.cmd_buffer->end();

        if (!fw.submit_and_wait("CAS锐化")) return cv::Mat();

        cv::Mat output(height, width, CV_8UC4);
        if (!fw.readback_staging(dst_staging, output.data,
                                 static_cast<size_t>(width) * 4, "CAS锐化")) {
            return cv::Mat();
        }

        return convert_back_from_rgba(output, original_channels);
    }
    catch (const std::exception& e) {
        print(MES::_err, "<CV_GPU> DX12 CAS锐化异常: " + std::string(e.what()));
        return cv::Mat();
    }
    catch (...) {
        print(MES::_err, "<CV_GPU> DX12 CAS锐化发生未知异常");
        return cv::Mat();
    }
}

// ========== DX12 插帧合并提交（R5 合并，R6 泛化 levels==3，R7 多中间帧，R8 中值滤波，
// R13 泛化 levels==4 + 遮挡感知可见性图） ==========
// 依赖保障：批间 end_batch_submit 全同步（fence 往返是 640×480 下耗时大头，
// dispatch 本身微秒级；合并后每次调用全同步次数：levels==4 时 12 次 / levels==3
// 时 10 次 / levels==2 时 8 次 / levels==1 时 6 次（= 1 段①上传 + 1 段 full-search
// + 2×(levels-1) 段 upsample/refine + 1 段 median + 1 段 warp + 1 段 blend
// + 1 段⑩收尾）——R7 起与中间帧数量无关，光流全链路只算一次；
// apply_median=false（设备不支持 TypedUAVLoadAdditionalFormats，见调用方）
// 时无 median 批，各减 1；R10 occlusion_aware=true 时再 +2（⑦½ 一致性批 +
// ⑦¾ vis 中值批，见下）。
//
// R7 多中间帧扩展：调用方传入 N = time_ratios.size() 个插值时刻（多中间帧
// 场景 time_ratio = i/factor，i = 1..factor-1；单帧场景 N = 1 与 R5/R6 完全
// 等价）。光流链（①~⑥）只算一次，warp/blend 按时刻批内展开。
// R8 中值滤波扩展：光流链完成后、warp 批前插入 ⑦ median 批——仅对 L0（最终层）
// 正反流做一次 3×3 中值滤波（edge-preserving，抑制块匹配整数量化 + 逐像素独立
// SAD 的孤立噪点 → 实机边缘抖动根因），levels==1..4 全部路径生效；warp 输入
// 改为 median 输出（原 refine/full-search 输出纹理改为 median 输入）：
//   ⑦ 批 flow_median_dispatcher：正反 2 个 dispatch——median(flowFwd→flowFwdM)
//      + median(flowBwd→flowBwdM)，→ end（同步 7）
//      批内依赖：读 ⑥流（跨批已同步）；两次 dispatch 读/写各不相同纹理，无依赖
//   ⑦½ 批 flow_consistency_dispatcher（R10，仅 occlusion_aware=true）：单
//      dispatch 一次产出正反两通道可见性图——consistency(flowFwd,flowBwd→
//      visMapRG)，3 view（读正反流、写单张 rg32f visMap，x=visFwd/y=visBwd；
//      R13 由两张 r32f 合并为单张 rg32f），→ end（同步 +1）
//      批内依赖：读 ⑦/⑥流（跨批已同步），读写纹理互不相交，无批内写读依赖
//   ⑦¾ 批 flow_median_dispatcher（R13，仅 occlusion_aware=true）：visMap
//      单 dispatch 3×3 中值滤波——median(visMap→visMapM)（rg32f 算子复用，
//      消除遮挡边界逐像素 vis 跳变 / 孤立翻转，blend 权重空间平滑），2 view
//      → end（同步 +1）
//      批内依赖：读 ⑦½输出（跨批已同步）；批间：blend 读 ⑦¾输出✓
//   ⑧ 批 warp_dispatcher：每时刻 2 个 dispatch——正向补偿 prev → out1_i，
//      反向补偿 curr → out2_i，共 2N 个 dispatch → end（同步 8）
//      批内依赖：读 ⑦流与 ①帧（均跨批已同步）；各 dispatch 写不同输出纹理，
//      无批内写读依赖
//      【R12】ratio 传负值（-t_i / -(1-t_i)）：gather 反向重构采样点为
//      coord − ratio·flow（减号），warp 原语为加号，前向流须取负——传正
//      ratio 内容反向偏移 2t·d（鬼影/面条根因）
//   ⑨ 批 blend_dispatcher（R10 分支化）：每时刻 1 个 dispatch——
//      occlusion_aware=true 时走 blend_occlusion_dispatcher：blendOcclusion(
//      out1_i,out2_i,visMapM→blend_i,t_i)，权重由着色器按可见性图自适应
//      （4 view/pass，共 N 个 dispatch）；false 时保持 R9 原样
//      blend(out1_i,out2_i→blend_i, 权重 1-t_i / t_i)（3 view/pass）
//      → end（同步 9）
//      独立成批原因：warp 输出→blend 输入为跨批 image 写读依赖，rhi 批内
//      UAV barrier 仅覆盖 storage buffer（无 image 屏障），故不与 warp 同批；
//      遮挡 blend 读 vis（⑦¾ 输出）同为跨批✓
//   ⑩ 外层命令缓冲：走缓存 staging 归位 COMMON + 各 blend_i
//      UAV→COMMON→COPY_SOURCE 拷回 → submit_and_wait（同步 10）
//      → CPU 逐帧读回 → 转回原通道
//
// 批结构与批间依赖表（levels==4；L3=最粗层 80×60、L2=160×120、L1=320×240、
// L0=原图层 640×480；levels==3 即下述逐层循环跑 L2→L0 两轮 = 10 段，
// levels==2 一轮 = 8 段，levels==1 跳过 ②~⑥ 的 upsample/refine = 6 段）：
//   ① 外层命令缓冲：prev/curr 的 L0..L3 层帧上传 + 全部输出纹理 UAV 过渡
//      → submit_and_wait（同步 1）
//   ② 批 flow_dispatcher：正向 full-search(L2: prevL2,currL2→flowTopFwd)
//      + 反向 full-search(L2: currL2,prevL2→flowTopBwd) → end（同步 2）
//      批内依赖：读 ①上传的 L2 输入；两次 dispatch 写不同输出纹理，无依赖
//   ③~⑥ 逐层循环（level = levels-1 .. 1，每层一个 upsample 批 + 一个 refine 批）：
//     ③ 批 flow_upsample_dispatcher：正向 upsample(flowTopFwd→initL1Fwd, ×2)
//        + 反向 upsample(flowTopBwd→initL1Bwd, ×2) → end（同步 3）
//        批内依赖：读 ②输出（跨批已同步）；两次 dispatch 纹理互不相交，无依赖
//     ④ 批 flow_refine_dispatcher：正向 refine(prevL1,currL1,initL1Fwd→flowL1Fwd)
//        + 反向 refine(currL1,prevL1,initL1Bwd→flowL1Bwd) → end（同步 4）
//        批内依赖：读 ③初值（跨批已同步）；两次 dispatch 纹理互不相交，无依赖
//     ⑤ 批 flow_upsample_dispatcher：正向 upsample(flowL1Fwd→initFwd, ×2)
//        + 反向 upsample(flowL1Bwd→initBwd, ×2) → end（同步 5）
//        批内依赖：读 ④输出（跨批已同步）；两次 dispatch 纹理互不相交，无依赖
//     ⑥ 批 flow_refine_dispatcher：正向 refine(prevL0,currL0,initFwd→flowFwd)
//        + 反向 refine(currL0,prevL0,initBwd→flowBwd) → end（同步 6）
//        批内依赖：读 ⑤初值（跨批已同步）；两次 dispatch 纹理互不相交，无依赖
//   各层 flow 正反向全程 GPU 内流转，不回 CPU（层间上采样亦 GPU 化）。
//
// R1 低分辨率反向流（low_res_backward=true 且 multi_level）：③~⑥ 各批只录
// 正向半批（反向 upsample/refine 跳过），循环后新增 1 个反向 upsample 批
//（flow_out_bwd[top] → flow_bwd_full 整图）；⑦ median 批反向分支改为对
// flow_bwd_full 跑中值输出 flow_bwd_median（apply_median=false 时 ⑧ warp
// 反向分支直读 flow_bwd_full，⑦½ 一致性批输入同 warp）；levels==1 或开关
// 关闭走原路径（上表批结构不变）。新增 staging 槽位 164/165，①⑩段过渡/
// 归位按 low_res_bwd 分支配对。批数变化：levels==2 时原 ③~⑥ 4 批 → 3 批
//（2 个正向半批 + 1 个反向整图 upsample 批）
//
// 描述符写入时机与 view 生命周期核查（R5 结论修正，原结论有致命漏洞）：
// dx12_descriptor_set::write 在录制期（dispatch → ensure_descriptor_set →
// set->write → update_descriptor_heaps）即调用 CreateUnorderedAccessView 将
// UAV 写入 shader-visible 堆；批尾执行仅 bind_to_command_list
// （SetDescriptorHeaps + RootDescriptorTable，不解引用纹理对象）。
// 但 rhi 描述符集缓存指纹（compute_shader.h build_descriptor_cache_key →
// write_resource_ptr，第二差分起改为 FNV-1a 指纹 + 桶内完整键二次比对，完整键
// 含 texture 原生句柄可拦下此类同地址错配）取的是 view 对象指针
//（unique_ptr<texture>::get()），
// 且批尾 end_batch_submit 前 descriptor_set_cache_ 不清空。批内多 pass 各自
// 在 pass 局部创建 view 的话：pass1 返回即析构，pass2 的 make_unique 因堆
// LIFO 分配复用 pass1 的对象地址 → 两 pass 指纹相同 → pass2 错误命中缓存
// 复用 pass1 的描述符集 → 绑定到正向纹理，反向纹理永不写入（静默垃圾输出）。
// 因此批内多 pass 的 view 必须提升到批作用域保活至批尾（run_batch 内容器
// 持有，两 pass 对象同时存活 → 地址不同 → 指纹不同）；view 保活不改变
// staging 保活——堆内 UAV 引用的 GPU 资源仍须存活至批尾 submit_and_wait，
// 由 staging（缓存或本函数局部持有）保活。
//
// 纹理生命周期（R9 重写）：全部 staging 走 LRU 缓存（容量 64，R9 前 8/32）——
// prev/curr 走通用段槽位 0/2（R5 起既有），中间纹理 R7/R8 曾因容量 8 不足而
// 局部持有、每帧重建 D3D12 堆资源（CreateCommittedResource，实测 87ms/帧对的
// 重要构成）；R9 起容量扩至 64 并为中间纹理开设独立槽位段（对照表见
// make_layer_slot/make_frame_slot），levels==4、N=4、apply_median、occlusion
// 最坏并存键数（prev/curr 2 + 层帧 6 + 层流 8 + 初值 6 + median 2 + warp 8 +
// blend 4 + vis 2 = 38）< 64，调用
// 内永不触发缓存驱逐（混用其他算子的残留键亦有余量），函数级存活安全。N > 4
// （factor > 5，公开 API 未设上限）时逐帧输出（warp/blend，N 个/组）超出逐帧
// 槽位段与容量安全余量，退回局部 unique_ptr 持有（R7 行为；局部对象析构即释放
// GPU 资源，销毁非 COMMON 状态资源在 D3D12 下合法），逐层纹理数量与 N 无关仍
// 全走缓存。
// 状态闭环（缓存复用前提：每帧结束归位 COMMON）：第⑩段统一收尾——prev/curr
// 与全部逐层/median/vis/warp 输出 record_retire_upload（UAV→COMMON），blend 输出
// record_download（UAV→COMMON→COPY_SOURCE→拷回→COMMON）；下帧 ① 段
// record_upload/record_uav_transition 的 COMMON→X StateBefore 假设成立。
// 已知取舍（R5 既有，R9 同一取舍）：批失败早退路径不执行⑩段，缓存纹理停留
// UAV 态，下帧过渡 StateBefore 不符（调用方失败即回退 CPU，不中途回 GPU 重入）
//
// tile 循环：640×480 下 tiles=1（单 dispatch）；tile>1 时各批内每 tile 一次
// dispatch（同一命令列表按录制序执行，各 tile 写同一纹理的互不重叠区域，
// 批内无依赖，正确性保持）。
std::vector<cv::Mat> generate_interpolated_frames_dx12_impl(
    rhi::device* device,
    rhi::compute_shader_dispatcher* flow_dispatcher,
    rhi::compute_shader_dispatcher* flow_upsample_dispatcher,
    rhi::compute_shader_dispatcher* flow_upsample_scale_dispatcher,
    rhi::compute_shader_dispatcher* flow_refine_dispatcher,
    rhi::compute_shader_dispatcher* flow_median_dispatcher,
    rhi::compute_shader_dispatcher* flow_consistency_dispatcher,
    rhi::compute_shader_dispatcher* warp_dispatcher,
    rhi::compute_shader_dispatcher* blend_dispatcher,
    rhi::compute_shader_dispatcher* blend_occlusion_dispatcher,
    rhi::command_pool* cmd_pool, gpu_texture_cache& cache,
    const cv::Mat& prev, const cv::Mat& curr,
    const std::vector<float>& time_ratios, const CV::interpolation::config& config,
    bool apply_median, bool occlusion_aware) {
    if (prev.empty() || curr.empty() || prev.size() != curr.size() || time_ratios.empty()) {
        print(MES::_war, "<CV_GPU> 合并插帧输入为空或尺寸不匹配");
        return {};
    }

    const int width = prev.cols;
    const int height = prev.rows;
    const size_t frame_count = time_ratios.size();

    // 纹理尺寸硬上限检查（tile 切分不解决纹理创建上限，超限回退）
    if (width > k_max_texture_dimension || height > k_max_texture_dimension) {
        print(MES::_war, "<CV_GPU> 图像尺寸超过GPU限制(" + std::to_string(k_max_texture_dimension) +
              ")，回退到CPU处理: " + std::to_string(width) + "x" + std::to_string(height));
        return cv::Mat();
    }

    // 合并 impl 覆盖 levels∈{1..4}（R13 泛化，原限 1/2/3；调用方按 m_dx12_uav_
    // load_additional_formats 已把不支持的设备强制 levels==1）。顶层 1/8 分辨率
    // full-search 搜 ±16 → 全分辨率有效 ±128px（levels==3 为 ±64px），快速
    // 位移不再撞搜索上限。levels>4（公开 API 经 make_pyramid_levels clamp 到
    // [1,4] 不可达）防御性拒绝回退逐级路径
    const int levels = make_pyramid_levels(config.pyramid_levels, width, height);
    if (levels > 4) {
        print(MES::_war, "<CV_GPU> 合并插帧不支持 levels=" + std::to_string(levels) +
              "（仅 1..4），回退逐级路径");
        return {};
    }
    const bool multi_level = (levels >= 2);
    const int top = levels - 1;  // 最粗层（full-search 层）索引
    // R1：块匹配块边长（clamp [4,16] 且偶数，非法回退 8），full-search 与
    // refine 共用同一值
    const int block_size = make_block_size(config.block_size);
    // R1：低分辨率反向流开关——仅 multi_level 且 config.low_res_backward 时
    // 走新路径：反向流只在顶层 full-search，跳过反向逐层 upsample+refine 批，
    // 顶层流一次 upsample 到整图；levels==1 或开关关闭完全走原路径（行为不变）。
    // 注意：multi_level 蕴含 TypedUAVLoadAdditionalFormats 可用（调用方不支持
    // 时已强制 levels==1），故 flow_bwd_full 的 rg32f UAV 读安全
    const bool low_res_bwd = multi_level && config.low_res_backward;
    // 各层尺寸（层 l = 层 l-1 pyrDown (d+1)/2，与 build_pyramid 构造一致；
    // levels≤4，索引 0..levels-1 有效。make_pyramid_levels 已保证最粗层每维
    // ≥ k_flow_min_level_dim=32（小图自动降层），各层尺寸天然 ≥1，无需额外保护）
    int level_w[4] = {width, 0, 0, 0};
    int level_h[4] = {height, 0, 0, 0};
    for (int l = 1; l < levels; ++l) {
        level_w[l] = (level_w[l - 1] + 1) / 2;
        level_h[l] = (level_h[l - 1] + 1) / 2;
    }

    try {
        Dx12ComputeFramework fw;
        if (!fw.create(device, "合并插帧", cmd_pool)) return {};

        cv::Mat prev_rgba = convert_to_rgba(prev);
        cv::Mat curr_rgba = convert_to_rgba(curr);
        const int original_channels = prev.channels();
        const std::vector<cv::Mat> prev_layers = build_pyramid(prev_rgba, levels);
        const std::vector<cv::Mat> curr_layers = build_pyramid(curr_rgba, levels);

        // ---- staging 资源规划（R9：全部走 LRU 缓存，槽位见 make_layer_slot/
        // make_frame_slot 对照表；缓存持有生命周期，跨调用复用省每帧
        // CreateCommittedResource。upload 复用前提是上次已归位 COMMON——第⑩段
        // 闭环；局部持有仅剩 N>4 时逐帧输出兜底）----
        // L0 输入帧（通用段槽位 0/2，R5 起既有）
        auto& prev_staging = acquire_dx12_staging(cache, fw.dx12_dev->get_d3d12_device(),
            width, height, rhi::texture_format::r8g8b8a8_unorm, 0, false);
        auto& curr_staging = acquire_dx12_staging(cache, fw.dx12_dev->get_d3d12_device(),
            width, height, rhi::texture_format::r8g8b8a8_unorm, 1, false);

        // 中间纹理均为 upload 型 staging（有 GPU 纹理、无 CPU readback 缓冲，
        // GPU 读写不受 staging_type 影响）；仅 blend 输出用 readback 型（带回读
        // 缓冲，供 record_download 拷回）。局部持有兜底（N>4 的逐帧输出）：
        using staging_ptr = std::unique_ptr<rhi::directx12::dx12_texture_staging>;
        std::vector<staging_ptr> local_stagings; // 兜底持有（缓存外的极少数场景）
        auto make_staging_local = [&](int w, int h, rhi::texture_format fmt,
                                      bool readback = false)
            -> rhi::directx12::dx12_texture_staging* {
            rhi::directx12::texture_staging_desc desc;
            desc.width = static_cast<uint32_t>(w);
            desc.height = static_cast<uint32_t>(h);
            desc.format = fmt;
            desc.staging_type = readback ? rhi::directx12::texture_staging_type::readback
                                         : rhi::directx12::texture_staging_type::upload;
            local_stagings.push_back(std::make_unique<rhi::directx12::dx12_texture_staging>(
                fw.dx12_dev->get_d3d12_device(), desc));
            return local_stagings.back().get();
        };
        // 缓存获取或局部兜底（slot < 通用段上限不冲突即缓存；中间纹理槽位均
        // ≥64 恒可缓存，本 lambda 仅为逐帧输出超 N>4 时提供非缓存出口）
        auto acquire_or_local = [&](int w, int h, rhi::texture_format fmt, uint32_t slot,
                                    bool readback)
            -> rhi::directx12::dx12_texture_staging* {
            if (slot != 0xFFFFFFFFu) {
                return &acquire_dx12_staging_slot(cache, fw.dx12_dev->get_d3d12_device(),
                                                 w, h, fmt, slot, readback);
            }
            return make_staging_local(w, h, fmt, readback);
        };
        // 每中间帧输出纹理：i < k_max_cached_middle_frames 走缓存（逐帧段槽位），
        // 否则槽位传空标记走局部兜底（R7 行为）：
        //   out1_i = warp(prev, flow_fwd, t_i) 输出（dir0）；out2_i = warp(curr,
        //   flow_bwd, 1-t_i) 输出（dir1）（rgba8 upload）；blend_i =
        //   blend(out1_i, out2_i) 读回输出（rgba8 readback，带 CPU 回读缓冲）
        std::vector<rhi::directx12::dx12_texture_staging*>
            out1_staging(frame_count), out2_staging(frame_count),
            blend_out_staging(frame_count);
        for (size_t i = 0; i < frame_count; ++i) {
            const bool i_cached = (i < k_max_cached_middle_frames);
            out1_staging[i] = acquire_or_local(
                width, height, rhi::texture_format::r8g8b8a8_unorm,
                i_cached ? make_frame_slot(static_cast<uint32_t>(i), 0, 0) : 0xFFFFFFFFu,
                false);
            out2_staging[i] = acquire_or_local(
                width, height, rhi::texture_format::r8g8b8a8_unorm,
                i_cached ? make_frame_slot(static_cast<uint32_t>(i), 0, 1) : 0xFFFFFFFFu,
                false);
            blend_out_staging[i] = acquire_or_local(
                width, height, rhi::texture_format::r8g8b8a8_unorm,
                i_cached ? make_frame_slot(static_cast<uint32_t>(i), 1, 0) : 0xFFFFFFFFu,
                true);
        }
        // 逐层中间纹理（按层索引组织，levels≤4（R13 泛化）；R9 起全走缓存，
        // 逐层段槽位）：
        //   层帧输入（rgba8，refine 批读）：索引 1..levels-1 有效（L0 用上方
        //   缓存 staging，索引 0 空置），上传 build_pyramid 对应层
        //   层流输出（rg32f，层 l 尺寸）：flow_out[l] = 层 l 的 full-search
        //   （l==top）或 refine（l<top）输出；flow_out[0] 即 warp 输入流
        //   层 refine 初值（rg32f，层 l 尺寸，upsample 批写 refine 批读）：
        //   索引 0..levels-2 有效（levels==1 时为空）
        std::vector<rhi::directx12::dx12_texture_staging*>
            prev_layer_staging(static_cast<size_t>(levels)),
            curr_layer_staging(static_cast<size_t>(levels));
        std::vector<rhi::directx12::dx12_texture_staging*> flow_out_fwd(static_cast<size_t>(levels)),
            flow_out_bwd(static_cast<size_t>(levels));
        std::vector<rhi::directx12::dx12_texture_staging*> init_fwd(static_cast<size_t>(levels - 1)),
            init_bwd(static_cast<size_t>(levels - 1));
        // R8：L0 最终层 median 输出（rg32f，整图尺寸，逐层段 kind3 槽位）。
        // apply_median 时 warp 输入改为这两张纹理，原 flow_out_fwd/bwd[0] 退为
        // median 输入；apply_median=false（设备不支持 TypedUAVLoadAdditional-
        // Formats，median 读 rg32f load 未保证）时空置，warp 直读 refine/
        // full-search 输出（R7 行为）
        rhi::directx12::dx12_texture_staging* flow_median_fwd = nullptr;
        rhi::directx12::dx12_texture_staging* flow_median_bwd = nullptr;
        if (apply_median) {
            // R2：光流链全链 rg16f 半精度（FP16 存储 FP32 计算，带宽减半）
            flow_median_fwd = &acquire_dx12_staging_slot(
                cache, fw.dx12_dev->get_d3d12_device(), width, height,
                rhi::texture_format::r16g16_float, make_layer_slot(0, 0, 3), false);
            flow_median_bwd = &acquire_dx12_staging_slot(
                cache, fw.dx12_dev->get_d3d12_device(), width, height,
                rhi::texture_format::r16g16_float, make_layer_slot(0, 1, 3), false);
        }
        // R13：遮挡感知混合的可见性图（rg16f，整图尺寸，可见性段槽位 160+kind；
        // R2 全链半精度）。
        // 由 R10 的两张 r32f（正反各一）合并为单张两通道打包
        //（x=vis_fwd/y=vis_bwd）——下游 ⑦¾ vis 中值批复用 flow_median 同格式
        // 算子需 RG 双通道打包。rg16f 的 UAV load 依赖 TypedUAVLoadAdditional-
        // Formats（与 median/refine/upsample 读流同一约束）；一致性批读流 +
        // 中值批读写 vis 均为 R32G32_FLOAT——调用方已经同一 flag 门控
        // occlusion_aware。false 时不创建（零新增开销，record_uav_transition/
        // retire 亦分支化，避免对空指针调用）：
        //   vis_map_staging  = ⑦½ 一致性批输出（原始 vis，槽位 160）
        //   vis_median_staging = ⑦¾ vis 中值批输出（遮挡 blend 读，槽位 161）
        rhi::directx12::dx12_texture_staging* vis_map_staging = nullptr;
        rhi::directx12::dx12_texture_staging* vis_median_staging = nullptr;
        if (occlusion_aware) {
            vis_map_staging = &acquire_dx12_staging_slot(
                cache, fw.dx12_dev->get_d3d12_device(), width, height,
                rhi::texture_format::r16g16_float, make_vis_slot(0), false);
            vis_median_staging = &acquire_dx12_staging_slot(
                cache, fw.dx12_dev->get_d3d12_device(), width, height,
                rhi::texture_format::r16g16_float, make_vis_slot(1), false);
        }
        // R1：低分辨率反向流整图 staging（low_res_bwd 时才创建，零关闭开销）：
        //   flow_bwd_full = 顶层反向流一次 upsample 到整图（低分辨率反向流段槽位
        //     164，供 ⑦ median 反向分支 / ⑦½ 一致性 / ⑧ warp 反向分支读）；
        //   flow_bwd_median = apply_median 时对 flow_bwd_full 的中值输出（槽位
        //     165，warp 反向分支读）。此时原 flow_median_bwd 不再写入（warp 反向
        //     分支不再读它），其 UAV 过渡/归位保持（空过渡无害，生命周期统一）
        rhi::directx12::dx12_texture_staging* flow_bwd_full = nullptr;
        rhi::directx12::dx12_texture_staging* flow_bwd_median = nullptr;
        if (low_res_bwd) {
            flow_bwd_full = &acquire_dx12_staging_slot(
                cache, fw.dx12_dev->get_d3d12_device(), width, height,
                rhi::texture_format::r16g16_float, make_low_res_bwd_slot(0), false);
            if (apply_median) {
                flow_bwd_median = &acquire_dx12_staging_slot(
                    cache, fw.dx12_dev->get_d3d12_device(), width, height,
                    rhi::texture_format::r16g16_float, make_low_res_bwd_slot(1), false);
            }
        }
        bool staging_ok = true;
        for (int l = 0; l < levels; ++l) {
            flow_out_fwd[l] = &acquire_dx12_staging_slot(
                cache, fw.dx12_dev->get_d3d12_device(), level_w[l], level_h[l],
                rhi::texture_format::r16g16_float,
                make_layer_slot(static_cast<uint32_t>(l), 0, 1), false);
            flow_out_bwd[l] = &acquire_dx12_staging_slot(
                cache, fw.dx12_dev->get_d3d12_device(), level_w[l], level_h[l],
                rhi::texture_format::r16g16_float,
                make_layer_slot(static_cast<uint32_t>(l), 1, 1), false);
            if (l >= 1) {
                prev_layer_staging[l] = &acquire_dx12_staging_slot(
                    cache, fw.dx12_dev->get_d3d12_device(), level_w[l], level_h[l],
                    rhi::texture_format::r8g8b8a8_unorm,
                    make_layer_slot(static_cast<uint32_t>(l), 0, 0), false);
                curr_layer_staging[l] = &acquire_dx12_staging_slot(
                    cache, fw.dx12_dev->get_d3d12_device(), level_w[l], level_h[l],
                    rhi::texture_format::r8g8b8a8_unorm,
                    make_layer_slot(static_cast<uint32_t>(l), 1, 0), false);
            }
            if (l + 1 < levels) {
                init_fwd[l] = &acquire_dx12_staging_slot(
                    cache, fw.dx12_dev->get_d3d12_device(), level_w[l], level_h[l],
                    rhi::texture_format::r16g16_float,
                    make_layer_slot(static_cast<uint32_t>(l), 0, 2), false);
                init_bwd[l] = &acquire_dx12_staging_slot(
                    cache, fw.dx12_dev->get_d3d12_device(), level_w[l], level_h[l],
                    rhi::texture_format::r16g16_float,
                    make_layer_slot(static_cast<uint32_t>(l), 1, 2), false);
            }
            staging_ok = staging_ok && flow_out_fwd[l] && flow_out_bwd[l] &&
                         (l == 0 || (prev_layer_staging[l] && curr_layer_staging[l])) &&
                         (l + 1 >= levels || (init_fwd[l] && init_bwd[l]));
        }
        staging_ok = staging_ok &&
                     std::all_of(out1_staging.begin(), out1_staging.end(),
                                 [](const rhi::directx12::dx12_texture_staging* p) {
                                     return p != nullptr;
                                 }) &&
                     std::all_of(out2_staging.begin(), out2_staging.end(),
                                 [](const rhi::directx12::dx12_texture_staging* p) {
                                     return p != nullptr;
                                 }) &&
                     std::all_of(blend_out_staging.begin(), blend_out_staging.end(),
                                 [](const rhi::directx12::dx12_texture_staging* p) {
                                     return p != nullptr;
                                 }) &&
                     (!apply_median || (flow_median_fwd && flow_median_bwd)) &&
                     (!occlusion_aware || (vis_map_staging && vis_median_staging)) &&
                     // R1：低分辨率反向流 staging（low_res_bwd 时要求创建成功）
                     (!low_res_bwd || flow_bwd_full) &&
                     (!(low_res_bwd && apply_median) || flow_bwd_median);
        if (!staging_ok) {
            print(MES::_err, "<CV_GPU> 合并插帧创建中间staging失败");
            return {};
        }

        // ---- CPU 侧数据准备：各层帧内容写入上传缓冲（map 阶段，GPU 命令稍后） ----
        if (!fw.upload_staging(prev_staging, prev_rgba.data,
                               static_cast<size_t>(width) * 4, "合并插帧") ||
            !fw.upload_staging(curr_staging, curr_rgba.data,
                               static_cast<size_t>(width) * 4, "合并插帧")) {
            return cv::Mat();
        }
        for (int l = 1; l < levels; ++l) {
            if (!fw.upload_staging(*prev_layer_staging[l], prev_layers[l].data,
                                   static_cast<size_t>(level_w[l]) * 4, "合并插帧") ||
                !fw.upload_staging(*curr_layer_staging[l], curr_layers[l].data,
                                   static_cast<size_t>(level_w[l]) * 4, "合并插帧")) {
                return cv::Mat();
            }
        }

        // ---- 批执行辅助：begin_batch → 录制（回调）→ end_batch_submit ----
        // view 保活陷阱（P0 关键，勿删）：批内多 pass 的 view 必须保活至批尾。
        // 描述符集缓存指纹用 view 对象指针（unique_ptr<texture>::get()），pass
        // 局部 view 析构后下一 pass 新建同尺寸 view 会复用同一堆地址 → 指纹
        // 相同 → 错误命中缓存复用上一 pass 的描述符集（绑定到错误纹理）。
        // 故每批用 view_keepalive 持有该批全部 view 至 run_batch 返回（批尾
        // end_batch_submit 执行完后才析构）；reserve_views 须 ≥ 该批全部 pass 的
        // view 总数（R7 多帧 warp 批 = 6×帧数、blend 批 = 3×帧数、R10 遮挡
        // blend 批 = 4×帧数），避免绑定后 vector 扩容移动元素使已绑定的对象
        // 指针失效。
        // 异常安全：录制段任何异常都必须 end_batch_submit 退出批模式（幂等：
        // 非批模式/空批安全复位），否则 dispatcher 残留 batch_active_，后续
        // dispatch 会被静默录进残批
        using view_keepalive_list = std::vector<std::unique_ptr<rhi::texture>>;
        auto run_batch = [&](rhi::compute_shader_dispatcher* disp, const char* tag,
                             size_t reserve_views,
                             const std::function<bool(view_keepalive_list&)>& record_fn) -> bool {
            view_keepalive_list view_keepalive;
            view_keepalive.reserve(reserve_views);
            disp->begin_batch();
            bool record_ok = true;
            std::string record_error;
            try {
                record_ok = record_fn(view_keepalive);
            } catch (const std::exception& e) {
                record_ok = false;
                record_error = e.what();
            } catch (...) {
                record_ok = false;
                record_error = "未知异常";
            }
            auto batch_result = disp->end_batch_submit();
            if (!record_ok || !batch_result.success) {
                print(MES::_err, "<CV_GPU> 合并插帧 " + std::string(tag) +
                      " 批处理失败: " +
                      (record_error.empty() ? batch_result.error_message : record_error));
                return false;
            }
            return true;
        };

        // 描述符集布局（各批 pass 内经 create_and_bind_descriptor_set 复用声明）
        const std::vector<rhi::descriptor_binding> bindings_2 = {
            {0, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };
        const std::vector<rhi::descriptor_binding> bindings_3 = {
            {0, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };
        const std::vector<rhi::descriptor_binding> bindings_4 = {
            {0, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {3, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };
        // R13：遮挡感知混合 4 绑定（f1/f2/vis_map/out，声明仿 bindings_3 风格；
        // vis 为单张 rg32f 两通道打包 x=vis_fwd/y=vis_bwd，原两张 r32f 绑定
        // 合并）。命名区别于上方法 refine 的 bindings_4（同为 4 绑定布局，
        // 数值等价，独立命名避免重名混淆）
        const std::vector<rhi::descriptor_binding> blend_occlusion_bindings = {
            {0, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {3, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };

        // ---- ② full-search pass（正向：prev→curr；反向：调用方交换输入） ----
        // 输入帧/输出流 staging 参数化：multi_level 用 L1 尺寸纹理，
        // 单层直接用 L0（整图）纹理输出到 flow_fwd/flow_bwd
        // views：批作用域保活容器（见 run_batch 内陷阱注释），view 对象创建
        // 直接进容器——不可先建局部再 move（move 后原 unique_ptr 为空，
        // write_resource_ptr 指纹取到 0，两 pass 指纹仍会碰撞）
        auto record_full_search_pass = [&](rhi::directx12::dx12_texture_staging& prev_stg,
                                           rhi::directx12::dx12_texture_staging& curr_stg,
                                           rhi::directx12::dx12_texture_staging& flow_out_stg,
                                           int fw_w, int fw_h,
                                           view_keepalive_list& views) -> bool {
            const size_t view_base = views.size();
            views.push_back(prev_stg.create_texture_view(device));
            views.push_back(curr_stg.create_texture_view(device));
            views.push_back(flow_out_stg.create_texture_view(device));
            auto& prev_view = views[view_base];
            auto& curr_view = views[view_base + 1];
            auto& flow_view = views[view_base + 2];
            if (!prev_view || !curr_view || !flow_view) {
                print(MES::_err, "<CV_GPU> 合并插帧创建纹理视图失败");
                return false;
            }
            if (!flow_dispatcher->create_and_bind_descriptor_set(bindings_3)) {
                print(MES::_err, "<CV_GPU> 合并插帧创建描述符集失败");
                return false;
            }
            flow_dispatcher->bind_storage_image(0, &prev_view);
            flow_dispatcher->bind_storage_image(1, &curr_view);
            flow_dispatcher->bind_storage_image(2, &flow_view);

            const tile_grid grid = make_tile_grid(
                fw_w, fw_h, make_max_tile_dim(device, 8, k_max_texture_dimension));
            for (int ty = 0; ty < grid.tiles_y; ++ty) {
                for (int tx = 0; tx < grid.tiles_x; ++tx) {
                    const int offset_x = tx * grid.tile_w;
                    const int offset_y = ty * grid.tile_h;
                    const int end_x = std::min(offset_x + grid.tile_w, fw_w);
                    const int end_y = std::min(offset_y + grid.tile_h, fw_h);
                    flow_dispatcher->set_push_constants(make_flow_push_constants(
                        fw_w, fw_h, block_size, 16.0f, offset_x, offset_y, end_x, end_y,
                        config.flow_subpixel));
                    auto result = flow_dispatcher->dispatch_global(
                        static_cast<uint32_t>(end_x - offset_x),
                        static_cast<uint32_t>(end_y - offset_y));
                    if (!result.success) {
                        print(MES::_err, "<CV_GPU> 合并插帧 OpticalFlow dispatch failed: " +
                              result.error_message);
                        return false;
                    }
                }
            }
            return true;
        };

        // ---- ③ upsample pass：上层流 ×2 双线性上采样为本层初值（R5 新增） ----
        // views：批作用域保活容器（见 run_batch 内陷阱注释），创建直接进容器
        // 尺寸参数化（R6）：src=上层（粗）流尺寸，dst=本层（细）输出尺寸
        // R1 修复：dispatcher 参数化——金字塔 2× 批传 flow_upsample_dispatcher，
        // low_res_backward 反向整图批传 flow_upsample_scale_dispatcher（倍率
        // 自适应，levels>=3 时 2× 算子坐标/幅值倍率错误）
        auto record_upsample_pass = [&](rhi::compute_shader_dispatcher* ups_disp,
                                        rhi::directx12::dx12_texture_staging& src_stg,
                                        rhi::directx12::dx12_texture_staging& dst_stg,
                                        int src_w, int src_h, int dst_w, int dst_h,
                                        view_keepalive_list& views) -> bool {
            const size_t view_base = views.size();
            views.push_back(src_stg.create_texture_view(device));
            views.push_back(dst_stg.create_texture_view(device));
            auto& src_view = views[view_base];
            auto& dst_view = views[view_base + 1];
            if (!src_view || !dst_view) {
                print(MES::_err, "<CV_GPU> 合并插帧创建纹理视图失败");
                return false;
            }
            if (!ups_disp->create_and_bind_descriptor_set(bindings_2)) {
                print(MES::_err, "<CV_GPU> 合并插帧创建描述符集失败");
                return false;
            }
            ups_disp->bind_storage_image(0, &src_view);
            ups_disp->bind_storage_image(1, &dst_view);

            // tile 按本层（输出）尺寸切分，local_size 与光流一致 8×8
            const tile_grid grid = make_tile_grid(
                dst_w, dst_h, make_max_tile_dim(device, 8, k_max_texture_dimension));
            for (int ty = 0; ty < grid.tiles_y; ++ty) {
                for (int tx = 0; tx < grid.tiles_x; ++tx) {
                    const int offset_x = tx * grid.tile_w;
                    const int offset_y = ty * grid.tile_h;
                    const int end_x = std::min(offset_x + grid.tile_w, dst_w);
                    const int end_y = std::min(offset_y + grid.tile_h, dst_h);
                    ups_disp->set_push_constants(
                        make_flow_upsample_push_constants(
                            src_w, src_h, dst_w, dst_h, offset_x, offset_y, end_x, end_y));
                    auto result = ups_disp->dispatch_global(
                        static_cast<uint32_t>(end_x - offset_x),
                        static_cast<uint32_t>(end_y - offset_y));
                    if (!result.success) {
                        print(MES::_err, "<CV_GPU> 合并插帧 FlowUpsample dispatch failed: " +
                              result.error_message);
                        return false;
                    }
                }
            }
            return true;
        };

        // ---- ④ refine pass：本层帧 + 本层初值流 → 本层精细流 ----
        // views：批作用域保活容器（见 run_batch 内陷阱注释），创建直接进容器
        // 尺寸参数化（R6）：rw/rh = 本层帧与流尺寸（levels==2 时即 L0 整图）
        auto record_refine_pass = [&](rhi::directx12::dx12_texture_staging& prev_stg,
                                      rhi::directx12::dx12_texture_staging& curr_stg,
                                      rhi::directx12::dx12_texture_staging& init_stg,
                                      rhi::directx12::dx12_texture_staging& flow_out_stg,
                                      int rw, int rh,
                                      view_keepalive_list& views) -> bool {
            const size_t view_base = views.size();
            views.push_back(prev_stg.create_texture_view(device));
            views.push_back(curr_stg.create_texture_view(device));
            views.push_back(init_stg.create_texture_view(device));
            views.push_back(flow_out_stg.create_texture_view(device));
            auto& prev_view = views[view_base];
            auto& curr_view = views[view_base + 1];
            auto& init_view = views[view_base + 2];
            auto& flow_view = views[view_base + 3];
            if (!prev_view || !curr_view || !init_view || !flow_view) {
                print(MES::_err, "<CV_GPU> 合并插帧创建纹理视图失败");
                return false;
            }
            if (!flow_refine_dispatcher->create_and_bind_descriptor_set(bindings_4)) {
                print(MES::_err, "<CV_GPU> 合并插帧创建描述符集失败");
                return false;
            }
            flow_refine_dispatcher->bind_storage_image(0, &prev_view);
            flow_refine_dispatcher->bind_storage_image(1, &curr_view);
            flow_refine_dispatcher->bind_storage_image(2, &init_view);
            flow_refine_dispatcher->bind_storage_image(3, &flow_view);

            const tile_grid grid = make_tile_grid(
                rw, rh, make_max_tile_dim(device, 8, k_max_texture_dimension));
            for (int ty = 0; ty < grid.tiles_y; ++ty) {
                for (int tx = 0; tx < grid.tiles_x; ++tx) {
                    const int offset_x = tx * grid.tile_w;
                    const int offset_y = ty * grid.tile_h;
                    const int end_x = std::min(offset_x + grid.tile_w, rw);
                    const int end_y = std::min(offset_y + grid.tile_h, rh);
                    flow_refine_dispatcher->set_push_constants(
                        make_flow_refine_push_constants(
                            rw, rh, block_size, k_flow_refine_search_radius,
                            offset_x, offset_y, end_x, end_y, config.flow_subpixel,
                            config.refine_static_skip));
                    auto result = flow_refine_dispatcher->dispatch_global(
                        static_cast<uint32_t>(end_x - offset_x),
                        static_cast<uint32_t>(end_y - offset_y));
                    if (!result.success) {
                        print(MES::_err, "<CV_GPU> 合并插帧 FlowRefine dispatch failed: " +
                              result.error_message);
                        return false;
                    }
                }
            }
            return true;
        };

        // ---- ④½ median pass（R8）：L0 最终层流 3×3 中值滤波（edge-preserving，
        // 抑制块匹配整数量化 + 逐像素独立 SAD 的孤立噪点 → 实机边缘抖动根因） ----
        // views：批作用域保活容器（见 run_batch 内陷阱注释），创建直接进容器；
        // 尺寸固定整图（仅 L0 最终层做一次，中间层不做省成本）
        auto record_median_pass = [&](rhi::directx12::dx12_texture_staging& src_stg,
                                      rhi::directx12::dx12_texture_staging& dst_stg,
                                      view_keepalive_list& views) -> bool {
            const size_t view_base = views.size();
            views.push_back(src_stg.create_texture_view(device));
            views.push_back(dst_stg.create_texture_view(device));
            auto& src_view = views[view_base];
            auto& dst_view = views[view_base + 1];
            if (!src_view || !dst_view) {
                print(MES::_err, "<CV_GPU> 合并插帧创建纹理视图失败");
                return false;
            }
            if (!flow_median_dispatcher->create_and_bind_descriptor_set(bindings_2)) {
                print(MES::_err, "<CV_GPU> 合并插帧创建描述符集失败");
                return false;
            }
            flow_median_dispatcher->bind_storage_image(0, &src_view);
            flow_median_dispatcher->bind_storage_image(1, &dst_view);

            // tile 按整图尺寸切分，local_size 与 warp/blend 一致 16×16
            const tile_grid grid = make_tile_grid(
                width, height, make_max_tile_dim(device, 16, k_max_texture_dimension));
            for (int ty = 0; ty < grid.tiles_y; ++ty) {
                for (int tx = 0; tx < grid.tiles_x; ++tx) {
                    const int offset_x = tx * grid.tile_w;
                    const int offset_y = ty * grid.tile_h;
                    const int end_x = std::min(offset_x + grid.tile_w, width);
                    const int end_y = std::min(offset_y + grid.tile_h, height);
                    flow_median_dispatcher->set_push_constants(
                        make_flow_median_push_constants(
                            width, height, offset_x, offset_y, end_x, end_y));
                    auto result = flow_median_dispatcher->dispatch_global(
                        static_cast<uint32_t>(end_x - offset_x),
                        static_cast<uint32_t>(end_y - offset_y));
                    if (!result.success) {
                        print(MES::_err, "<CV_GPU> 合并插帧 FlowMedian dispatch failed: " +
                              result.error_message);
                        return false;
                    }
                }
            }
            return true;
        };

        // ---- ⑦½ consistency pass（R10，R13 输出合单张 rg32f）：正反流一致性
        // 检测一次产出正反两通道可见性图（单 dispatch 双向分支，读 2 写 1 无
        // 批内依赖；visMap x=vis_fwd/y=vis_bwd） ----
        // views：批作用域保活容器（见 run_batch 内陷阱注释），创建直接进容器；
        // 尺寸固定整图（vis 图与 L0 流同尺寸）
        auto record_flow_consistency_pass = [&](rhi::directx12::dx12_texture_staging& fwd_stg,
                                                rhi::directx12::dx12_texture_staging& bwd_stg,
                                                rhi::directx12::dx12_texture_staging& vis_map_stg,
                                                view_keepalive_list& views) -> bool {
            const size_t view_base = views.size();
            views.push_back(fwd_stg.create_texture_view(device));
            views.push_back(bwd_stg.create_texture_view(device));
            views.push_back(vis_map_stg.create_texture_view(device));
            auto& fwd_view = views[view_base];
            auto& bwd_view = views[view_base + 1];
            auto& vis_map_view = views[view_base + 2];
            if (!fwd_view || !bwd_view || !vis_map_view) {
                print(MES::_err, "<CV_GPU> 合并插帧创建纹理视图失败");
                return false;
            }
            if (!flow_consistency_dispatcher->create_and_bind_descriptor_set(bindings_3)) {
                print(MES::_err, "<CV_GPU> 合并插帧创建描述符集失败");
                return false;
            }
            flow_consistency_dispatcher->bind_storage_image(0, &fwd_view);
            flow_consistency_dispatcher->bind_storage_image(1, &bwd_view);
            flow_consistency_dispatcher->bind_storage_image(2, &vis_map_view);

            // tile 按整图尺寸切分，local_size 与 median/warp/blend 一致 16×16
            const tile_grid grid = make_tile_grid(
                width, height, make_max_tile_dim(device, 16, k_max_texture_dimension));
            for (int ty = 0; ty < grid.tiles_y; ++ty) {
                for (int tx = 0; tx < grid.tiles_x; ++tx) {
                    const int offset_x = tx * grid.tile_w;
                    const int offset_y = ty * grid.tile_h;
                    const int end_x = std::min(offset_x + grid.tile_w, width);
                    const int end_y = std::min(offset_y + grid.tile_h, height);
                    flow_consistency_dispatcher->set_push_constants(
                        make_flow_consistency_push_constants(
                            width, height, offset_x, offset_y, end_x, end_y));
                    auto result = flow_consistency_dispatcher->dispatch_global(
                        static_cast<uint32_t>(end_x - offset_x),
                        static_cast<uint32_t>(end_y - offset_y));
                    if (!result.success) {
                        print(MES::_err, "<CV_GPU> 合并插帧 FlowConsistency dispatch failed: " +
                              result.error_message);
                        return false;
                    }
                }
            }
            return true;
        };

        // ---- ⑤ warp pass：帧 + 光流 → 补偿帧（rgba8，⑥ blend 的输入） ----
        // views：批作用域保活容器（见 run_batch 内陷阱注释），创建直接进容器
        auto record_warp_pass = [&](rhi::directx12::dx12_texture_staging& frame_stg,
                                    rhi::directx12::dx12_texture_staging& flow_stg,
                                    rhi::directx12::dx12_texture_staging& out_stg,
                                    float ratio,
                                    view_keepalive_list& views) -> bool {
            const size_t view_base = views.size();
            views.push_back(frame_stg.create_texture_view(device));
            views.push_back(flow_stg.create_texture_view(device));
            views.push_back(out_stg.create_texture_view(device));
            auto& frame_view = views[view_base];
            auto& flow_view = views[view_base + 1];
            auto& out_view = views[view_base + 2];
            if (!frame_view || !flow_view || !out_view) {
                print(MES::_err, "<CV_GPU> 合并插帧创建纹理视图失败");
                return false;
            }
            if (!warp_dispatcher->create_and_bind_descriptor_set(bindings_3)) {
                print(MES::_err, "<CV_GPU> 合并插帧创建描述符集失败");
                return false;
            }
            warp_dispatcher->bind_storage_image(0, &frame_view);
            warp_dispatcher->bind_storage_image(1, &flow_view);
            warp_dispatcher->bind_storage_image(2, &out_view);

            const tile_grid grid = make_tile_grid(
                width, height, make_max_tile_dim(device, 16, k_max_texture_dimension));
            for (int ty = 0; ty < grid.tiles_y; ++ty) {
                for (int tx = 0; tx < grid.tiles_x; ++tx) {
                    const int offset_x = tx * grid.tile_w;
                    const int offset_y = ty * grid.tile_h;
                    const int end_x = std::min(offset_x + grid.tile_w, width);
                    const int end_y = std::min(offset_y + grid.tile_h, height);
                    warp_dispatcher->set_push_constants(make_warp_push_constants(
                        width, height, ratio, offset_x, offset_y, end_x, end_y));
                    auto result = warp_dispatcher->dispatch_global(
                        static_cast<uint32_t>(end_x - offset_x),
                        static_cast<uint32_t>(end_y - offset_y));
                    if (!result.success) {
                        print(MES::_err, "<CV_GPU> 合并插帧 MotionCompensate dispatch failed: " +
                              result.error_message);
                        return false;
                    }
                }
            }
            return true;
        };

        // ---- ⑥ blend pass：两补偿帧加权混合 → 输出（rgba8 readback） ----
        // views：批作用域保活容器（见 run_batch 内陷阱注释），创建直接进容器。
        // 单 pass 无指纹碰撞，但为一致性同样经容器保活
        // R7 参数化：输入/输出 staging 与权重逐 dispatch 传入（多中间帧批内
        // 各 dispatch 写不同输出纹理）
        auto record_blend_pass = [&](rhi::directx12::dx12_texture_staging& f1_stg,
                                     rhi::directx12::dx12_texture_staging& f2_stg,
                                     rhi::directx12::dx12_texture_staging& out_stg,
                                     float weight1, float weight2,
                                     view_keepalive_list& views) -> bool {
            const size_t view_base = views.size();
            views.push_back(f1_stg.create_texture_view(device));
            views.push_back(f2_stg.create_texture_view(device));
            views.push_back(out_stg.create_texture_view(device));
            auto& f1_view = views[view_base];
            auto& f2_view = views[view_base + 1];
            auto& out_view = views[view_base + 2];
            if (!f1_view || !f2_view || !out_view) {
                print(MES::_err, "<CV_GPU> 合并插帧创建纹理视图失败");
                return false;
            }
            if (!blend_dispatcher->create_and_bind_descriptor_set(bindings_3)) {
                print(MES::_err, "<CV_GPU> 合并插帧创建描述符集失败");
                return false;
            }
            blend_dispatcher->bind_storage_image(0, &f1_view);
            blend_dispatcher->bind_storage_image(1, &f2_view);
            blend_dispatcher->bind_storage_image(2, &out_view);

            const tile_grid grid = make_tile_grid(
                width, height, make_max_tile_dim(device, 16, k_max_texture_dimension));
            for (int ty = 0; ty < grid.tiles_y; ++ty) {
                for (int tx = 0; tx < grid.tiles_x; ++tx) {
                    const int offset_x = tx * grid.tile_w;
                    const int offset_y = ty * grid.tile_h;
                    const int end_x = std::min(offset_x + grid.tile_w, width);
                    const int end_y = std::min(offset_y + grid.tile_h, height);
                    // 权重与 blend_frames_dx12_impl 一致：frame1（warp prev 输出）
                    // 权重 1-ratio，frame2（warp curr 输出）权重 ratio；
                    // R3：空洞填充开关（warp alpha 有效性标记）
                    blend_dispatcher->set_push_constants(make_blend_push_constants(
                        width, height, weight1, weight2,
                        offset_x, offset_y, end_x, end_y, config.hole_filling));
                    auto result = blend_dispatcher->dispatch_global(
                        static_cast<uint32_t>(end_x - offset_x),
                        static_cast<uint32_t>(end_y - offset_y));
                    if (!result.success) {
                        print(MES::_err, "<CV_GPU> 合并插帧 FrameBlend dispatch failed: " +
                              result.error_message);
                        return false;
                    }
                }
            }
            return true;
        };

        // ---- ⑥' occlusion blend pass（R10，R13 vis 合单张 rg32f）：两补偿帧 +
        // 可见性图（⑦¾ 中值输出）→ 权重按可见性自适应的混合输出
        //（rgba8 readback；消除运动边缘拖尾） ----
        // views：批作用域保活容器（见 run_batch 内陷阱注释），创建直接进容器。
        // 单 pass 无指纹碰撞，但为一致性同样经容器保活；每 pass 4 view
        //（f1/f2/vis_map/out），权重由着色器按 t 与 vis 自算，push 常量仅传 t
        //（仿 record_blend_pass，逐 dispatch 参数化）。
        // vis 改 coord 直读，着色器不再读光流场，flow 参数移除
        auto record_blend_occlusion_pass = [&](rhi::directx12::dx12_texture_staging& f1_stg,
                                               rhi::directx12::dx12_texture_staging& f2_stg,
                                               rhi::directx12::dx12_texture_staging& vis_map_stg,
                                               rhi::directx12::dx12_texture_staging& out_stg,
                                               float ratio,
                                               view_keepalive_list& views) -> bool {
            const size_t view_base = views.size();
            views.push_back(f1_stg.create_texture_view(device));
            views.push_back(f2_stg.create_texture_view(device));
            views.push_back(vis_map_stg.create_texture_view(device));
            views.push_back(out_stg.create_texture_view(device));
            auto& f1_view = views[view_base];
            auto& f2_view = views[view_base + 1];
            auto& vis_map_view = views[view_base + 2];
            auto& out_view = views[view_base + 3];
            if (!f1_view || !f2_view || !vis_map_view || !out_view) {
                print(MES::_err, "<CV_GPU> 合并插帧创建纹理视图失败");
                return false;
            }
            if (!blend_occlusion_dispatcher->create_and_bind_descriptor_set(blend_occlusion_bindings)) {
                print(MES::_err, "<CV_GPU> 合并插帧创建描述符集失败");
                return false;
            }
            blend_occlusion_dispatcher->bind_storage_image(0, &f1_view);
            blend_occlusion_dispatcher->bind_storage_image(1, &f2_view);
            blend_occlusion_dispatcher->bind_storage_image(2, &vis_map_view);
            blend_occlusion_dispatcher->bind_storage_image(3, &out_view);

            const tile_grid grid = make_tile_grid(
                width, height, make_max_tile_dim(device, 16, k_max_texture_dimension));
            for (int ty = 0; ty < grid.tiles_y; ++ty) {
                for (int tx = 0; tx < grid.tiles_x; ++tx) {
                    const int offset_x = tx * grid.tile_w;
                    const int offset_y = ty * grid.tile_h;
                    const int end_x = std::min(offset_x + grid.tile_w, width);
                    const int end_y = std::min(offset_y + grid.tile_h, height);
                    // 时刻与 record_blend_pass 的 ratio 语义一致（warp prev 帧
                    // 权重 1-ratio / warp curr 帧权重 ratio，着色器内自算）；
                    // R3：空洞填充 + 边缘感知软切换开关
                    blend_occlusion_dispatcher->set_push_constants(
                        make_blend_occlusion_push_constants(
                            width, height, ratio, offset_x, offset_y, end_x, end_y,
                            config.hole_filling, config.edge_aware_blend));
                    auto result = blend_occlusion_dispatcher->dispatch_global(
                        static_cast<uint32_t>(end_x - offset_x),
                        static_cast<uint32_t>(end_y - offset_y));
                    if (!result.success) {
                        print(MES::_err, "<CV_GPU> 合并插帧 FrameBlendOcclusion dispatch failed: " +
                              result.error_message);
                        return false;
                    }
                }
            }
            return true;
        };

        // ---- ① 外层命令缓冲：上传 + 输出纹理 UAV 过渡 → submit（同步 1） ----
        fw.cmd_buffer->begin();
        fw.record_upload(prev_staging);
        fw.record_upload(curr_staging);
        for (int l = 1; l < levels; ++l) {
            fw.record_upload(*prev_layer_staging[l]);
            fw.record_upload(*curr_layer_staging[l]);
        }
        for (int l = 0; l < levels; ++l) {
            fw.record_uav_transition(*flow_out_fwd[l]);
            fw.record_uav_transition(*flow_out_bwd[l]);
        }
        for (int l = 0; l + 1 < levels; ++l) {
            fw.record_uav_transition(*init_fwd[l]);
            fw.record_uav_transition(*init_bwd[l]);
        }
        // R8：median 输出纹理 UAV 过渡（第⑦批 median 批写、第⑧批 warp 批读）
        if (apply_median) {
            fw.record_uav_transition(*flow_median_fwd);
            fw.record_uav_transition(*flow_median_bwd);
        }
        // R10/R13：可见性图 UAV 过渡（第⑦½批一致性批写 visMap 原始、第⑦¾批
        // vis 中值批读写、第⑨批遮挡 blend 批读中值输出；occlusion_aware=false
        // 时不做，避免对空指针调用）
        if (occlusion_aware) {
            fw.record_uav_transition(*vis_map_staging);
            fw.record_uav_transition(*vis_median_staging);
        }
        // R1：低分辨率反向流 staging UAV 过渡（新增 upsample 批写 flow_bwd_full、
        // ⑦ median 批写 flow_bwd_median，下游一致性/warp 批读；low_res_bwd=false
        // 时不创建也不做，避免对空指针调用）
        if (low_res_bwd) {
            fw.record_uav_transition(*flow_bwd_full);
            if (apply_median) {
                fw.record_uav_transition(*flow_bwd_median);
            }
        }
        for (size_t i = 0; i < frame_count; ++i) {
            fw.record_uav_transition(*out1_staging[i]);
            fw.record_uav_transition(*out2_staging[i]);
            fw.record_uav_transition(*blend_out_staging[i]);
        }
        fw.cmd_buffer->end();
        if (!fw.submit_and_wait("合并插帧")) return {};

        // ---- ②~⑥ 各批（每批 end_batch_submit 全同步一次，批内无 image 依赖） ----
        // 各批 lambda 接收 run_batch 的 view 保活容器并透传给 pass 函数；
        // reserve = 该批 pass 数 × 每 pass 3~4 view（见 run_batch 注释）
        // 层 l 输入帧引用（L0 = 通用段缓存 staging，其余层 = 逐层段缓存 staging）
        auto prev_frame_at = [&](int l) -> rhi::directx12::dx12_texture_staging& {
            return (l == 0) ? prev_staging : *prev_layer_staging[static_cast<size_t>(l)];
        };
        auto curr_frame_at = [&](int l) -> rhi::directx12::dx12_texture_staging& {
            return (l == 0) ? curr_staging : *curr_layer_staging[static_cast<size_t>(l)];
        };
        if (multi_level) {
            // ② 正反 full-search（最粗层 top 尺寸；反向 = 交换 prev/curr 输入）
            if (!run_batch(flow_dispatcher, "full-search", 6,
                           [&](view_keepalive_list& views) -> bool {
                    return record_full_search_pass(
                               prev_frame_at(top), curr_frame_at(top),
                               *flow_out_fwd[top], level_w[top], level_h[top], views) &&
                           record_full_search_pass(
                               curr_frame_at(top), prev_frame_at(top),
                               *flow_out_bwd[top], level_w[top], level_h[top], views);
                })) return {};
            // ③~⑥ 逐层 upsample+refine（自粗至细：每层一个 upsample 批 + 一个
            // refine 批，层间不再回 CPU；levels==2 时循环仅跑 L1→L0 一轮，
            // 批序与纹理流转与 R5 完全一致）。
            // R1 low_res_bwd：反向流不做逐层细化，各批只录正向半批
            //（反向整图流在循环后由顶层流一次 upsample 得到）
            for (int l = top; l >= 1; --l) {
                // upsample 批：层 l 流 ×2 上采样为层 l-1 初值
                //（reserve：正向+反向 2 pass × 2 view = 4；low_res_bwd 仅正向 1 pass = 2）
                if (!run_batch(flow_upsample_dispatcher, "flow-upsample",
                               low_res_bwd ? 2 : 4,
                               [&](view_keepalive_list& views) -> bool {
                        bool ok = record_upsample_pass(
                                   flow_upsample_dispatcher,
                                   *flow_out_fwd[l], *init_fwd[l - 1],
                                   level_w[l], level_h[l], level_w[l - 1], level_h[l - 1],
                                   views);
                        if (!ok || low_res_bwd) return ok;
                        return record_upsample_pass(
                                   flow_upsample_dispatcher,
                                   *flow_out_bwd[l], *init_bwd[l - 1],
                                   level_w[l], level_h[l], level_w[l - 1], level_h[l - 1],
                                   views);
                    })) return {};
                // refine 批：层 l-1 帧 + 初值邻域 ±2 局部搜索精化层 l-1 流
                //（reserve：正向+反向 2 pass × 4 view = 8；low_res_bwd 仅正向 1 pass = 4）
                if (!run_batch(flow_refine_dispatcher, "flow-refine",
                               low_res_bwd ? 4 : 8,
                               [&](view_keepalive_list& views) -> bool {
                        bool ok = record_refine_pass(
                                   prev_frame_at(l - 1), curr_frame_at(l - 1),
                                   *init_fwd[l - 1], *flow_out_fwd[l - 1],
                                   level_w[l - 1], level_h[l - 1], views);
                        if (!ok || low_res_bwd) return ok;
                        return record_refine_pass(
                                   curr_frame_at(l - 1), prev_frame_at(l - 1),
                                   *init_bwd[l - 1], *flow_out_bwd[l - 1],
                                   level_w[l - 1], level_h[l - 1], views);
                    })) return {};
            }
            // R1 低分辨率反向流：反向顶层流一次 upsample 到整图（rg32f，
            // flow_out_bwd[top] → flow_bwd_full），替代反向逐层链——原 (levels-1)
            // 个反向 upsample 批 + (levels-1) 个反向 refine 批省为 1 个 upsample 批。
            // R1 修复：倍率 = 2^(levels-1)（levels==2 为 2×、3 为 4×、4 为 8×），
            // 改用倍率自适应算子（2× 算子写死 s=coord*0.5 / ×2，levels>=3 时
            // 采样坐标错倍且幅值仅 ×2 污染下游 median/一致性/warp 全链）
            // 批内依赖：读 ② full-search 输出（跨批已同步）；批间：⑦/⑦½/⑧ 读
            // 本批输出（end 同步保障）
            if (low_res_bwd &&
                !run_batch(flow_upsample_scale_dispatcher, "flow-upsample-bwd-full", 2,
                           [&](view_keepalive_list& views) -> bool {
                    // 单 pass × 每 pass 2 view = 2（reserve 容量核对一致）
                    return record_upsample_pass(
                               flow_upsample_scale_dispatcher,
                               *flow_out_bwd[top], *flow_bwd_full,
                               level_w[top], level_h[top], width, height, views);
                })) return {};
        } else {
            // levels==1：full-search 直接输出整图流（跳过 upsample/refine 批）
            if (!run_batch(flow_dispatcher, "full-search", 6,
                           [&](view_keepalive_list& views) -> bool {
                    return record_full_search_pass(prev_staging, curr_staging,
                                                   *flow_out_fwd[0], width, height, views) &&
                           record_full_search_pass(curr_staging, prev_staging,
                                                   *flow_out_bwd[0], width, height, views);
                })) return {};
        }
        // ⑦ median 批（R8）：L0 最终层正反流各一次 3×3 中值滤波（仅 L0 做一次，
        // 中间层不做省成本；levels==1/2/3 全部路径生效），正反 2 个 dispatch
        // 写各自输出纹理（无批内写读依赖）→ end（同步 7）
        // 批内依赖：读 ⑥流（跨批已同步）；批间：warp 读 ⑦输出（end 同步保障）
        // apply_median=false 时跳过（设备不支持 TypedUAVLoadAdditionalFormats，
        // median 读 rg32f load 未保证；warp 直读 refine/full-search 输出）
        if (apply_median &&
            !run_batch(flow_median_dispatcher, "flow-median", 4,
                       [&](view_keepalive_list& views) -> bool {
                // 正反 2 pass × 每 pass 2 view = 4（reserve 容量核对一致）
                // R1 low_res_bwd：反向分支改为对反向整图流 flow_bwd_full 跑中值，
                // 输出到新 flow_bwd_median（原 flow_median_bwd 此时不再写入）
                return record_median_pass(*flow_out_fwd[0], *flow_median_fwd, views) &&
                       record_median_pass(low_res_bwd ? *flow_bwd_full
                                                      : *flow_out_bwd[0],
                                          low_res_bwd ? *flow_bwd_median
                                                      : *flow_median_bwd,
                                          views);
            })) return {};
        // warp 流输入选择：apply_median 时为 median 输出（原 refine 输出退为
        // median 输入），否则直读 refine/full-search 输出（R7 行为）；
        // R1 low_res_bwd：反向分支改读低分辨率反向整图流（median 中值输出 /
        // 未开 median 时直读 flow_bwd_full）
        rhi::directx12::dx12_texture_staging& warp_flow_fwd =
            apply_median ? *flow_median_fwd : *flow_out_fwd[0];
        rhi::directx12::dx12_texture_staging& warp_flow_bwd =
            low_res_bwd ? (apply_median ? *flow_bwd_median : *flow_bwd_full)
                        : (apply_median ? *flow_median_bwd : *flow_out_bwd[0]);
        // ⑦½ 一致性批（R10，R13 输出合单张 rg32f）：单 dispatch 一次产出正反
        // 两通道可见性图 visMap（3 view：读正反流、写单张 visMap，x=vis_fwd/
        // y=vis_bwd，批内读写纹理互不相交无依赖）→ end（同步 +1）
        // 批内依赖：读 ⑦/⑥流（跨批已同步）；批间：⑦¾ 读 ⑦½输出（end 同步
        // 保障）。输入流与 warp 相同（apply_median ? median 输出 : refine/
        // full-search 输出）；occlusion_aware=false 时跳过（零新增开销）
        if (occlusion_aware &&
            !run_batch(flow_consistency_dispatcher, "flow-consistency", 3,
                       [&](view_keepalive_list& views) -> bool {
                // 单 pass × 每 pass 3 view = 3（reserve 容量核对一致）
                return record_flow_consistency_pass(warp_flow_fwd, warp_flow_bwd,
                                                    *vis_map_staging, views);
            })) return {};
        // ⑦¾ vis 中值批（R13，仅 occlusion_aware=true）：复用 flow_median
        // rg32f 算子对 visMap 跑一次 3×3 中值滤波（单 pass 2 view：读 visMap
        // 原始、写 visMap 中值）→ end（同步 +1）。动机：遮挡边界 vis 逐像素
        // 跳变导致 blend 权重碎片切换，中值消除孤立翻转、平滑过渡
        // 批内依赖：读 ⑦½输出（跨批已同步）；批间：blend 读 ⑦¾输出✓
        if (occlusion_aware &&
            !run_batch(flow_median_dispatcher, "vis-median", 2,
                       [&](view_keepalive_list& views) -> bool {
                // 单 pass × 每 pass 2 view = 2（reserve 容量核对一致）
                return record_median_pass(*vis_map_staging, *vis_median_staging, views);
            })) return {};
        // ⑧ warp 批：每中间帧 2 个 dispatch——正向补偿 prev → out1_i，
        // 反向补偿 curr → out2_i（共 2N 个，批内写不同输出纹理无依赖；
        // 光流与 time_ratio 无关，R7 起全链路只算一次、按时刻批内展开）
        // 【R12 符号修复】gather 反向重构语义：I_t(x) = prev(s)，s + t·F_fwd(s) = x
        // → 采样点 s ≈ x − t·F_fwd(x)，为减号；warp 原语（motion_compensate
        // 着色器）为加号（target = coord + flow·ratio），故前向流须传负 ratio
        //（-t / -(1-t)），否则内容沿运动反向偏移 2t·d，t=0.5 时两副本相距
        // 2d 且随 t 发散 → 鬼影/面条/碎片化
        if (!run_batch(warp_dispatcher, "warp", 6 * frame_count,
                       [&](view_keepalive_list& views) -> bool {
                for (size_t i = 0; i < frame_count; ++i) {
                    const float t = time_ratios[i];
                    if (!record_warp_pass(prev_staging, warp_flow_fwd,
                                          *out1_staging[i], -t, views) ||
                        !record_warp_pass(curr_staging, warp_flow_bwd,
                                          *out2_staging[i], -(1.0f - t), views)) {
                        return false;
                    }
                }
                return true;
            })) return {};
        // ⑨ blend 批（R10 分支化）：每中间帧 1 个 dispatch——
        // occlusion_aware=true 时走 blend_occlusion_dispatcher：权重按可见性图
        // 自适应（每 pass 4 view，reserve = 4×帧数，vis 输入为 ⑦¾ 中值输出），
        // false 时保持 R9 原样
        // blend(out1_i, out2_i → blend_i)，权重 1-t_i（warp prev 帧）/ t_i
        //（warp curr 帧），共 N 个（独立成批原因见函数头依赖表）
        if (occlusion_aware) {
            if (!run_batch(blend_occlusion_dispatcher, "blend-occlusion", 4 * frame_count,
                           [&](view_keepalive_list& views) -> bool {
                    for (size_t i = 0; i < frame_count; ++i) {
                        const float t = time_ratios[i];
                        if (!record_blend_occlusion_pass(
                                *out1_staging[i], *out2_staging[i],
                                *vis_median_staging,
                                *blend_out_staging[i], t, views)) {
                            return false;
                        }
                    }
                    return true;
                })) return {};
        } else if (!run_batch(blend_dispatcher, "blend", 3 * frame_count,
                       [&](view_keepalive_list& views) -> bool {
                for (size_t i = 0; i < frame_count; ++i) {
                    const float t = time_ratios[i];
                    if (!record_blend_pass(*out1_staging[i], *out2_staging[i],
                                           *blend_out_staging[i], 1.0f - t, t, views)) {
                        return false;
                    }
                }
                return true;
            })) return {};

        // ---- ⑩ 外层命令缓冲：缓存 staging 归位 + 输出拷回 → submit（同步 10） ----
        // R9 状态闭环（全部缓存纹理每帧归位 COMMON，下帧 ① 段 COMMON→X 的
        // StateBefore 假设成立）：
        //   - prev/curr、层帧、层流、初值、median、out1/out2：末次使用后停留
        //     UAV（① 段过渡进 UAV，此后批只读写不归位），统一 record_retire_upload
        //     （UAV→COMMON）；局部兜底项（N>4 的 out1/out2）一并归位——析构于
        //     COMMON 同样合法，状态不变式统一
        //   - blend_i（readback 型）：record_download（UAV→COMMON→COPY_SOURCE
        //     拷回→COMMON），归位与拷回一次完成
        // 批失败早退路径不执行本段（R5 既有取舍，见函数头生命周期注释）
        fw.cmd_buffer->begin();
        fw.record_retire_upload(prev_staging);
        fw.record_retire_upload(curr_staging);
        for (int l = 1; l < levels; ++l) {
            fw.record_retire_upload(*prev_layer_staging[l]);
            fw.record_retire_upload(*curr_layer_staging[l]);
        }
        for (int l = 0; l < levels; ++l) {
            fw.record_retire_upload(*flow_out_fwd[l]);
            fw.record_retire_upload(*flow_out_bwd[l]);
        }
        for (int l = 0; l + 1 < levels; ++l) {
            fw.record_retire_upload(*init_fwd[l]);
            fw.record_retire_upload(*init_bwd[l]);
        }
        if (apply_median) {
            fw.record_retire_upload(*flow_median_fwd);
            fw.record_retire_upload(*flow_median_bwd);
        }
        if (occlusion_aware) {
            fw.record_retire_upload(*vis_map_staging);
            fw.record_retire_upload(*vis_median_staging);
        }
        // R1：低分辨率反向流 staging 归位（与 ① 段过渡配对，下帧 COMMON 假设成立；
        // low_res_bwd=false 时不创建不做）
        if (low_res_bwd) {
            fw.record_retire_upload(*flow_bwd_full);
            if (apply_median) {
                fw.record_retire_upload(*flow_bwd_median);
            }
        }
        for (size_t i = 0; i < frame_count; ++i) {
            fw.record_retire_upload(*out1_staging[i]);
            fw.record_retire_upload(*out2_staging[i]);
            fw.record_download(*blend_out_staging[i]);
        }
        fw.cmd_buffer->end();
        if (!fw.submit_and_wait("合并插帧")) return {};

        // CPU 逐帧读回 → 转回原通道
        std::vector<cv::Mat> outputs;
        outputs.reserve(frame_count);
        for (size_t i = 0; i < frame_count; ++i) {
            cv::Mat output(height, width, CV_8UC4);
            if (!fw.readback_staging(*blend_out_staging[i], output.data,
                                     static_cast<size_t>(width) * 4, "合并插帧")) {
                return {};
            }
            outputs.push_back(convert_back_from_rgba(output, original_channels));
        }
        return outputs;
    }
    catch (const std::exception& e) {
        print(MES::_err, "<CV_GPU> DX12 合并插帧异常: " + std::string(e.what()));
        return {};
    }
    catch (...) {
        print(MES::_err, "<CV_GPU> DX12 合并插帧发生未知异常");
        return {};
    }
}

// 单中间帧包装（R5/R6 原入口语义保持）：单时刻转发多帧 impl（N=1），dispatch
// 结构与同步次数不变；R10 occlusion_aware 透传；R1 倍率自适应 upsample 透传
cv::Mat generate_interpolated_frame_dx12_impl(
    rhi::device* device,
    rhi::compute_shader_dispatcher* flow_dispatcher,
    rhi::compute_shader_dispatcher* flow_upsample_dispatcher,
    rhi::compute_shader_dispatcher* flow_upsample_scale_dispatcher,
    rhi::compute_shader_dispatcher* flow_refine_dispatcher,
    rhi::compute_shader_dispatcher* flow_median_dispatcher,
    rhi::compute_shader_dispatcher* flow_consistency_dispatcher,
    rhi::compute_shader_dispatcher* warp_dispatcher,
    rhi::compute_shader_dispatcher* blend_dispatcher,
    rhi::compute_shader_dispatcher* blend_occlusion_dispatcher,
    rhi::command_pool* cmd_pool, gpu_texture_cache& cache,
    const cv::Mat& prev, const cv::Mat& curr,
    float time_ratio, const CV::interpolation::config& config,
    bool apply_median, bool occlusion_aware) {
    std::vector<cv::Mat> outputs = generate_interpolated_frames_dx12_impl(
        device, flow_dispatcher, flow_upsample_dispatcher,
        flow_upsample_scale_dispatcher, flow_refine_dispatcher,
        flow_median_dispatcher, flow_consistency_dispatcher, warp_dispatcher,
        blend_dispatcher, blend_occlusion_dispatcher, cmd_pool, cache,
        prev, curr, std::vector<float>{time_ratio}, config, apply_median,
        occlusion_aware);
    return outputs.empty() ? cv::Mat() : std::move(outputs[0]);
}

#endif // _WIN32

} // anonymous namespace

// ==================== GpuBackend 实现 ====================

GpuBackend::~GpuBackend() {
    shutdown();
}

// 头文件中 gpu_texture_cache 为不完整类型，访问器定义放实现单元
gpu_texture_cache& GpuBackend::tex_cache() {
    return *m_tex_cache;
}

bool GpuBackend::initialize(gpu_backend_type preferred) {
    if (m_initialized) {
        print(MES::_war, "<CV_GPU> GPU后端已初始化");
        return true;
    }

    // RHI 后端需显式注册：静态库链接时静态自动注册实例可能被链接器裁剪，
    // 未注册则 select_backend 查询 is_backend_registered 全部失败 → 静默无后端。
    // force_register_all 幂等（register_backend 忽略重复注册），重复调用安全；
    // 放在本统一入口，调用方（demo/上层模块）无需感知 RHI 注册细节
    int registered = rhi::force_register_all();
    print(MES::_log, "<CV_GPU> RHI后端注册完成: " + std::to_string(registered) + " 个");

    m_backend_type = select_backend(preferred);
    if (m_backend_type == gpu_backend_type::none) {
        print(MES::_err, "<CV_GPU> 没有可用的GPU后端");
        return false;
    }

    m_context = create_context(m_backend_type);
    if (!m_context) {
        print(MES::_err, "<CV_GPU> 创建上下文失败");
        return false;
    }

    if (!m_context->initialize()) {
        print(MES::_err, "<CV_GPU> 上下文初始化失败");
        return false;
    }

    m_device = m_context->get_device();
    if (!m_device) {
        print(MES::_err, "<CV_GPU> 创建设备失败");
        return false;
    }

    // R3/T2：纹理/staging 缓存（R9 起容量 64，单线程使用不加热不加锁）
    m_tex_cache = std::make_unique<gpu_texture_cache>();

#ifdef _WIN32
    // R3/T2：DX12 命令池复用（分配器在命令缓冲析构时归还池，池须比 buffer 活得久）；
    // GL 无此需求（命令提交为即时模式）
    if (m_backend_type == gpu_backend_type::directx12) {
        m_dx12_cmd_pool = m_device->create_command_pool();
        if (!m_dx12_cmd_pool) {
            print(MES::_err, "<CV_GPU> 创建DX12命令池失败");
            return false;
        }
    }

    // R4：refine 层以 RWTexture2D<float2> 读 initial_flow（R32G32_FLOAT 的 UAV
    // load）。D3D12 保证的 Typed UAV load 集合仅含 R32_* 单通道格式，RG32_FLOAT
    // load 依赖可选特性 TypedUAVLoadAdditionalFormats——不支持的设备上 load
    // 静默返回 0，refine 退化为 (0,0)±2 盲搜且无任何报错。此处初始化时检测
    // 一次并缓存，compute_optical_flow 据此决定是否允许多层金字塔路径
    if (m_backend_type == gpu_backend_type::directx12) {
        m_dx12_uav_load_additional_formats = false;
        auto* dx12_dev = dynamic_cast<rhi::directx12::dx12_device*>(m_device.get());
        ID3D12Device* d3d12_dev = dx12_dev ? dx12_dev->get_d3d12_device() : nullptr;
        D3D12_FEATURE_DATA_D3D12_OPTIONS options{};
        if (d3d12_dev &&
            SUCCEEDED(d3d12_dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS,
                                                     &options, sizeof(options))) &&
            options.TypedUAVLoadAdditionalFormats) {
            m_dx12_uav_load_additional_formats = true;
        } else {
            print(MES::_war, "<CV_GPU> DX12 设备不支持 TypedUAVLoadAdditionalFormats，"
                  "光流金字塔细化层不可用（R32G32_FLOAT UAV load 未保证），"
                  "光流计算将回退单层 full-search 路径");
        }
    }
#endif

    if (!create_pipelines()) {
        print(MES::_err, "<CV_GPU> 创建管线失败");
        return false;
    }

    update_device_info();
    m_initialized = true;

    // 设置全局活跃设备（供其他组件如字体、纹理等使用）
    rhi::set_active_device(m_device.get());

    print(MES::_inf, "<CV_GPU> GPU后端初始化成功: " + backend_type_to_string(m_backend_type));
    return true;
}

void GpuBackend::shutdown() {
    if (!m_initialized) return;

    m_lanczos_dispatcher.reset();
    m_cas_dispatcher.reset();
    m_flow_dispatcher.reset();
    m_flow_refine_dispatcher.reset();
    m_flow_upsample_dispatcher.reset();
    m_flow_upsample_scale_dispatcher.reset();
    m_flow_median_dispatcher.reset();
    m_flow_consistency_dispatcher.reset();
    m_warp_dispatcher.reset();
    m_blend_dispatcher.reset();
    m_blend_occlusion_dispatcher.reset();
    // R3/T2：缓存与命令池在 device 释放前清空（其资源句柄依赖 device）
    if (m_tex_cache) {
        m_tex_cache->clear();
    }
#ifdef _WIN32
    m_dx12_cmd_pool.reset();
#endif
    m_device.reset();
    m_context.reset();
    m_initialized = false;

    print(MES::_inf, "<CV_GPU> GPU后端已关闭");
}

cv::Mat GpuBackend::upscale(const cv::Mat& input, int dst_width, int dst_height,
                              const CV::scaling::config& config) {
    if (!m_initialized || input.empty()) return cv::Mat();

    if (m_backend_type == gpu_backend_type::opengl) {
        return upscale_opengl_impl(m_device.get(), m_lanczos_dispatcher.get(), tex_cache(),
                                   input, dst_width, dst_height, config);
    }
#ifdef _WIN32
    else if (m_backend_type == gpu_backend_type::directx12) {
        return upscale_dx12_impl(m_device.get(), m_lanczos_dispatcher.get(),
                                 m_dx12_cmd_pool.get(), tex_cache(),
                                 input, dst_width, dst_height, config);
    }
#endif

    return cv::Mat();
}

cv::Mat GpuBackend::compute_optical_flow(const cv::Mat& prev, const cv::Mat& curr,
                                           const CV::interpolation::config& config) {
    if (!m_initialized || prev.empty() || curr.empty()) return cv::Mat();

    if (m_backend_type == gpu_backend_type::opengl) {
        return compute_optical_flow_opengl_impl(m_device.get(), m_flow_dispatcher.get(),
                                                m_flow_refine_dispatcher.get(),
                                                tex_cache(), prev, curr, config);
    }
#ifdef _WIN32
    else if (m_backend_type == gpu_backend_type::directx12) {
        CV::interpolation::config effective = config;
        // R4：TypedUAVLoadAdditionalFormats 不支持（initialize 检测并缓存）时，
        // refine 层对 initial_flow 的 R32G32_FLOAT UAV load 会静默返回 0——
        // refine 退化为 (0,0)±2 盲搜且无报错——强制单层退回 full-search 路径
        //（levels==1 时金字塔 impl 不存在 refine 层，与 R1~R3 行为一致）
        if (!m_dx12_uav_load_additional_formats) {
            effective.pyramid_levels = 1;
        }
        return compute_optical_flow_dx12_impl(m_device.get(), m_flow_dispatcher.get(),
                                              m_flow_upsample_dispatcher.get(),
                                              m_flow_refine_dispatcher.get(),
                                              m_dx12_cmd_pool.get(), tex_cache(),
                                              prev, curr, effective);
    }
#endif

    return cv::Mat();
}

cv::Mat GpuBackend::motion_compensate(const cv::Mat& frame, const cv::Mat& flow,
                                        float time_ratio) {
    if (!m_initialized || frame.empty() || flow.empty()) return cv::Mat();

    if (m_backend_type == gpu_backend_type::opengl) {
        return motion_compensate_opengl_impl(m_device.get(), m_warp_dispatcher.get(),
                                             tex_cache(), frame, flow, time_ratio);
    }
#ifdef _WIN32
    else if (m_backend_type == gpu_backend_type::directx12) {
        return motion_compensate_dx12_impl(m_device.get(), m_warp_dispatcher.get(),
                                           m_dx12_cmd_pool.get(), tex_cache(),
                                           frame, flow, time_ratio);
    }
#endif

    return cv::Mat();
}

cv::Mat GpuBackend::blend_frames(const cv::Mat& frame1, const cv::Mat& frame2,
                                   float time_ratio) {
    if (!m_initialized || frame1.empty() || frame2.empty()) return cv::Mat();

    if (m_backend_type == gpu_backend_type::opengl) {
        return blend_frames_opengl_impl(m_device.get(), m_blend_dispatcher.get(),
                                        tex_cache(), frame1, frame2, time_ratio);
    }
#ifdef _WIN32
    else if (m_backend_type == gpu_backend_type::directx12) {
        return blend_frames_dx12_impl(m_device.get(), m_blend_dispatcher.get(),
                                      m_dx12_cmd_pool.get(), tex_cache(),
                                      frame1, frame2, time_ratio);
    }
#endif

    return cv::Mat();
}

cv::Mat GpuBackend::generate_interpolated_frame(const cv::Mat& prev, const cv::Mat& curr,
                                                  float time_ratio,
                                                  const CV::interpolation::config& config) {
    if (!m_initialized) return cv::Mat();

    // R3/T3：GL 走批处理路径（median1+median2、warp1+warp2 各自录入批次批尾
    // 一次同步，R8 起批同步 1→2）；DX12 R5/R6 走合并提交路径（levels≤4 主路径
    //（R13 泛化），levels==4 十二段/levels==3 十段/levels==2 八段/levels==1
    // 六段同步，R8 起 +1 段 median 批）；R10 occlusion_aware 在 GL 路径被忽略
    //（可见性图/遮挡 blend 仅 DX12 合并插帧路径实现，GL 维持固定权重混合）
    if (m_backend_type == gpu_backend_type::opengl) {
        return generate_interpolated_frame_opengl_impl(
            m_device.get(), m_flow_dispatcher.get(), m_flow_refine_dispatcher.get(),
            m_flow_median_dispatcher.get(),
            m_warp_dispatcher.get(),
            m_blend_dispatcher.get(), tex_cache(), prev, curr, time_ratio, config);
    }

#ifdef _WIN32
    if (m_backend_type == gpu_backend_type::directx12) {
        if (prev.empty() || curr.empty() || prev.size() != curr.size()) {
            return cv::Mat();
        }
        CV::interpolation::config effective = config;
        // R4：TypedUAVLoadAdditionalFormats 不支持（initialize 检测并缓存）时，
        // refine 层对 initial_flow 的 R32G32_FLOAT UAV load 会静默返回 0——
        // 强制单层退回 full-search 路径（合并 impl 的 upsample/refine 批
        // 同样依赖该特性读 rg32f，levels==1 时天然不涉及；R8 的 median 批读
        // rg32f 亦依赖该特性，经 apply_median 门控，不支持时跳过）
        if (!m_dx12_uav_load_additional_formats) {
            effective.pyramid_levels = 1;
        }
        // R10：遮挡感知门控（与 apply_median 同处）——一致性批/遮挡 blend 读
        // rg32f 流依赖同一特性，不支持或配置关闭时回退固定权重混合
        const bool occlusion = effective.occlusion_aware && m_dx12_uav_load_additional_formats;
        const int levels = make_pyramid_levels(effective.pyramid_levels, prev.cols, prev.rows);
        if (levels <= 4) {
            // R5/R6：DX12 合并提交路径（正反光流 + 层间上采样 + 补偿 + 混合全部
            // GPU 内流转，fence 同步 levels==4 十二次 / levels==3 十次 /
            // levels==2 八次 / levels==1 六次，R8 起 +1 次 median 批，R10
            // occlusion 再 +2 次 ⑦½一致性批 + ⑦¾ vis 中值批，R13 泛化
            // levels==4——单帧 impl 转发合并 impl，行为与多帧路径一致）。
            // 失败返回空 Mat（上层回退 CPU），不再回退 GPU 逐级路径——合并 impl
            // 失败时缓存 staging 可能停留在 UAV 状态未归位，逐级路径会复用同
            // key staging 触发 COMMON 假设不成立
            // apply_median：median 读 rg32f 依赖 TypedUAVLoadAdditionalFormats
            //（与 upsample/refine 同一约束；不支持时 warp 直读未滤波流）
            // occlusion：语义见上
            return generate_interpolated_frame_dx12_impl(
                m_device.get(), m_flow_dispatcher.get(),
                m_flow_upsample_dispatcher.get(),
                m_flow_upsample_scale_dispatcher.get(), m_flow_refine_dispatcher.get(),
                m_flow_median_dispatcher.get(), m_flow_consistency_dispatcher.get(),
                m_warp_dispatcher.get(), m_blend_dispatcher.get(),
                m_blend_occlusion_dispatcher.get(),
                m_dx12_cmd_pool.get(), tex_cache(), prev, curr, time_ratio, effective,
                m_dx12_uav_load_additional_formats, occlusion);
        }
        // levels>4 不可达（make_pyramid_levels clamp 到 [1,4]），防御性回退：
        // 保持逐级同步组合路径（单算子 impl 行为不变，正确性优先）
        // 【R12 符号修复】插帧式反向重构（前向流 + 公共加号原语）ratio 取负，
        // 语义同合并 impl 的 ⑧ 批注释；GpuBackend::motion_compensate 公共
        // API 本身语义不变
        cv::Mat flow = compute_optical_flow(prev, curr, effective);
        if (flow.empty()) return cv::Mat();

        cv::Mat warped_prev = motion_compensate(prev, flow, -time_ratio);

        cv::Mat flow_back = compute_optical_flow(curr, prev, effective);
        cv::Mat warped_curr = motion_compensate(curr, flow_back, -(1.0f - time_ratio));

        return blend_frames(warped_prev, warped_curr, time_ratio);
    }
#endif

    // 其他后端（非 GL/DX12 主路径）：逐算子组合
    // 【R12 符号修复】同上，ratio 取负
    cv::Mat flow = compute_optical_flow(prev, curr, config);
    if (flow.empty()) return cv::Mat();

    cv::Mat warped_prev = motion_compensate(prev, flow, -time_ratio);

    cv::Mat flow_back = compute_optical_flow(curr, prev, config);
    cv::Mat warped_curr = motion_compensate(curr, flow_back, -(1.0f - time_ratio));

    return blend_frames(warped_prev, warped_curr, time_ratio);
}

std::vector<cv::Mat> GpuBackend::generate_interpolated_frames(const cv::Mat& prev,
                                                              const cv::Mat& curr,
                                                              int factor,
                                                              const CV::interpolation::config& config) {
    if (!m_initialized) return {};
    // factor 语义与 CV::interpolation::interpolate 一致：相邻两帧之间插入
    // factor-1 张中间帧，time_ratio = i/factor（i = 1..factor-1）
    if (factor < 2 || prev.empty() || curr.empty() || prev.size() != curr.size()) {
        return {};
    }
    std::vector<float> time_ratios;
    time_ratios.reserve(static_cast<size_t>(factor - 1));
    for (int i = 1; i <= factor - 1; ++i) {
        time_ratios.push_back(static_cast<float>(i) / static_cast<float>(factor));
    }

    // GL：暂不做多帧合并（光流链与单帧路径共用 impl），逐比率循环单帧插值，
    // 每帧各自完整重算光流（后续轮次可复用 R7 批结构 GPU 化）；
    // R10 occlusion_aware 在 GL 路径被忽略（可见性图/遮挡 blend 仅 DX12 合并
    // 插帧路径实现，GL 维持固定权重混合）
    if (m_backend_type == gpu_backend_type::opengl) {
        std::vector<cv::Mat> outputs;
        outputs.reserve(time_ratios.size());
        for (float t : time_ratios) {
            cv::Mat frame = generate_interpolated_frame(prev, curr, t, config);
            if (frame.empty()) return {};
            outputs.push_back(std::move(frame));
        }
        return outputs;
    }

#ifdef _WIN32
    if (m_backend_type == gpu_backend_type::directx12) {
        CV::interpolation::config effective = config;
        // R4：TypedUAVLoadAdditionalFormats 不支持（initialize 检测并缓存）时
        // 强制单层，与单帧路径同一约束（合并 impl 的 upsample/refine 批依赖
        // 该特性读 rg32f；R8 的 median 批亦然，经 apply_median 门控）
        if (!m_dx12_uav_load_additional_formats) {
            effective.pyramid_levels = 1;
        }
        // R10：遮挡感知门控（与 apply_median 同处，语义见单帧路径）
        const bool occlusion = effective.occlusion_aware && m_dx12_uav_load_additional_formats;
        const int levels = make_pyramid_levels(effective.pyramid_levels, prev.cols, prev.rows);
        if (levels <= 4) {
            // R7：DX12 合并提交路径多帧扩展——光流链只算一次，warp/blend 按
            // time_ratio 批内展开，同步次数与单帧相同（levels==4 十二次 /
            // levels==3 十次，R8 起 +1 次 median 批，R10 occlusion 再 +2 次
            // ⑦½一致性 + ⑦¾ vis 中值批），一次产出 factor-1 帧。失败返回空
            // 向量（上层回退 CPU），不回退 GPU 逐级路径（缓存 staging 可能停留
            // UAV 状态未归位，同单帧路径取舍）；apply_median / occlusion 语义
            // 同单帧路径（见上）；R13 泛化 levels==4（顶层 1/8 分辨率搜索
            // ±16 → 全分辨率 ±128px 覆盖快速位移）
            return generate_interpolated_frames_dx12_impl(
                m_device.get(), m_flow_dispatcher.get(),
                m_flow_upsample_dispatcher.get(),
                m_flow_upsample_scale_dispatcher.get(), m_flow_refine_dispatcher.get(),
                m_flow_median_dispatcher.get(), m_flow_consistency_dispatcher.get(),
                m_warp_dispatcher.get(), m_blend_dispatcher.get(),
                m_blend_occlusion_dispatcher.get(),
                m_dx12_cmd_pool.get(), tex_cache(), prev, curr, time_ratios, effective,
                m_dx12_uav_load_additional_formats, occlusion);
        }
        // levels>4 不可达（make_pyramid_levels clamp 到 [1,4]），防御性回退：
        // 光流各算一次 + 逐比率单算子组合（正确性优先）
        cv::Mat flow_fwd = compute_optical_flow(prev, curr, effective);
        if (flow_fwd.empty()) return {};
        cv::Mat flow_back = compute_optical_flow(curr, prev, effective);
        if (flow_back.empty()) return {};

        std::vector<cv::Mat> outputs;
        outputs.reserve(time_ratios.size());
        // 【R12 符号修复】插帧式反向重构 ratio 取负（语义同合并 impl ⑧ 批注释）
        for (float t : time_ratios) {
            cv::Mat warped_prev = motion_compensate(prev, flow_fwd, -t);
            cv::Mat warped_curr = motion_compensate(curr, flow_back, -(1.0f - t));
            cv::Mat frame = blend_frames(warped_prev, warped_curr, t);
            if (frame.empty()) return {};
            outputs.push_back(std::move(frame));
        }
        return outputs;
    }
#endif

    // 其他后端：光流各算一次 + 逐比率单算子组合（与单帧路径同一语义）
    // 【R12 符号修复】同上，ratio 取负
    cv::Mat flow_fwd = compute_optical_flow(prev, curr, config);
    if (flow_fwd.empty()) return {};
    cv::Mat flow_back = compute_optical_flow(curr, prev, config);
    if (flow_back.empty()) return {};

    std::vector<cv::Mat> outputs;
    outputs.reserve(time_ratios.size());
    for (float t : time_ratios) {
        cv::Mat warped_prev = motion_compensate(prev, flow_fwd, -t);
        cv::Mat warped_curr = motion_compensate(curr, flow_back, -(1.0f - t));
        cv::Mat frame = blend_frames(warped_prev, warped_curr, t);
        if (frame.empty()) return {};
        outputs.push_back(std::move(frame));
    }
    return outputs;
}

cv::Mat GpuBackend::cas_sharpen(const cv::Mat& input, const CV::scaling::config& config) {
    if (!m_initialized || input.empty()) return cv::Mat();

    if (m_backend_type == gpu_backend_type::opengl) {
        return cas_sharpen_opengl_impl(m_device.get(), m_cas_dispatcher.get(),
                                       tex_cache(), input, config);
    }
#ifdef _WIN32
    else if (m_backend_type == gpu_backend_type::directx12) {
        return cas_sharpen_dx12_impl(m_device.get(), m_cas_dispatcher.get(),
                                     m_dx12_cmd_pool.get(), tex_cache(), input, config);
    }
#endif

    return cv::Mat();
}

std::string GpuBackend::get_backend_summary() const {
    if (!m_initialized) {
        return "GPU后端未初始化";
    }

    std::string summary = "GPU后端信息:\n";
    summary += "  后端类型: " + backend_type_to_string(m_backend_type) + "\n";
    summary += "  设备名称: " + m_device_info.device_name + "\n";
    summary += "  最大工作组: " + std::to_string(m_device_info.max_work_group_size) + "\n";

    return summary;
}

bool GpuBackend::create_pipelines() {
    m_lanczos_dispatcher = std::make_unique<rhi::compute_shader_dispatcher>();
    if (!m_lanczos_dispatcher->initialize(m_device)) return false;

    rhi::compute_shader_config lanczos_config;
    lanczos_config.shader_source = shaders::get_lanczos_shader(m_backend_type);
    lanczos_config.local_size_x = 16;
    lanczos_config.local_size_y = 16;
    lanczos_config.name = "lanczos_upscale";
    if (!m_lanczos_dispatcher->set_shader(lanczos_config)) return false;

    m_cas_dispatcher = std::make_unique<rhi::compute_shader_dispatcher>();
    if (!m_cas_dispatcher->initialize(m_device)) return false;

    rhi::compute_shader_config cas_config;
    cas_config.shader_source = shaders::get_cas_shader(m_backend_type);
    cas_config.local_size_x = 16;
    cas_config.local_size_y = 16;
    cas_config.name = "cas_sharpen";
    if (!m_cas_dispatcher->set_shader(cas_config)) return false;

    m_flow_dispatcher = std::make_unique<rhi::compute_shader_dispatcher>();
    if (!m_flow_dispatcher->initialize(m_device)) return false;

    rhi::compute_shader_config flow_config;
    flow_config.shader_source = shaders::get_optical_flow_shader(m_backend_type);
    flow_config.local_size_x = 8;
    flow_config.local_size_y = 8;
    flow_config.name = "optical_flow";
    if (!m_flow_dispatcher->set_shader(flow_config)) return false;

    // 光流金字塔细化管线（R4）：local_size 与 full-search 一致 8×8
    m_flow_refine_dispatcher = std::make_unique<rhi::compute_shader_dispatcher>();
    if (!m_flow_refine_dispatcher->initialize(m_device)) return false;

    rhi::compute_shader_config flow_refine_config;
    flow_refine_config.shader_source = shaders::get_optical_flow_refine_shader(m_backend_type);
    flow_refine_config.local_size_x = 8;
    flow_refine_config.local_size_y = 8;
    flow_refine_config.name = "optical_flow_refine";
    if (!m_flow_refine_dispatcher->set_shader(flow_refine_config)) return false;

    // 光流初值上采样管线（R5）：local_size 与光流一致 8×8，
    // 供 DX12 合并插帧路径层间 GPU 化使用
    m_flow_upsample_dispatcher = std::make_unique<rhi::compute_shader_dispatcher>();
    if (!m_flow_upsample_dispatcher->initialize(m_device)) return false;

    rhi::compute_shader_config flow_upsample_config;
    flow_upsample_config.shader_source = shaders::get_flow_upsample_shader(m_backend_type);
    flow_upsample_config.local_size_x = 8;
    flow_upsample_config.local_size_y = 8;
    flow_upsample_config.name = "flow_upsample";
    if (!m_flow_upsample_dispatcher->set_shader(flow_upsample_config)) return false;

    // 光流初值上采样·倍率自适应管线（R1）：local_size 与 2× 算子一致 8×8，
    // 供 DX12 合并插帧 low_res_backward 反向整图 upsample 批使用
    //（levels>=3 时 src/dst 为 1/4、1/8，2× 算子坐标/幅值倍率错误）
    m_flow_upsample_scale_dispatcher = std::make_unique<rhi::compute_shader_dispatcher>();
    if (!m_flow_upsample_scale_dispatcher->initialize(m_device)) return false;

    rhi::compute_shader_config flow_upsample_scale_config;
    flow_upsample_scale_config.shader_source =
        shaders::get_flow_upsample_scale_shader(m_backend_type);
    flow_upsample_scale_config.local_size_x = 8;
    flow_upsample_scale_config.local_size_y = 8;
    flow_upsample_scale_config.name = "flow_upsample_scale";
    if (!m_flow_upsample_scale_dispatcher->set_shader(flow_upsample_scale_config)) return false;

    // 光流场中值滤波管线（R8）：local_size 与 warp/blend 一致 16×16，
    // L0 最终层流 3×3 中值滤波后供 warp 使用
    m_flow_median_dispatcher = std::make_unique<rhi::compute_shader_dispatcher>();
    if (!m_flow_median_dispatcher->initialize(m_device)) return false;

    rhi::compute_shader_config flow_median_config;
    flow_median_config.shader_source = shaders::get_flow_median_shader(m_backend_type);
    flow_median_config.local_size_x = 16;
    flow_median_config.local_size_y = 16;
    flow_median_config.name = "flow_median";
    if (!m_flow_median_dispatcher->set_shader(flow_median_config)) return false;

    // 光流前后向一致性管线（R10）：local_size 与 median/warp/blend 一致 16×16，
    // 单 pass 一次产出正反两张可见性图供遮挡感知混合使用（DX12 合并插帧路径）
    m_flow_consistency_dispatcher = std::make_unique<rhi::compute_shader_dispatcher>();
    if (!m_flow_consistency_dispatcher->initialize(m_device)) return false;

    rhi::compute_shader_config flow_consistency_config;
    flow_consistency_config.shader_source = shaders::get_flow_consistency_shader(m_backend_type);
    flow_consistency_config.local_size_x = 16;
    flow_consistency_config.local_size_y = 16;
    flow_consistency_config.name = "flow_consistency";
    if (!m_flow_consistency_dispatcher->set_shader(flow_consistency_config)) return false;

    m_warp_dispatcher = std::make_unique<rhi::compute_shader_dispatcher>();
    if (!m_warp_dispatcher->initialize(m_device)) return false;

    rhi::compute_shader_config warp_config;
    warp_config.shader_source = shaders::get_motion_compensate_shader(m_backend_type);
    warp_config.local_size_x = 16;
    warp_config.local_size_y = 16;
    warp_config.name = "motion_compensate";
    if (!m_warp_dispatcher->set_shader(warp_config)) return false;

    m_blend_dispatcher = std::make_unique<rhi::compute_shader_dispatcher>();
    if (!m_blend_dispatcher->initialize(m_device)) return false;

    rhi::compute_shader_config blend_config;
    blend_config.shader_source = shaders::get_frame_blend_shader(m_backend_type);
    blend_config.local_size_x = 16;
    blend_config.local_size_y = 16;
    blend_config.name = "frame_blend";
    if (!m_blend_dispatcher->set_shader(blend_config)) return false;

    // 遮挡感知混合管线（R10）：local_size 与固定权重 blend 一致 16×16，
    // blend 权重按可见性图自适应（DX12 合并插帧路径 occlusion_aware 时使用）
    m_blend_occlusion_dispatcher = std::make_unique<rhi::compute_shader_dispatcher>();
    if (!m_blend_occlusion_dispatcher->initialize(m_device)) return false;

    rhi::compute_shader_config blend_occlusion_config;
    blend_occlusion_config.shader_source = shaders::get_frame_blend_occlusion_shader(m_backend_type);
    blend_occlusion_config.local_size_x = 16;
    blend_occlusion_config.local_size_y = 16;
    blend_occlusion_config.name = "frame_blend_occlusion";
    if (!m_blend_occlusion_dispatcher->set_shader(blend_occlusion_config)) return false;

    return true;
}

gpu_backend_type GpuBackend::select_backend(gpu_backend_type preferred) {
    if (preferred != gpu_backend_type::none) return preferred;

#ifdef _WIN32
    if (is_dx12_available()) {
        print(MES::_inf, "<CV_GPU> 检测到DirectX 12支持，优先使用DX12");
        return gpu_backend_type::directx12;
    }
#endif

    if (is_opengl_available()) {
        print(MES::_inf, "<CV_GPU> 使用OpenGL后端");
        return gpu_backend_type::opengl;
    }

    return gpu_backend_type::none;
}

void GpuBackend::update_device_info() {
    m_device_info.backend = m_backend_type;
    m_device_info.is_initialized = true;

    auto info = m_device->get_device_info();
    m_device_info.device_name = info.device_name;
    m_device_info.max_work_group_size = info.max_compute_work_group_size;
    m_device_info.vram_mb = static_cast<uint32_t>(info.dedicated_video_memory / (1024 * 1024));
}

// ==================== ComputeManager 实现 ====================

ComputeManager& ComputeManager::instance() {
    static ComputeManager mgr;
    return mgr;
}

std::string ComputeManager::get_info() const {
    return m_backend.get_backend_summary();
}

bool ComputeManager::initialize(gpu_backend_type preferred) {
    if (!m_backend.initialize(preferred)) {
        print(MES::_err, "<CV_GPU_Manager> GPU计算管理器初始化失败");
        return false;
    }

    m_initialized = true;
    print(MES::_inf, "<CV_GPU_Manager> GPU计算管理器初始化成功");
    return true;
}

void ComputeManager::shutdown() {
    m_backend.shutdown();
    m_initialized = false;
}

cv::Mat ComputeManager::upscale(const cv::Mat& input, int dst_width, int dst_height,
                                  const CV::scaling::config& config) {
    if (!m_initialized || input.empty()) return cv::Mat();
    return m_backend.upscale(input, dst_width, dst_height, config);
}

cv::Mat ComputeManager::upscale_by_ratio(const cv::Mat& input, float scale,
                                           const CV::scaling::config& config) {
    if (!m_initialized || input.empty()) return cv::Mat();
    int dst_w = static_cast<int>(std::round(input.cols * scale));
    int dst_h = static_cast<int>(std::round(input.rows * scale));
    return upscale(input, dst_w, dst_h, config);
}

cv::Mat ComputeManager::generate_interpolated_frame(const cv::Mat& prev, const cv::Mat& curr,
                                                      float time_ratio,
                                                      const CV::interpolation::config& config) {
    if (!m_initialized || prev.empty() || curr.empty()) return cv::Mat();
    return m_backend.generate_interpolated_frame(prev, curr, time_ratio, config);
}

std::vector<cv::Mat> ComputeManager::generate_interpolated_frames(const cv::Mat& prev,
                                                                  const cv::Mat& curr,
                                                                  int factor,
                                                                  const CV::interpolation::config& config) {
    if (!m_initialized || prev.empty() || curr.empty()) return {};
    return m_backend.generate_interpolated_frames(prev, curr, factor, config);
}

cv::Mat ComputeManager::cas_sharpen(const cv::Mat& input, const CV::scaling::config& config) {
    if (!m_initialized || input.empty()) return cv::Mat();
    return m_backend.cas_sharpen(input, config);
}

} // namespace gpu
} // namespace CV