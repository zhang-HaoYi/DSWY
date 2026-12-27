/**
 * @file stereo_camera.cpp
 * @brief 双目相机实现
 *
 * 拼接帧读取与左右目拆分、CPU（StereoSGBM）/ GPU（RHI OpenGL 计算着色器）
 * 双路视差深度计算、runtime 内存池中间缓冲管理。
 * GPU 路径参照 src/CV/gpu/gpu_backend.cpp 的管线创建与 dispatch 流程：
 * dispatch 前必须 create_and_bind_descriptor_set 并绑定全部资源。
 * GL 上下文与创建线程亲和：所有 GL 调用（含管线创建/销毁前的解绑）独占专用深度线程。
 */

#include "CV/camera/stereo_camera.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>  // _putenv：关闭 OpenCV MSMF MFT 转换链（提速打开）
#include <cstring>
#include <vector>

#include <opencv2/imgproc.hpp>
#include <opencv2/calib3d.hpp>
#include <opencv2/videoio.hpp>  // VideoWriter::fourcc：DSHOW 的 MJPG 像素格式请求

#include "message/print.hpp"
#include "thread/pool.hpp"
#include "CV/camera/stereo_depth_filter.h"  // kDisparityInvalid / normalize_disparity_sentinel
#include "CV/gpu/shaders/stereo_depth_shader.h"
#include "debug/debug_config.hpp"
#include "debug/env.hpp"

#include <rhi/rhi.h>
#include <rhi/compute_shader.h>
// 后端具体头文件（仅在编译单元中可见，不暴露到公有头）
#include <rhi/opengl/gl_context.h>
#include <rhi/opengl/gl_resources.h>  // gl_texture：RHI 纹理数据上传/读回

namespace CV {

namespace {

// ========== 通用辅助（匿名命名空间） ==========

// 池块 RAII：析构时归还缓冲区（ptr 置空表示所有权已转移）
struct pool_mat_guard {
    runtime::memory::BufferPool* pool = nullptr;
    void* ptr = nullptr;
    ~pool_mat_guard() {
        if (pool && ptr) pool->release_buffer(ptr);
    }
};

// T5 修复：Census 路径唯一性阈值的库侧兼容映射（实现见
// StereoCamera::census_effective_uniqueness，头文件声明处有完整规则说明）。
// 背景：demo 用 uniqueness_ratio=0 表达「关闭唯一性检验」，但 Census 路径实际消费
// 独立的 census_uniqueness_ratio（默认 20 → margin=2 位），导致关检验意图丢失、
// 真实低纹理场景被大面积判歧义剔除。两种实现分开给默认值（SAD 5 / Census 20）
// 是用户裁定，必须保留，故用一个显式标志区分「默认值」与「用户显式设置值」。
// T5 修复轮 D1/D2：本实现从匿名命名空间提升为 StereoCamera 的静态成员函数，
// 使测试可直接钉住四条规则（匿名命名空间不可达，探针内联重写不构成库侧验证）。
// 函数只做纯计算、不修改存入的 m_depth_params，故 depth_params() 快照往返
// （demo 热键以快照为基底改单字段再写回）不会把隐式映射值固化成「显式值」：
// 显式关检验时快照仍为 20/未显式，热键把 uniqueness_ratio 调回 5 后自然恢复 20。

// T5 修复：Census 低纹理塌缩诊断开关（默认关闭，零开销零行为变化）。
// 环境变量 DSWY_CENSUS_DIAG=1 打开；DSWY_CENSUS_DIAG_EVERY=N 控制每 N 帧打一条
// （默认 30）。DSWY_ 规范键未设置或为空时由 dswy::debug::env_on 显式回退
// 同名 MYLIB_ 旧键，旧脚本行为逐位不变。仅深度线程调用，静态状态无竞态。
// 读回的摘要含：零描述子率（48 位全 0 的像素占比，低纹理区代价并列的代理指标）、
// 最终视差有效率、当前 margin。读回本身是同步 GL 调用，只在开关打开时执行，
// 生产默认路径完全不触碰。
bool census_diag_enabled() {
    static const bool enabled = [] {
        std::string value;
        if (!dswy::debug::env_on(DSWY_CENSUS_DIAG, value)) return false;
        return !value.empty() && value[0] == '1';
    }();
    return enabled;
}

int census_diag_every() {
    static const int every = [] {
        std::string value;
        if (!dswy::debug::env_on(DSWY_CENSUS_DIAG_EVERY, value)) return 30;
        const int n = std::atoi(value.c_str());
        return n > 0 ? n : 30;
    }();
    return every;
}

// 任意通道 BGR/BGRA/灰度 → CV_8UC1（dst 预分配同尺寸，不触发重分配）
void convert_to_gray(const cv::Mat& src, cv::Mat& dst) {
    if (src.type() == CV_8UC1) {
        src.copyTo(dst);
    } else if (src.channels() == 3) {
        cv::cvtColor(src, dst, cv::COLOR_BGR2GRAY);
    } else {
        cv::cvtColor(src, dst, cv::COLOR_BGRA2GRAY);
    }
}

// 帧率验收参数（后端候选选择的把关标准，候选循环见 init）：
// - 实测帧率须 >= k_fps_accept_ratio × 请求帧率，该后端才算可用——DSHOW 打开快
//   但对高分辨率拼接流常落在低帧率模式，须用实测帧率把关而非只看能否打开
// - 验收共读 k_fps_probe_frames 帧：前 k_fps_warmup_frames 帧为曝光/自动参数
//   预热丢弃，其余帧用于计算实测 fps
constexpr double k_fps_accept_ratio = 0.8;
constexpr int k_fps_probe_frames = 6;
constexpr int k_fps_warmup_frames = 2;

// MSMF 提速：关闭 OpenCV MSMF 的硬件变换（MFT）转换链。OpenCV 4.12 默认启用
// （cap_msmf.cpp getDefaultSourceConfig 中 MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS
// 默认 true），是 MSMF 打开极慢（真机实测 21 秒）与流重协商 initStream 失败的常见
// 根源；关闭后直接取设备原生帧。
// 有效性核查（OpenCV 4.12 源码 cap_msmf.cpp:956）：该参数是 getDefaultSourceConfig
// 的函数局部 const，每次 MSMF 打开时经 getConfigurationParameterBool → getenv 实时
// 读取（system.cpp:2272，无缓存）——故进程内 _putenv 有效，无需进程外设置，但必须
// 在任何 VideoCapture 创建之前调用（见 init，幂等）。
// R2 修复：旧代码误写变量名 OPENCV_VIDEOIO_MSMF_ENABLE_TRANSFORMATIONS（不存在），
// 提速从未生效——真机二轮 MSMF 打开仍耗时 21s 即证据；正确变量名含 HW_ 前缀。
void ensure_msmf_fast_open() {
    static bool done = false;
    if (done) return;
    done = true;
#ifdef _WIN32
    _putenv("OPENCV_VIDEOIO_MSMF_ENABLE_HW_TRANSFORMS=0");
#else
    // 非 Windows 无 MSMF 后端，空实现（平台隔离风格与下方 DSHOW 分支一致）
#endif
}

// FOURCC 数值 → 4 字符可读串（低字节在前，OpenCV 打包顺序）；
// 出局诊断日志用（如确认 DSHOW 的 MJPG 请求是否生效）
std::string fourcc_to_str(int f) {
    char s[5] = {
        static_cast<char>(f & 0xFF),
        static_cast<char>((f >> 8) & 0xFF),
        static_cast<char>((f >> 16) & 0xFF),
        static_cast<char>((f >> 24) & 0xFF),
        '\0'
    };
    return std::string(s);
}

// steady_clock 计时辅助：返回自 start 起经过的毫秒数（init 各阶段耗时日志用）
long long elapsed_ms(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();
}

} // anonymous namespace

// ==================== 深度参数与唯一性映射 ====================

void StereoCamera::set_depth_params(const stereo_depth_params& params) {
    std::lock_guard<std::mutex> lock(m_depth_params_mutex);
    m_depth_params = params;
    if (m_depth_params.block_size < 3) {
        print(MES::_war, "<StereoCamera> block_size={} 非法（须 >=3 且奇数，1 时 SAD 恒 0），已钳到 3", m_depth_params.block_size);
        m_depth_params.block_size = 3;
    } else if (m_depth_params.block_size % 2 == 0) {
        ++m_depth_params.block_size;
        print(MES::_war, "<StereoCamera> block_size 须为奇数，已调整为 {}", m_depth_params.block_size);
    }
    // 哨兵自动推断（T5 修复轮 D1）：C++ 结构体成员无法区分「用户显式写了 20」与
    // 「没写、取默认 20」，故以「入参是否等于库默认值」近似。非默认值一定是用户
    // 显式设置的（结构体默认成员就是库默认），据此置 explicit=true 让兼容映射让位；
    // 等于默认值时保留调用方传入的 explicit（默认 false = 未显式，参与映射），
    // 从而「显式设 20 且置 explicit=true 钉住 20」的逃生通道可达。
    if (m_depth_params.census_uniqueness_ratio != k_default_census_uniqueness_ratio) {
        m_depth_params.census_uniqueness_explicit = true;
    }
}

int StereoCamera::census_effective_uniqueness(const stereo_depth_params& p) {
    const bool explicit_census = p.census_uniqueness_explicit ||
        p.census_uniqueness_ratio != k_default_census_uniqueness_ratio;
    if (!explicit_census && p.uniqueness_ratio == 0) {
        return 0;
    }
    return p.census_uniqueness_ratio < 0 ? 0 : p.census_uniqueness_ratio;
}

// ==================== 构造 / 析构 ====================

StereoCamera::StereoCamera()
    : m_mem_token("StereoCamera", 64 * 1024 * 1024) {}

StereoCamera::~StereoCamera() {
    stop();                    // 基类：停采集循环并等待退出（此后深度线程不再被唤醒）
    shutdown_depth_compute();  // 置退出标志并 join 深度线程（防 UAF）
    shutdown_gpu_pipeline();   // 释放 RHI 资源（深度线程已退出并解除上下文绑定）
}

// ==================== 初始化 ====================

bool StereoCamera::init(int device_id, stereo_layout layout, cv::Size mono_size,
                        int fps, bool show) {
    if (m_is_initialized) {
        print(MES::_err, "<StereoCamera> 已经初始化");
        return false;
    }
    if (layout == stereo_layout::dual_device) {
        print(MES::_war, "<StereoCamera> dual_device 布局请使用 init_dual");
        return false;
    }
    if (mono_size.width <= 0 || mono_size.height <= 0) {
        print(MES::_err, "<StereoCamera> 单目分辨率非法: {}x{}", mono_size.width, mono_size.height);
        return false;
    }
    if (!thread::get_pool().is_initialized()) {
        print(MES::_err, "<StereoCamera> 线程池未初始化，采集循环无法运行");
        return false;
    }

    m_device_id = device_id;
    m_layout = layout;
    m_frame_interval = std::chrono::milliseconds(1000 / (fps > 0 ? fps : 30));
    m_show_flag = show;
    m_window_name = "Stereo Camera " + std::to_string(device_id);

    // 请求 2 倍单目分辨率：left_right → 宽×2，top_bottom → 高×2
    const int w = mono_size.width;
    const int h = mono_size.height;
    // 帧率验收基准：fps<=0 按 30 处理（与 m_frame_interval 的默认口径一致）
    const double request_fps = (fps > 0 ? fps : 30);

    // ---------- 后端候选序列 + 实测帧率验收 ----------
    // 为什么按候选序列尝试而非定死单一后端：Windows 下 CAP_ANY 默认落 MSMF，打开
    // 常需 1~3 秒；DSHOW 打开仅数百 ms，但对高分辨率拼接流（如 2560x720）默认常
    // 协商到低帧率/未压缩模式，用户实测采集帧率从 21fps 掉到 17fps，而 MSMF 反而
    // 能维持更高帧率。打开速度与帧率不可兼得时帧率优先：逐个候选走"打开 →
    // 分辨率协商 → 探测帧验证 → 实测帧率验收"完整流程，第一个通过验收的后端
    // 胜出；全部未通过则回退最后一个协商成功的候选（CAP_ANY 兜底 = 旧基线行为）
    // 并告警。
    std::vector<int> backend_candidates;
#ifdef _WIN32
    backend_candidates = {cv::CAP_DSHOW, cv::CAP_ANY};
#else
    backend_candidates = {cv::CAP_ANY};
#endif

    // MSMF 提速：必须在任何 VideoCapture 创建之前设置（进程内首次生效，幂等）
    ensure_msmf_fast_open();

    const auto backend_select_start = std::chrono::steady_clock::now();

    // 读回比对辅助：读回实际分辨率，与期望拼接几何直接比对（不发起任何 set）。
    // 历史 bug：旧逻辑按 fw ≈ 2*fh 判左右、fh ≈ 2*fw 判上下，仅对正方形单目成立；
    // 16:9 等非方形单目的左右拼接帧（如 1280x720 单目 → 2560x720，32:9）会被误判
    // 为"无法判定"而拒绝。现改为：请求哪方向就按该方向的拼接尺寸直接比对读回值，
    // 容差取请求维度的 1/8（宽高各自算），兼容设备轻微调整；明显不匹配（如请求
    // 1920 实际读回 2560）仍会被拒绝。
    auto read_matches = [&](int ew, int eh) -> bool {
        const int fw = static_cast<int>(m_cap->get(cv::CAP_PROP_FRAME_WIDTH));
        const int fh = static_cast<int>(m_cap->get(cv::CAP_PROP_FRAME_HEIGHT));
        if (fw <= 0 || fh <= 0) return false;
        const int tol_w = std::max(4, ew / 8);
        const int tol_h = std::max(4, eh / 8);
        return std::abs(fw - ew) <= tol_w && std::abs(fh - eh) <= tol_h;
    };

    // 单维度 set + 计时日志：每次 set 都是一次流重协商（数百 ms~秒级；真机 MSMF
    // 实测单次约 30s），打点耗时供下次真机直接验证"减少 set 次数"的收益
    auto set_dim = [&](int prop_id, int value) {
        const auto set_start = std::chrono::steady_clock::now();
        m_cap->set(prop_id, value);
        print(MES::_inf, "<StereoCamera> set {}={} 耗时 {} ms",
              prop_id == cv::CAP_PROP_FRAME_WIDTH ? "宽度" : "高度",
              value, elapsed_ms(set_start));
    };

    // 请求一个拼接方向并按读回值校验（单 set 优先两段式）：先只 set 主维度并读回
    // 校验，整体命中即单次流重启完成——每减少一次 set 就省约 30s（本机实测，旧逻辑
    // 对已处于目标分辨率的设备也会连做两次 set，其中副维度那次纯属浪费的重启）；
    // 未命中才补 set 副维度做第二次流重启后再验。命中返回 1（宽×2）/ 2（高×2），
    // 不匹配返回 0。
    auto request_and_check = [&](bool wide) -> int {
        const int ew = wide ? 2 * w : w;  // 期望拼接宽
        const int eh = wide ? h : 2 * h;  // 期望拼接高
        // 第一段：主维度（left_right 先宽，top_bottom 先高）
        if (wide) set_dim(cv::CAP_PROP_FRAME_WIDTH, ew);
        else      set_dim(cv::CAP_PROP_FRAME_HEIGHT, eh);
        if (read_matches(ew, eh)) return wide ? 1 : 2;
        // 第二段：整体未命中才补 set 副维度（第二次流重启）
        if (wide) set_dim(cv::CAP_PROP_FRAME_HEIGHT, eh);
        else      set_dim(cv::CAP_PROP_FRAME_WIDTH, ew);
        return read_matches(ew, eh) ? (wide ? 1 : 2) : 0;
    };

    // 单个后端候选的完整尝试：打开 →（DSHOW）请求 MJPG → 分辨率协商 → 探测帧
    // （真实出图验证协商生效）→ 帧率实测。返回 true = 通过帧率验收（该候选胜出）。
    // 协商成功但帧率不达标时仍会填充出参（供调用方记录为兜底候选）再返回 false；
    // 出局时 m_cap 不在此 reset，留待下一候选重开覆盖，或由调用方在最终失败路径清理。
    // enforce_fps=false 仅供兜底重开使用：照常实测帧率但不据此出局（设备可用优先）。
    auto try_backend = [&](int backend_id, int& out_cls, cv::Mat& out_probe,
                           double& out_measured_fps, bool enforce_fps) -> bool {
        // 打开设备（上一候选的 cap 在此被覆盖释放，无残留）
        const auto open_start = std::chrono::steady_clock::now();
        m_cap = std::make_unique<cv::VideoCapture>(device_id, backend_id);
        if (!m_cap->isOpened()) {
            print(MES::_war, "<StereoCamera> 后端 id={} 打开设备 {} 失败，回退下一候选",
                  backend_id, device_id);
            return false;
        }
        print(MES::_inf, "<StereoCamera> 设备 {} 打开成功: 后端 {} 耗时 {} ms",
              device_id, m_cap->getBackendName(), elapsed_ms(open_start));

        // 布局判定 / 分辨率协商（先协商后读帧——真机回归教训：R1 曾把探测帧读取
        // 提前到协商之前，MSMF 在已启动流上做 set 重协商会 "Failed to select
        // stream 0" 直接把流弄死；旧流程（先 set 后读）MSMF 正常。为此 automatic
        // 放弃"探测帧几何推断方向"的单次协商优化，恢复旧的先宽后高两次尝试——
        // 推断优化省下的时间远抵不上 MSMF 流被破坏的代价）。
        // 每次 set 都是一次流重协商（数百 ms~秒级），计时日志用于确认协商开销。
        const auto layout_start = std::chrono::steady_clock::now();
        int cls_local = 0;
        if (layout == stereo_layout::automatic) {
            // 先宽后高逐个尝试（保底正确性，最多两次）；不再做探测帧几何推断
            cls_local = request_and_check(true);
            if (cls_local == 0) cls_local = request_and_check(false);
        } else if (layout == stereo_layout::left_right) {
            cls_local = request_and_check(true);
        } else {  // top_bottom
            cls_local = request_and_check(false);
        }
        if (cls_local == 0) {
            print(MES::_war, "<StereoCamera> 后端 {} 不支持双目拼接分辨率 {}x{}（读回 {}x{}），回退下一候选",
                  m_cap->getBackendName(), w, h,
                  static_cast<int>(m_cap->get(cv::CAP_PROP_FRAME_WIDTH)),
                  static_cast<int>(m_cap->get(cv::CAP_PROP_FRAME_HEIGHT)));
            return false;
        }
        print(MES::_inf, "<StereoCamera> 分辨率协商完成: 耗时 {} ms", elapsed_ms(layout_start));

#ifdef _WIN32
        if (backend_id == cv::CAP_DSHOW) {
            // MJPEG 请求必须在分辨率协商之后，且保证 FOURCC 是对流的最后一次 set：
            // 真机教训——先 FOURCC 后 set(W/H) 时，分辨率 set 会把像素格式重置回
            // 设备默认 YUY2（2560×720 未压缩超 USB 带宽，实测仅 5fps）；相机支持
            // MJPEG（真机确认），协商定尺寸后切 MJPG 子模式可恢复满帧率。
            // set 失败无害：格式是否生效由下方日志与帧率实测把关。
            m_cap->set(cv::CAP_PROP_FOURCC, cv::VideoWriter::fourcc('M', 'J', 'P', 'G'));
            // 格式切换可能连带重置分辨率（设备回默认模式）：读回校验，不符则按
            // 已定方向重协商一次后再次切 FOURCC（最终操作必须是 FOURCC，否则又
            // 被重置）。多出的流重开启在 DSHOW 上仅数百 ms，可接受。
            const bool wide = (cls_local == 1);
            if (!read_matches(wide ? 2 * w : w, wide ? h : 2 * h)) {
                print(MES::_inf, "<StereoCamera> DSHOW FOURCC 切换重置了分辨率，重协商一次");
                if (request_and_check(wide) != cls_local) {
                    print(MES::_war, "<StereoCamera> DSHOW FOURCC 切换后无法恢复拼接分辨率，回退下一候选");
                    return false;
                }
                m_cap->set(cv::CAP_PROP_FOURCC, cv::VideoWriter::fourcc('M', 'J', 'P', 'G'));
            }
            print(MES::_inf, "<StereoCamera> DSHOW MJPG 请求后实际 FOURCC: {}",
                  fourcc_to_str(static_cast<int>(m_cap->get(cv::CAP_PROP_FOURCC))));
        }
#endif

        // 协商后探测帧：用真实出图验证协商真正生效——set 失败后 get(FRAME_WIDTH/
        // HEIGHT) 返回的恰是刚请求的值（真机日志证实），read_matches 拿请求值与
        // 读回值比对必然命中、不可信；必须靠实际读帧说话。读失败/异常 → 该候选出局。
        // 同时确定像素格式（m_frame_type）：流重协商只改宽高不改像素格式，
        // 内存池块大小（elemSize）可放心复用探测帧的值。
        const auto probe_start = std::chrono::steady_clock::now();
        cv::Mat probe;
        try {
            if (!m_cap->read(probe) || probe.empty()) {
                print(MES::_war, "<StereoCamera> 后端 {} 协商后无有效帧，回退下一候选",
                      m_cap->getBackendName());
                return false;
            }
        } catch (const cv::Exception& e) {
            // 流死掉时 OpenCV 内部 retrieveFrame 构造 Mat 会抛断言异常
            //（真机：Assertion failed (_step >= minstep) in cv::Mat::Mat），
            // 必须接住转成候选出局，否则直接 terminate 整个进程
            print(MES::_war, "<StereoCamera> 后端 {} 协商后读帧异常: {:.120}，回退下一候选",
                  m_cap->getBackendName(), e.what());
            return false;
        }
        m_frame_type = probe.type();
        print(MES::_inf, "<StereoCamera> 探测帧读取成功: {}x{} 耗时 {} ms",
              probe.cols, probe.rows, elapsed_ms(probe_start));

        // 协商成功且出图验证通过：先填出参——帧率不达标出局时，调用方仍需以此记录兜底候选
        out_cls = cls_local;
        out_probe = probe;

        // 帧率实测验收：不读 CAP_PROP_FPS——它常返回协商模式的标称值（如标 30 实跑
        // 17），不可信；改为连续读帧用 steady_clock 实测。前 2 帧为曝光/自动参数预热
        // 丢弃；t1=第 2 帧读完、t5=第 6 帧读完，其间恰 4 次 read = 4 个帧间隔，
        // 实测 fps = 4 / (t5 - t1)。验收帧仅用于计时、读后即弃（正式采集由基类
        // 循环开始后进行），不需要保留内容。
        std::chrono::steady_clock::time_point t1{}, t5{};
        bool frames_ok = true;
        for (int i = 0; i < k_fps_probe_frames; ++i) {
            cv::Mat warm;
            try {
                if (!m_cap->read(warm) || warm.empty()) {
                    frames_ok = false;
                    break;
                }
            } catch (const cv::Exception& e) {
                // 同探测帧：流死掉时 OpenCV 内部构造 Mat 抛断言异常，接住转出局，
                // 避免 terminate 整个进程
                print(MES::_war, "<StereoCamera> 后端 {} 帧率验收读帧异常: {:.120}，回退下一候选",
                      m_cap->getBackendName(), e.what());
                return false;
            }
            if (i == k_fps_warmup_frames - 1) t1 = std::chrono::steady_clock::now();
            if (i == k_fps_probe_frames - 1) t5 = std::chrono::steady_clock::now();
        }
        if (!frames_ok) {
            print(MES::_war, "<StereoCamera> 后端 {} 帧率验收期间采集失败（FOURCC {}），回退下一候选",
                  m_cap->getBackendName(),
                  fourcc_to_str(static_cast<int>(m_cap->get(cv::CAP_PROP_FOURCC))));
            return false;
        }
        const double span_s = std::chrono::duration<double>(t5 - t1).count();
        out_measured_fps = (span_s > 1e-6)
            ? static_cast<double>(k_fps_probe_frames - k_fps_warmup_frames) / span_s
            : 0.0;
        if (enforce_fps && out_measured_fps < k_fps_accept_ratio * request_fps) {
            // FOURCC 诊断：确认 MJPG 请求是否被设备/后端接受（DSHOW 出局时重点排查项）
            print(MES::_war, "<StereoCamera> 后端 {} 实测帧率 {:.1f} < 验收阈值 {:.1f}（FOURCC {}），回退下一候选",
                  m_cap->getBackendName(), out_measured_fps,
                  k_fps_accept_ratio * request_fps,
                  fourcc_to_str(static_cast<int>(m_cap->get(cv::CAP_PROP_FOURCC))));
            return false;
        }
        return true;
    };

    // 候选循环：第一个通过帧率验收的后端胜出；协商成功但验收不过的候选记为兜底
    int cls = 0;                      // 胜出/兜底候选的布局判定结果（显式校验与单目尺寸推导消费）
    cv::Mat probe;                    // 胜出/兜底候选的探测帧（内存池块大小来源）
    double measured_fps = 0.0;        // 胜出/兜底候选的实测帧率
    int chosen_backend = -1;          // 胜出/兜底后端（-1 = 无任何候选协商成功）
    bool cap_matches_chosen = false;  // m_cap 是否仍指向 chosen_backend（未被后续失败候选覆盖）
    bool fps_accepted = false;        // 是否有候选通过帧率验收
    for (int backend_id : backend_candidates) {
        int cand_cls = 0;
        cv::Mat cand_probe;
        double cand_fps = 0.0;
        cap_matches_chosen = false;  // 本轮将重开设备，旧 cap 必被覆盖
        if (try_backend(backend_id, cand_cls, cand_probe, cand_fps, true)) {
            cls = cand_cls;
            probe = cand_probe;
            measured_fps = cand_fps;
            chosen_backend = backend_id;
            cap_matches_chosen = true;
            fps_accepted = true;
            break;
        }
        if (cand_cls != 0) {
            // 协商成功但帧率验收未过：记为兜底候选，继续尝试下一候选
            cls = cand_cls;
            probe = cand_probe;
            measured_fps = cand_fps;
            chosen_backend = backend_id;
            cap_matches_chosen = true;
        }
    }

    if (!fps_accepted) {
        if (chosen_backend == -1) {
            // 所有候选连协商都未通过（含打不开/无帧），无兜底可用
            print(MES::_err, "<StereoCamera> 无法打开设备 {}（所有候选后端均无法完成打开+拼接分辨率协商：请确认设备 id 有效、未被其他程序占用、且设备支持拼接分辨率）", device_id);
            m_cap.reset();
            return false;
        }
        if (!cap_matches_chosen) {
            // 兜底候选的 cap 已被后续失败候选覆盖：重开兜底后端走完整流程
            //（不再做帧率验收，设备可用性优先），cls/probe/m_frame_type 全部
            // 由本次重开重新赋值，不残留失败候选的状态
            int retry_cls = 0;
            cv::Mat retry_probe;
            double retry_fps = 0.0;
            if (!try_backend(chosen_backend, retry_cls, retry_probe, retry_fps, false)) {
                print(MES::_err, "<StereoCamera> 设备 {} 兜底后端重开失败，初始化中止", device_id);
                m_cap.reset();
                return false;
            }
            cls = retry_cls;
            probe = retry_probe;
            measured_fps = retry_fps;
        }
        print(MES::_war, "<StereoCamera> 设备 {} 所有后端实测帧率均低于验收阈值 {:.1f}，回退后端 {}（实测 {:.1f}）",
              device_id, k_fps_accept_ratio * request_fps,
              m_cap->getBackendName(), measured_fps);
    }

    print(MES::_inf, "<StereoCamera> 后端选择完成: {} 实测 fps {:.1f}（请求 {}）总耗时 {} ms",
          m_cap->getBackendName(), measured_fps, static_cast<int>(request_fps),
          elapsed_ms(backend_select_start));

    // 显式布局：强制按指定方向校验
    if (layout == stereo_layout::left_right && cls != 1) {
        print(MES::_err, "<StereoCamera> 设备 {} 实际为上下拼接，与请求的 left_right 不符", device_id);
        m_cap.reset();
        return false;
    }
    if (layout == stereo_layout::top_bottom && cls != 2) {
        print(MES::_err, "<StereoCamera> 设备 {} 实际为左右拼接，与请求的 top_bottom 不符", device_id);
        m_cap.reset();
        return false;
    }

    m_resolved_layout = (cls == 1) ? stereo_layout::left_right : stereo_layout::top_bottom;
    m_layout_resolved = true;

    // 读回实际分辨率，推导单目尺寸
    const int fw = static_cast<int>(m_cap->get(cv::CAP_PROP_FRAME_WIDTH));
    const int fh = static_cast<int>(m_cap->get(cv::CAP_PROP_FRAME_HEIGHT));
    m_mono_size = (cls == 1) ? cv::Size(fw / 2, fh) : cv::Size(fw, fh / 2);
    if (m_mono_size != mono_size) {
        print(MES::_war, "<StereoCamera> 实际单目分辨率 {}x{} 与请求 {}x{} 不一致，按实际值处理",
              m_mono_size.width, m_mono_size.height, mono_size.width, mono_size.height);
    }

    // 探测帧尺寸交叉校验：get 读回值在真机上被证实不可信（set 失败后 get 返回的
    // 恰是刚请求的值），协商假通过时宁可失败也不静默无图——按探测帧实际尺寸沿
    // 判定方向换算单目尺寸再比对一次，不一致直接 init 失败（真机教训：read 出的
    // 帧尺寸才是唯一可信来源）
    const int probe_mono_w = (cls == 1) ? probe.cols / 2 : probe.cols;
    const int probe_mono_h = (cls == 1) ? probe.rows : probe.rows / 2;
    if (probe_mono_w != m_mono_size.width || probe_mono_h != m_mono_size.height) {
        print(MES::_err, "<StereoCamera> 探测帧 {}x{} 换算单目 {}x{} 与协商读回 {}x{} 推导的 {}x{} 不符，初始化失败",
              probe.cols, probe.rows, probe_mono_w, probe_mono_h,
              fw, fh, m_mono_size.width, m_mono_size.height);
        m_cap.reset();
        return false;
    }

    // 内存池：块大小 = 单目图字节数；预算覆盖 拆分缓存 2 + 拆分在途 2 + 深度中间 2 + 余量
    const size_t mono_bytes =
        static_cast<size_t>(m_mono_size.area()) * static_cast<size_t>(probe.elemSize());
    const size_t needed_budget = mono_bytes * 10;
    if (m_mem_token.budget() < needed_budget) {
        m_mem_token.expand_budget(needed_budget - m_mem_token.budget());
    }
    m_pool = std::make_unique<runtime::memory::BufferPool>(m_mem_token, mono_bytes, 8);

    m_is_initialized = true;

    // 启动专用深度计算线程：GL 上下文线程亲和，GL 调用独占本线程
    m_depth_thread = std::thread(&StereoCamera::depth_thread_func, this);

    print(MES::_inf, "<StereoCamera> 初始化成功: 设备 {} 布局 {} 单目 {}x{}",
          device_id,
          (m_resolved_layout == stereo_layout::left_right ? "left_right" : "top_bottom"),
          m_mono_size.width, m_mono_size.height);
    return true;
}

bool StereoCamera::init_dual(int left_device_id, int right_device_id, int fps, bool show) {
    (void)left_device_id;
    (void)right_device_id;
    (void)fps;
    (void)show;
    print(MES::_war, "<StereoCamera> init_dual 未实现");
    return false;
}

// ==================== 图像获取 ====================

bool StereoCamera::get_left_image(cv::Mat& output) {
    std::lock_guard<std::mutex> lock(m_pair_mutex);
    if (m_pair.left.empty()) return false;
    output = m_pair.left.clone();  // 深拷贝出池
    return true;
}

bool StereoCamera::get_right_image(cv::Mat& output) {
    std::lock_guard<std::mutex> lock(m_pair_mutex);
    if (m_pair.right.empty()) return false;
    output = m_pair.right.clone();  // 深拷贝出池
    return true;
}

bool StereoCamera::get_depth_image(cv::Mat& output) {
    std::lock_guard<std::mutex> lock(m_depth_mutex);
    if (m_depth_image.empty()) return false;
    output = m_depth_image.clone();
    return true;
}

// ==================== 标定与深度单位 ====================

bool StereoCamera::build_rectify_maps(const StereoCamera::stereo_calibration& calib,
                                      cv::Size image_size,
                                      cv::Mat& left_map_x, cv::Mat& left_map_y,
                                      cv::Mat& right_map_x, cv::Mat& right_map_y,
                                      StereoCamera::stereo_calibration* out) {
    // 尺寸一致性是硬门：intrinsics.width/height 必须与目标灰度图尺寸严格相等，
    // 否则 stereoRectify 的投影与主点口径与缓冲不符，会破坏 m_mono_size 的
    // 灰度缓冲与视差输出尺寸假设。这里直接拒绝，调用方保持恒等（不 remap）。
    if (!calib.valid() || image_size.width <= 0 || image_size.height <= 0 ||
        calib.intrinsics.width != image_size.width ||
        calib.intrinsics.height != image_size.height) {
        return false;
    }

    const cv::Matx33f K(calib.intrinsics.fx, 0.0f, calib.intrinsics.cx,
                        0.0f, calib.intrinsics.fy, calib.intrinsics.cy,
                        0.0f, 0.0f, 1.0f);

    cv::Matx33f R1, R2;
    cv::Matx<float, 3, 4> P1, P2;
    cv::Matx44f Q;
    try {
        // 左右同内参、各自畸变系数；R/T 为右目相对左目外参（T 单位米，与
        // stereoRectify 的期望口径一致，Q 的平移分量因此同为米）。
        // 不传 flags：默认 CV_CALIB_ZERO_DISPARITY 关闭，保留水平视差自由度；
        // 默认 alpha=0，畸变校正后无黑边裁切问题（边缘像素 remap 落在边界内）。
        cv::stereoRectify(K, calib.left_distortion,
                          K, calib.right_distortion,
                          image_size, calib.R, calib.T,
                          R1, R2, P1, P2, Q);
        // 关键：用新的 P1/P2 而非 K 生成 map。新 P1 恒为 [fx 0 cx 0]，使
        // 未畸变 R=I 时 map 逐像素恒等（默认零改动）；P2 含 fx*B 平移项
        // （符号随 OpenCV 4.12 的 T 约定，实测为 +fx*B；map 只用 3x3 部分，
        // 平移列不影响像素坐标，故默认右目 map 同样恒等）。
        cv::initUndistortRectifyMap(K, calib.left_distortion, R1, P1,
                                    image_size, CV_32FC1, left_map_x, left_map_y);
        cv::initUndistortRectifyMap(K, calib.right_distortion, R2, P2,
                                    image_size, CV_32FC1, right_map_x, right_map_y);
    } catch (const cv::Exception&) {
        // OpenCV 在畸形外参（如零平移）时可能抛异常：保持 rectified=false，
        // 由调用方退回恒等通路，不把异常传播到采集线程的 set_calibration。
        return false;
    }

    if (left_map_x.empty() || left_map_y.empty() ||
        right_map_x.empty() || right_map_y.empty() ||
        left_map_x.size() != image_size || right_map_x.size() != image_size) {
        return false;
    }

    if (out) {
        // 先把入参标定整体拷入 out：单测从默认构造的 out 取 valid_rectify()
        // 时，若只写 R1/R2/P1/P2/Q 而 intrinsics/baseline 仍为空，valid()
        // 为假会让 valid_rectify() 错判为 false。写入前先同步标定本体。
        *out = calib;
        out->R1 = R1;
        out->R2 = R2;
        out->P1 = P1;
        out->P2 = P2;
        out->Q = Q;
        out->rectified = true;
    }
    return true;
}

void StereoCamera::set_calibration(const StereoCamera::stereo_calibration& calib) {
    bool rectify_ok = false;
    bool size_mismatch = false;
    // 标定与 map 在同一临界区内整体替换：深度线程持 m_calibration_mutex 取
    // 快照时，标定与 map 永远同属一次 set_calibration，不会出现「标定说已
    // 校正、map 还是上一版」的错位窗口。stereoRectify + 两次 map 生成都在
    // 锁内完成（仅标定变更时触发，非每帧，符合 C-C4）。
    {
        std::lock_guard<std::mutex> lock(m_calibration_mutex);
        cv::Mat left_x, left_y, right_x, right_y;
        StereoCamera::stereo_calibration applied = calib;
        if (calib.valid()) {
            if (calib.intrinsics.width == m_mono_size.width &&
                calib.intrinsics.height == m_mono_size.height) {
                rectify_ok = build_rectify_maps(calib, m_mono_size,
                                                left_x, left_y, right_x, right_y, &applied);
            } else {
                size_mismatch = true;
            }
        }
        // 成功时 applied.rectified=true 且 map 已就绪；失败时保持入参的
        // rectified 值（调用方若传 true 但重算失败，这里强制回落 false）。
        if (!rectify_ok) applied.rectified = false;
        m_calibration = applied;
        if (rectify_ok) {
            m_rectify_left_map_x = left_x;
            m_rectify_left_map_y = left_y;
            m_rectify_right_map_x = right_x;
            m_rectify_right_map_y = right_y;
        } else {
            m_rectify_left_map_x.release();
            m_rectify_left_map_y.release();
            m_rectify_right_map_x.release();
            m_rectify_right_map_y.release();
        }
    }
    // 单位切换是消费方最容易踩的坑（米制与视差的无效值口径不同），变更时打一条
    // 日志留痕：现场只看到数值变化却查不出是谁改的单位时，这行日志能定位到源头
    if (calib.valid()) {
        print(MES::_inf, "<StereoCamera> 标定已设置：fx={:.1f} fy={:.1f} cx={:.1f} cy={:.1f} "
              "{}x{} 基线={:.4f} m，深度单位切换为米（Z = fx * B / d）",
              calib.intrinsics.fx, calib.intrinsics.fy,
              calib.intrinsics.cx, calib.intrinsics.cy,
              calib.intrinsics.width, calib.intrinsics.height,
              calib.baseline_m);
        if (size_mismatch) {
            print(MES::_war, "<StereoCamera> 标定内参 {}x{} 与单目分辨率 {}x{} 不一致，"
                  "跳过极线校正（保持恒等，视差尺寸不变）",
                  calib.intrinsics.width, calib.intrinsics.height,
                  m_mono_size.width, m_mono_size.height);
        } else if (!rectify_ok) {
            print(MES::_war, "<StereoCamera> 极线校正计算失败（stereoRectify 或 "
                  "initUndistortRectifyMap 异常/空输出），本次标定保持未校正（rectified=false）");
        }
    } else {
        print(MES::_inf, "<StereoCamera> 标定无效（内参未设或基线非正），深度单位退回视差");
    }
}

StereoCamera::stereo_calibration StereoCamera::calibration() const {
    std::lock_guard<std::mutex> lock(m_calibration_mutex);
    return m_calibration;
}

DepthUnit StereoCamera::depth_unit() const {
    // 判据与深度线程换算用的是同一个 valid()，保证声明与缓存内容同源：
    // 这里不能缓存成成员变量，否则 set_calibration 与深度线程之间会有一段
    // 声明已切米而缓存仍是视差的窗口期
    std::lock_guard<std::mutex> lock(m_calibration_mutex);
    return m_calibration.valid() ? DepthUnit::meters : DepthUnit::disparity;
}

// ==================== 采集 ====================

bool StereoCamera::cap_ture_frame(cv::Mat& color, cv::Mat& depth) {
    if (!m_cap || !m_cap->isOpened()) return false;
    (void)depth;  // 深度由专用线程异步计算写入 m_depth_image，本函数不触碰（基类约定）

    cv::Mat frame;
    if (!m_cap->read(frame) || frame.empty()) return false;

    // 按已判定布局计算左右 ROI
    const int mw = m_mono_size.width;
    const int mh = m_mono_size.height;
    if (mw <= 0 || mh <= 0) return false;
    const cv::Rect left_rect(0, 0, mw, mh);
    const cv::Rect right_rect = (m_resolved_layout == stereo_layout::left_right)
        ? cv::Rect(mw, 0, mw, mh)
        : cv::Rect(0, mh, mw, mh);
    if (frame.cols < right_rect.x + right_rect.width ||
        frame.rows < right_rect.y + right_rect.height) {
        return false;  // 拼接帧分辨率与布局不符
    }

    // 拆分到中间缓冲（池优先，耗尽回退堆）
    pool_mat_guard left_guard, right_guard;
    left_guard.pool = right_guard.pool = m_pool.get();
    left_guard.ptr = m_pool ? m_pool->get_buffer() : nullptr;
    right_guard.ptr = m_pool ? m_pool->get_buffer() : nullptr;

    cv::Mat left_buf, right_buf;
    if (left_guard.ptr) left_buf = cv::Mat(mh, mw, m_frame_type, left_guard.ptr);
    else left_buf.create(mh, mw, m_frame_type);
    if (right_guard.ptr) right_buf = cv::Mat(mh, mw, m_frame_type, right_guard.ptr);
    else right_buf.create(mh, mw, m_frame_type);

    frame(left_rect).copyTo(left_buf);
    frame(right_rect).copyTo(right_buf);

    // color 对外输出左目（约定）：深拷贝出池，基类会换入 m_color_image 缓存
    color = left_buf.clone();

    // 左右目成对入缓存（单一互斥锁：替换与读取都以对为单位，保证左右快照同帧），旧池块归还
    {
        std::lock_guard<std::mutex> lock(m_pair_mutex);
        void* old_left = m_pair.left_pool_ptr;
        void* old_right = m_pair.right_pool_ptr;
        m_pair.left = left_buf;
        m_pair.right = right_buf;
        m_pair.left_pool_ptr = left_guard.ptr;
        m_pair.right_pool_ptr = right_guard.ptr;
        left_guard.ptr = nullptr;   // 所有权转移给缓存
        right_guard.ptr = nullptr;
        if (old_left && m_pool) m_pool->release_buffer(old_left);
        if (old_right && m_pool) m_pool->release_buffer(old_right);
    }

    // 唤醒专用深度线程（has_work 合并：计算慢于采集时自动连续处理最新一帧）
    {
        std::lock_guard<std::mutex> lock(m_depth_wake_mutex);
        m_depth_has_work = true;
    }
    m_depth_wake_cv.notify_one();
    return true;
}

// ==================== 深度线程 ====================

void StereoCamera::depth_thread_func() {
    m_depth_thread_id = std::this_thread::get_id();  // 首行写入，供 GL 亲和校验

    // 崩溃兜底：std::thread 入口逃逸任何异常都会触发 std::terminate 崩整个进程
    // （真机 0xC0000409 / FAST_FAIL_FATAL_APP_EXIT）。本线程所有逻辑包在 try 内，
    // 兜底只记告警、置 GPU 失败标记，绝不向外抛，保证采集进程存活并回退 CPU。
    try {
        // GPU 管线预热：GL 上下文与线程亲和，管线必须在深度线程创建（init 线程调用
        // 会被亲和校验拒绝）。趁首帧采集前在本线程提前建好管线（GL 上下文 + 着色器
        // 编译），与 init 返回后用户取首帧并行，消除首张深度图的管线创建延迟。
        // 失败仅在函数内部告警并置永久失败标记，回退 CPU 路径，线程照常进入等待循环。
        // 注意锁范围：只持锁取 prefer_gpu 快照，GL 初始化（数百 ms）在锁外执行，
        // 避免阻塞用户线程的 set_depth_params / depth_params。
        bool prefer_gpu = false;
        bool census_enabled = true;
        {
            std::lock_guard<std::mutex> lock(m_depth_params_mutex);
            prefer_gpu = m_depth_params.prefer_gpu;
            census_enabled = m_depth_params.census_enabled;
        }
        if (prefer_gpu) {
            ensure_gpu_pipeline(census_enabled);
        }

        while (true) {
            std::unique_lock<std::mutex> lock(m_depth_wake_mutex);
            m_depth_wake_cv.wait(lock, [this] { return m_depth_quit || m_depth_has_work; });
            const bool quit = m_depth_quit;
            const bool work = m_depth_has_work && !quit;
            m_depth_has_work = false;
            lock.unlock();
            if (quit) break;
            if (work) depth_compute_once();
        }
    } catch (const std::exception& e) {
        print(MES::_war, "<StereoCamera> 深度线程异常（已兜底，GPU 回退 CPU）: {}", e.what());
        m_gpu_failed = true;
    } catch (...) {
        print(MES::_war, "<StereoCamera> 深度线程未知异常（已兜底，GPU 回退 CPU）");
        m_gpu_failed = true;
    }

    // 退出前解除 GL 上下文当前绑定：上下文与线程亲和，须在本线程解绑后再由析构线程销毁。
    // done_current 本身也包 try，避免退出路径二次异常逃出线程入口。
    if (m_gpu_context) {
        try {
            auto* gl_ctx = dynamic_cast<rhi::opengl::gl_context*>(m_gpu_context.get());
            if (gl_ctx) gl_ctx->done_current();
        } catch (...) {
            print(MES::_war, "<StereoCamera> 退出时解除 GL 上下文绑定异常（已忽略）");
        }
    }
}

// ==================== 深度计算 ====================

void StereoCamera::depth_compute_once() {
    if (!m_is_initialized || m_mono_size.width <= 0 || m_mono_size.height <= 0) return;

    // [depth-timing] 打点①：帧开始（含参数快照、池缓冲取用、灰度转换、成对快照）
    const auto t_frame_start = std::chrono::steady_clock::now();

    // 每帧开始取参数快照（与 set_depth_params 互斥，本帧内参数一致）
    stereo_depth_params p;
    {
        std::lock_guard<std::mutex> lock(m_depth_params_mutex);
        p = m_depth_params;
    }

    // 深度中间缓冲（池优先，耗尽回退堆）
    pool_mat_guard left_guard, right_guard;
    left_guard.pool = right_guard.pool = m_pool.get();
    left_guard.ptr = m_pool ? m_pool->get_buffer() : nullptr;
    right_guard.ptr = m_pool ? m_pool->get_buffer() : nullptr;

    cv::Mat left_gray, right_gray;
    if (left_guard.ptr) left_gray = cv::Mat(m_mono_size.height, m_mono_size.width, CV_8UC1, left_guard.ptr);
    else left_gray.create(m_mono_size.height, m_mono_size.width, CV_8UC1);
    if (right_guard.ptr) right_gray = cv::Mat(m_mono_size.height, m_mono_size.width, CV_8UC1, right_guard.ptr);
    else right_gray.create(m_mono_size.height, m_mono_size.width, CV_8UC1);

    // 成对快照左右目并转灰度（单一锁内完成，保证左右来自同一帧）
    {
        std::lock_guard<std::mutex> lock(m_pair_mutex);
        if (m_pair.left.empty() || m_pair.right.empty() ||
            m_pair.left.size() != m_mono_size || m_pair.right.size() != m_mono_size) {
            return;
        }
        convert_to_gray(m_pair.left, left_gray);
        convert_to_gray(m_pair.right, right_gray);
    }

    // T-C2 单点极线校正：CPU/GPU 共用同一对校正 map，仅在此处 remap 一次。
    // 标定快照与 map 在同一把锁下取，保证与 set_calibration 的写入原子对应；
    // cv::Mat 浅拷贝引用计数，锁外使用期间 set_calibration 置换缓存不会悬空。
    // valid_rectify() 为 false（含默认状态）时完全跳过，不建临时缓冲、不改
    // 灰度内容，保证 C-C1 默认逐像素容差 0、零额外开销。
    cv::Mat rect_left_gray, rect_right_gray;
    {
        std::lock_guard<std::mutex> lock(m_calibration_mutex);
        const bool need_remap = m_calibration.valid_rectify() &&
                                !m_rectify_left_map_x.empty() && !m_rectify_left_map_y.empty() &&
                                !m_rectify_right_map_x.empty() && !m_rectify_right_map_y.empty() &&
                                m_rectify_left_map_x.size() == m_mono_size &&
                                m_rectify_right_map_x.size() == m_mono_size;
        if (need_remap) {
            // cv::remap 不支持原地（src != dst），用局部 Mat 作目标；未取池
            // 块，无需 pool_mat_guard，析构即释放。 remap 后把结果交给匹配。
            cv::remap(left_gray, rect_left_gray,
                      m_rectify_left_map_x, m_rectify_left_map_y, cv::INTER_LINEAR);
            cv::remap(right_gray, rect_right_gray,
                      m_rectify_right_map_x, m_rectify_right_map_y, cv::INTER_LINEAR);
        }
    }

    const cv::Mat& match_left = rect_left_gray.empty() ? left_gray : rect_left_gray;
    const cv::Mat& match_right = rect_right_gray.empty() ? right_gray : rect_right_gray;

    cv::Mat disparity;
    bool ok = false;
    static bool gpu_fallback_logged = false;  // 回退告警只打一次，避免逐帧刷屏

    // [depth-timing] 打点②：匹配前（其前是参数快照、池缓冲、灰度转换与
    // 可能的极线校正 remap 等准备开销；remap 归准备段，不新增计时字段）
    const auto t_match_start = std::chrono::steady_clock::now();
    m_depth_census_ms_last = 0.0;  // 每帧清零，避免 GPU 失败早退时沿用上一帧读数
    if (p.prefer_gpu) {
        ok = stereo_depth_gpu(p, match_left, match_right, disparity);
        if (!ok && !gpu_fallback_logged) {
            print(MES::_war, "<StereoCamera> GPU 深度计算不可用，回退 CPU SGBM");
            gpu_fallback_logged = true;
        }
    }
    if (!ok) {
        ok = stereo_depth_cpu(p, match_left, match_right, disparity);
    }
    // [depth-timing] 打点③：匹配后（GPU 或 CPU 匹配返回，含可能的回退）
    const auto t_match_end = std::chrono::steady_clock::now();

    if (ok && !disparity.empty()) {
        // 视差 → 公制米（标定有效时）：必须在写缓存之前换算，使缓存内容与
        // depth_unit() 恒一致。若改在 get_depth_image 里换算，缓存是视差而
        // depth_unit() 声明米，会产生不一致窗口期，且每次读都白算一遍。
        const stereo_calibration calib = calibration();
        if (calib.valid() && disparity.type() == CV_32FC1) {
            // Z(m) = fx * baseline_m / d。公式与无效判据（d <= 0 一律写 0.0f）都在
            // CV::disparity_to_meters 里，本循环只负责遍历：换算实现与单测共用同一
            // 份代码，公式写错会被 test_cv_realsense_camera 直接抓到。
            const float fx = calib.intrinsics.fx;
            const float baseline_m = calib.baseline_m;
            for (int y = 0; y < disparity.rows; ++y) {
                float* row = disparity.ptr<float>(y);
                for (int x = 0; x < disparity.cols; ++x) {
                    row[x] = disparity_to_meters(fx, baseline_m, row[x]);
                }
            }
        }
        // 标定无效时不动：保持视差原值（含 -1000.0f 哨兵），depth_unit() 返 disparity
        // [depth-timing] 打点④：滤波后（本轮尚无滤波，取米制换算后 / swap 前；
        // 后续任务在打点③与④之间插入视差域滤波，本字段即自然带上滤波耗时）
        const auto t_filter_end = std::chrono::steady_clock::now();

        std::lock_guard<std::mutex> lock(m_depth_mutex);
        std::swap(m_depth_image, disparity);  // 交换避免拷贝

        // ---- 单帧耗时累积：仅本线程读写，无锁 ----
        // 用 duration<double, milli> 而非 duration_cast<milliseconds>：整毫秒截断
        // 会让 5 ms 量级的滤波与 18 ms 量级的匹配失真，P95 更会被截断抹平。
        const auto to_ms = [](const std::chrono::steady_clock::duration& d) {
            return std::chrono::duration<double, std::milli>(d).count();
        };
        const double match_ms = to_ms(t_match_end - t_match_start);
        const double filter_ms = to_ms(t_filter_end - t_match_end);
        const double total_ms = to_ms(t_filter_end - t_frame_start);

        ++m_depth_frame_seq;
        // T5：census 段从 stereo_depth_gpu 回填的本帧读数取用。GPU 回退 CPU 或
        // census_enabled=false 时该值为 0；若本帧 GPU 失败早退未写，仍保持上一帧
        // 残留值——故在每次匹配调用前清零（见下方 t_match_start 处）。
        m_depth_census_ms_sum += m_depth_census_ms_last;
        m_depth_match_ms_sum += match_ms;
        m_depth_filter_ms_sum += filter_ms;
        m_depth_total_ms_sum += total_ms;

        // 每 30 帧一条：给出该窗口的均值，字段顺序固定便于日志解析
        if (m_depth_frame_seq % 30 == 0) {
            const double n = 30.0;
            print(MES::_inf, "<StereoCamera> [depth-timing] 帧={} census={:.2f}ms match={:.2f}ms 滤波={:.2f}ms 合计={:.2f}ms",
                  m_depth_frame_seq, m_depth_census_ms_sum / n, m_depth_match_ms_sum / n,
                  m_depth_filter_ms_sum / n, m_depth_total_ms_sum / n);
            m_depth_census_ms_sum = 0.0;
            m_depth_match_ms_sum = 0.0;
            m_depth_filter_ms_sum = 0.0;
            m_depth_total_ms_sum = 0.0;
        }
    }
}

bool StereoCamera::stereo_depth_cpu(const stereo_depth_params& p,
                                    const cv::Mat& left_gray, const cv::Mat& right_gray,
                                    cv::Mat& disparity) {
    if (left_gray.empty() || right_gray.empty() || left_gray.size() != right_gray.size()) {
        return false;
    }

    // 参数清洗：SGBM 要求 num_disparities > 0 且为 16 的倍数、block_size 为 >=3 的奇数、P2 > P1
    stereo_depth_params q = p;
    if (q.num_disparities <= 0) q.num_disparities = 96;
    q.num_disparities = ((q.num_disparities + 15) / 16) * 16;
    if (q.block_size < 3) q.block_size = 3;   // block=1 时块内无样本，SAD 恒 0
    if (q.block_size % 2 == 0) ++q.block_size;
    if (q.p2 <= q.p1) q.p2 = q.p1 + 1;

    cv::Ptr<cv::StereoSGBM> sgbm = cv::StereoSGBM::create(
        q.min_disparity, q.num_disparities, q.block_size,
        q.p1, q.p2,
        /*disp12MaxDiff=*/1, /*preFilterCap=*/63,
        q.uniqueness_ratio, q.speckle_window_size, q.speckle_range,
        cv::StereoSGBM::MODE_SGBM);

    cv::Mat disp16;
    sgbm->compute(left_gray, right_gray, disp16);
    if (disp16.empty()) return false;

    // 定点视差（实际值 = raw/16）转 CV_32FC1，与 GPU 路径输出格式一致
    disparity.create(left_gray.size(), CV_32FC1);
    disp16.convertTo(disparity, CV_32F, 1.0 / 16.0);

    // 无效哨兵统一：SGBM 用 minDisparity - 1 标记无效（默认 -1），与 GPU 路径与
    // 手册 3.3 的 -1000.0 口径不一致。此处就地归一，使视差模式下消费方的判据
    // > -999.f 对 CPU/GPU 两条路径同时成立。这是独立的行为修复，不是滤波的一部分。
    normalize_disparity_sentinel(disparity, q.min_disparity);
    return true;
}

bool StereoCamera::stereo_depth_gpu(const stereo_depth_params& p,
                                    const cv::Mat& left_gray, const cv::Mat& right_gray,
                                    cv::Mat& disparity) {
    if (left_gray.empty() || right_gray.empty() || left_gray.size() != right_gray.size()) {
        return false;
    }
    // 参数须满足着色器共享内存上限约束（越界直接走 CPU 回退）
    if (p.num_disparities <= 0 || p.num_disparities > 96) return false;
    if (p.block_size < 3 || p.block_size > 16) return false;
    // 两条实现分开给默认唯一性阈值（用户裁定：① SAD 用 5，⑤ Census 用 20）：
    // SAD 路径沿用 p.uniqueness_ratio（默认 5，百分比语义）；Census 路径用
    // p.census_uniqueness_ratio（默认 20，按方案 §4 的 min_cost_margin = ratio/10
    // 即 2 位 Hamming 绝对余量）。负数钳 0 = 关闭唯一性检验。
    // T5 修复：Census 侧经 census_effective_uniqueness 做兼容映射——当用户未显式
    // 设置 census 值却显式把 uniqueness_ratio 置 0（关检验）时，让 Census 侧同样
    // 拿到 0，避免真实低纹理场景被 margin=2 判歧义大面积剔除。SAD 侧口径不变。
    // 驱动预检屏蔽或 LDS 不足时，主着色器已降级 SAD；此处同步把本帧 GPU 路径
    // 切到 SAD 口径（跳过 Census 预计算、按 SAD binding 布局与唯一性语义执行），
    // 保证主着色器与 dispatch 参数一致——不静默用 SAD 着色器冒充 Census 算法。
    const bool use_census = p.census_enabled && !m_gpu_census_shader_blocked && !m_gpu_lds_census_blocked;
    const int uniqueness_ratio = use_census
        ? census_effective_uniqueness(p)
        : (p.uniqueness_ratio < 0 ? 0 : p.uniqueness_ratio);
    // 左右一致性检验诊断开关：false 时跳过第 2 段（反向）与第 3 段（combine）dispatch，
    // readback 直接取正向视差（唯一性/亚像素/散斑层照常）——真机过度剔除时逐层
    // 定位用（关闭后画面恢复即问题在一致性层）；bool 参数无需钳正校验
    const bool need_lr = p.lr_check;

    if (!ensure_gpu_pipeline(use_census)) return false;
    // Census 降级路径：LDS 不足或 Census 着色器/调度器不可用时明确回退 CPU，
    // 不静默用 SAD 着色器冒充新算法（C2 的 off 模式仍保持原路径逐像素一致）。
    if (use_census && (m_gpu_lds_census_blocked || !m_census_dispatcher)) return false;
    const int w = left_gray.cols;
    const int h = left_gray.rows;

    static bool gpu_error_logged = false;  // GPU 路径错误只打一次，避免逐帧刷屏
    try {
        // RHI 常驻纹理（GL 后端实现）：左/右灰度 r8 每帧 upload；4 张 r32f 视差图
        //（正向/反向/最终/EMA 输入）+ EMA ping-pong 两张由 shader 全覆盖写。
        // ensure_depth_textures 惰性重建：尺寸不变时直接复用成员纹理，消除原
        // 每帧 create_texture ×5 的建/销开销
        if (!ensure_depth_textures(w, h)) {
            return false;  // 创建失败已打日志（gpu_error_logged），回退 CPU
        }
        auto& left_tex = m_left_tex;
        auto& right_tex = m_right_tex;
        auto& fwd_disp_tex = m_fwd_disp_tex;
        auto& rwd_disp_tex = m_rwd_disp_tex;
        auto& final_disp_tex = m_final_disp_tex;
        left_tex->upload_data(left_gray.data);   // r8_unorm ← CV_8UC1 逐字节
        right_tex->upload_data(right_gray.data);

        // ---------- Census 预计算（仅 census_enabled=true）：左/右各一次 ----------
        // k_stereo_census_glsl binding：0=src_image(r8, readonly) / 1=census_image(rg32ui, writeonly)，
        // push=[width,height]。两次 dispatch 的产物分别写入 m_left_census_tex / m_right_census_tex；
        // 右目描述子供主匹配 binding=2 读（正向用 right_census，反向用 left_census）。
        if (use_census) {
            const auto t_census_start = std::chrono::steady_clock::now();
            const std::vector<rhi::descriptor_binding> census_bindings = {
                {0, rhi::descriptor_type::storage_image, 1, 0},
                {1, rhi::descriptor_type::storage_image, 1, 0}
            };
            // 左目 census：src=left_tex → dst=m_left_census_tex
            if (!m_census_dispatcher->create_and_bind_descriptor_set(census_bindings)) {
                if (!gpu_error_logged) {
                    print(MES::_err, "<StereoCamera> 创建 census 描述符集失败，回退 CPU SGBM");
                    gpu_error_logged = true;
                }
                return false;
            }
            m_census_dispatcher->bind_storage_image(0, &left_tex);
            m_census_dispatcher->bind_storage_image(1, &m_left_census_tex);
            m_census_dispatcher->set_push_constants({static_cast<uint32_t>(w), static_cast<uint32_t>(h)});
            auto census_result = m_census_dispatcher->dispatch_global(static_cast<uint32_t>(w),
                                                                      static_cast<uint32_t>(h));
            if (!census_result.success) {
                if (!gpu_error_logged) {
                    print(MES::_err, "<StereoCamera> 左目 census dispatch 失败: {}，回退 CPU SGBM", census_result.error_message);
                    gpu_error_logged = true;
                }
                return false;
            }
            // T4/A3：image 写可见性屏障并入 dispatcher 已投递的发射闭包——每段
            // dispatch_global 的闭包内 uav_barrier（掩码含 GL_SHADER_IMAGE_ACCESS_BARRIER_BIT）
            // 与 submit_and_wait 的 fence/glFinish 已保证下一段读到本段输出；此处不再
            // 单独发射，不新增独立投递（C4 裸调用归位）。

            // 右目 census：src=right_tex → dst=m_right_census_tex
            if (!m_census_dispatcher->create_and_bind_descriptor_set(census_bindings)) {
                if (!gpu_error_logged) {
                    print(MES::_err, "<StereoCamera> 创建 census 描述符集失败，回退 CPU SGBM");
                    gpu_error_logged = true;
                }
                return false;
            }
            m_census_dispatcher->bind_storage_image(0, &right_tex);
            m_census_dispatcher->bind_storage_image(1, &m_right_census_tex);
            m_census_dispatcher->set_push_constants({static_cast<uint32_t>(w), static_cast<uint32_t>(h)});
            census_result = m_census_dispatcher->dispatch_global(static_cast<uint32_t>(w),
                                                                 static_cast<uint32_t>(h));
            if (!census_result.success) {
                if (!gpu_error_logged) {
                    print(MES::_err, "<StereoCamera> 右目 census dispatch 失败: {}，回退 CPU SGBM", census_result.error_message);
                    gpu_error_logged = true;
                }
                return false;
            }
            // T4/A3：image 写可见性屏障并入 dispatcher 已投递的发射闭包——每段
            // dispatch_global 的闭包内 uav_barrier（掩码含 GL_SHADER_IMAGE_ACCESS_BARRIER_BIT）
            // 与 submit_and_wait 的 fence/glFinish 已保证下一段读到本段输出；此处不再
            // 单独发射，不新增独立投递（C4 裸调用归位）。
            const auto t_census_end = std::chrono::steady_clock::now();
            m_depth_census_ms_last = std::chrono::duration<double, std::milli>(t_census_end - t_census_start).count();

            // 可选诊断（默认关闭）：回读左目 Census 描述子，统计 48 位全 0 像素占比。
            // 低纹理区描述子全 0 => 任意视差聚合 Hamming 并列 => margin>0 时全判歧义，
            // 这是塌缩的代理指标。真正的「代价并列率」需在 match 着色器内统计，
            // 本轮不允许改着色器，故以零描述子率 + 有效率两条读数替代。
            if (census_diag_enabled() && m_depth_frame_seq % census_diag_every() == 0) {
                const size_t census_pixels = static_cast<size_t>(w) * h;
                std::vector<uint32_t> census_px(census_pixels * 2, 0);
                if (m_left_census_tex->readback_pixels(census_px.data(),
                        rhi::texture_format::r32g32_uint,
                        0, 0, static_cast<uint32_t>(w), static_cast<uint32_t>(h))) {
                    size_t zero_desc = 0;
                    for (size_t i = 0; i < census_pixels; ++i) {
                        if (census_px[2 * i] == 0 && census_px[2 * i + 1] == 0) ++zero_desc;
                    }
                    print(MES::_inf, "<StereoCamera> [census-diag] 帧={} 左目零描述子率={:.2f}% ({}/{}像素) margin={:.1f}位",
                          m_depth_frame_seq, 100.0 * zero_desc / census_pixels,
                          zero_desc, census_pixels, uniqueness_ratio / 10.0);
                }
            }
        }

        // 四段 dispatch（正向/反向/combine/EMA）共用的描述符集布局：
        // SAD 路径 k_stereo_depth_glsl 为 3 个 storage image（binding 0/1/2）；
        // Census 路径 k_stereo_depth_census_glsl 为 4 个（binding 0/1/2/3，
        // 2=right_census_image rg32ui / 3=disparity_image r32f，以着色器源码为准）。
        // combine/EMA 仍是 3 binding，故单独保留 sad_bindings 供这两段用。
        // dispatch 前必须 create_and_bind_descriptor_set，且每次 dispatch 后描述符集
        // 缓存被清空，故每段都要重新创建并绑定。
        const std::vector<rhi::descriptor_binding> sad_bindings = {
            {0, rhi::descriptor_type::storage_image, 1, 0},
            {1, rhi::descriptor_type::storage_image, 1, 0},
            {2, rhi::descriptor_type::storage_image, 1, 0}
        };
        std::vector<rhi::descriptor_binding> match_bindings = sad_bindings;
        if (use_census) {
            match_bindings.push_back({3, rhi::descriptor_type::storage_image, 1, 0});
        }

        // ---------- 第 1 段正向：左参考匹配（SAD 或 Census）→ fwd_disp ----------
        if (!m_depth_dispatcher->create_and_bind_descriptor_set(match_bindings)) {
            if (!gpu_error_logged) {
                print(MES::_err, "<StereoCamera> 创建描述符集失败，回退 CPU SGBM");
                gpu_error_logged = true;
            }
            return false;
        }
        // 正向绑定 SAD: {0=left, 1=right, 2=fwd_disp}；
        // Census 追加 {2=right_census, 3=fwd_disp}（覆盖同 binding 号，着色器仅 4 个 binding）
        m_depth_dispatcher->bind_storage_image(0, &left_tex);
        m_depth_dispatcher->bind_storage_image(1, &right_tex);
        if (use_census) {
            m_depth_dispatcher->bind_storage_image(2, &m_right_census_tex);
            m_depth_dispatcher->bind_storage_image(3, &fwd_disp_tex);
        } else {
            m_depth_dispatcher->bind_storage_image(2, &fwd_disp_tex);
        }

        // push_constant_1_N（GLSL 侧按 int 解读，位模式经 uint32 上传）：
        // [0]=width [1]=height [2]=block_size [3]=min_disparity [4]=max_disparity
        // [5]=uniqueness_ratio（唯一性检验阈值 %，0=关闭检验）
        m_depth_dispatcher->set_push_constants({
            static_cast<uint32_t>(w),
            static_cast<uint32_t>(h),
            static_cast<uint32_t>(p.block_size),
            static_cast<uint32_t>(p.min_disparity),
            static_cast<uint32_t>(p.min_disparity + p.num_disparities),
            static_cast<uint32_t>(uniqueness_ratio)
        });

        auto result = m_depth_dispatcher->dispatch_global(static_cast<uint32_t>(w),
                                                          static_cast<uint32_t>(h));
        if (!result.success) {
            if (!gpu_error_logged) {
                print(MES::_err, "<StereoCamera> 立体匹配 dispatch 失败: {}，回退 CPU SGBM", result.error_message);
                gpu_error_logged = true;
            }
            return false;
        }
        // image 写→读链逐段同步（项目铁律）由 dispatcher 已投递的发射闭包承担：
        // 每段 dispatch_global 内 uav_barrier + submit_and_wait 保证下一段读到本段输出；
        // 原「每段后单独 barrier」已并入闭包，不再单独发射（T4/A3）。
        // T4/A3：image 写可见性屏障并入 dispatcher 已投递的发射闭包——dispatch_global
        // 闭包内 uav_barrier（掩码含 GL_SHADER_IMAGE_ACCESS_BARRIER_BIT）与
        // submit_and_wait 的 fence/glFinish 已保证后续读回可见；此处不再单独发射，
        // 不新增独立投递（C4 裸调用归位）。

        // ---------- 第 2 段反向 + 第 3 段 combine（lr_check 诊断开关控制） ----------
        // 诊断用途：真机过度剔除（杂乱纹理场景深度图大面积无效）时逐层定位——
        // 关闭 lr_check 后仅跑正向匹配，输出仍经唯一性/亚像素/散斑层；若画面
        // 恢复大面积有效，则问题定位在左右一致性检验层（反向匹配/容差），
        // 配合 demo 热键 '3' 可运行期切换对比
        if (need_lr) {
            // ---------- 第 2 段反向：交换左右目（右参考）→ rwd_disp ----------
            // 反向视差域推导：正向遍历 d ∈ [min, max)，max = min + num。左右一致性
            // 检验要求反向视差 d' = -d（右参考），故反向搜索域取正向域的取负镜像：
            //   [min_rev, max_rev) = [-(max-1), 1 - min)，覆盖 d' ∈ [-max+1, -min]。
            // 域宽 max_rev - min_rev = num ≤ 96（上方已校验），与正向共用同一共享内存
            // 上限约束。默认参数 min=0、num=96 时反向域 [-95, 1)。
            // 共享内存边界手推（着色器视角 min_disparity=min_rev、max_disparity=max_rev，
            // 结论对任意 num ≤ 96 成立；块内遍历为 [-half, half] 闭区间，half ≤ 8）：
            // 访问线性索引
            //   idx = (ly+8+dy)*RIGHT_W + lx+8+max_rev - d + dx，
            //   其中 max_rev - d ∈ [1, num]（d 取遍 [min_rev, max_rev)）=>
            //   列向 lx+8+(max_rev-d)+dx ∈ [0+8+1-8, 15+8+num+8] = [1, 31+num] ⊆ [1, 127] < 128 OK
            //   行向 (ly+8+dy) ∈ [0, 31] < 32 OK => idx ∈ [1, 3968+127=4095] < RIGHT_SIZE=4096 OK
            // 默认参数数值复核：idx_min = 0*128 + (0+8+1-8) = 1，idx_max = 31*128 + (15+8+96+8) = 4095；
            // 正向段（max_disparity=96）窗口恰为其镜像，idx 同为 [1, 4095]。装载阶段
            // 源坐标经 clamp（边缘复制），全局内存读恒安全
            const int max_fwd = p.min_disparity + p.num_disparities;
            const int min_rev = -(max_fwd - 1);
            const int max_rev = 1 - p.min_disparity;
            if (!m_depth_dispatcher->create_and_bind_descriptor_set(match_bindings)) {
                if (!gpu_error_logged) {
                    print(MES::_err, "<StereoCamera> 创建描述符集失败，回退 CPU SGBM");
                    gpu_error_logged = true;
                }
                return false;
            }
            // 反向交换左右目：SAD {0=right, 1=left, 2=rwd_disp}；
            // Census {0=right, 1=left, 2=left_census, 3=rwd_disp}
            // —— 即把正向 0↔1、2↔3 对调，与 T4 着色器 binding 语义一致
            m_depth_dispatcher->bind_storage_image(0, &right_tex);   // 交换左右目：右图作参考
            m_depth_dispatcher->bind_storage_image(1, &left_tex);
            if (use_census) {
                m_depth_dispatcher->bind_storage_image(2, &m_left_census_tex);
                m_depth_dispatcher->bind_storage_image(3, &rwd_disp_tex);
            } else {
                m_depth_dispatcher->bind_storage_image(2, &rwd_disp_tex);
            }
            m_depth_dispatcher->set_push_constants({
                static_cast<uint32_t>(w),
                static_cast<uint32_t>(h),
                static_cast<uint32_t>(p.block_size),
                static_cast<uint32_t>(min_rev),  // 负数按补码位模式上传，着色器按 int 解读（与 min_disparity 同约定）
                static_cast<uint32_t>(max_rev),
                static_cast<uint32_t>(uniqueness_ratio)
            });
            result = m_depth_dispatcher->dispatch_global(static_cast<uint32_t>(w),
                                                         static_cast<uint32_t>(h));
            if (!result.success) {
                if (!gpu_error_logged) {
                    print(MES::_err, "<StereoCamera> 反向匹配 dispatch 失败: {}，回退 CPU SGBM", result.error_message);
                    gpu_error_logged = true;
                }
                return false;
            }
            // T4/A3：image 写可见性屏障并入 dispatcher 已投递的发射闭包——每段
            // dispatch_global 的闭包内 uav_barrier（掩码含 GL_SHADER_IMAGE_ACCESS_BARRIER_BIT）
            // 与 submit_and_wait 的 fence/glFinish 已保证下一段读到本段输出；此处不再
            // 单独发射，不新增独立投递（C4 裸调用归位）。

            // ---------- 第 3 段 combine：左右一致性检验 → final_disp ----------
            // 用独立 combine dispatcher（一个 dispatcher 只绑定一个着色器）；push 仅需
            // width/height，一致性容差等策略常量固化在着色器内（不新增公有参数）
            if (!m_combine_dispatcher->create_and_bind_descriptor_set(sad_bindings)) {
                if (!gpu_error_logged) {
                    print(MES::_err, "<StereoCamera> 创建描述符集失败，回退 CPU SGBM");
                    gpu_error_logged = true;
                }
                return false;
            }
            m_combine_dispatcher->bind_storage_image(0, &fwd_disp_tex);
            m_combine_dispatcher->bind_storage_image(1, &rwd_disp_tex);
            m_combine_dispatcher->bind_storage_image(2, &final_disp_tex);
            m_combine_dispatcher->set_push_constants({
                static_cast<uint32_t>(w),
                static_cast<uint32_t>(h)
            });
            result = m_combine_dispatcher->dispatch_global(static_cast<uint32_t>(w),
                                                           static_cast<uint32_t>(h));
            if (!result.success) {
                if (!gpu_error_logged) {
                    print(MES::_err, "<StereoCamera> 一致性检验 dispatch 失败: {}，回退 CPU SGBM", result.error_message);
                    gpu_error_logged = true;
                }
                return false;
            }
            // T4/A3：image 写可见性屏障并入 dispatcher 已投递的发射闭包——每段
            // dispatch_global 的闭包内 uav_barrier（掩码含 GL_SHADER_IMAGE_ACCESS_BARRIER_BIT）
            // 与 submit_and_wait 的 fence/glFinish 已保证下一段读到本段输出；此处不再
            // 单独发射，不新增独立投递（C4 裸调用归位）。
        }  // need_lr：关闭时反向/combine 均跳过，EMA 输入直接取正向视差
           //（第 1 段后的 image barrier 已保证 fwd_disp 就绪，无需额外同步）

        // ---------- 第 4 段 EMA：时域指数平滑 → out（下一帧历史，ping-pong 之一） ----------
        // 抑制面内逐像素视差噪点（"毛刺"）：本帧视差与上一帧历史按 α 混合，
        // 当前帧无效/无历史/大跳变（运动、遮挡边界）直接取当前帧（分支语义
        // 详见 k_stereo_ema_glsl 注释）。输入按 need_lr 分流：lr 开取一致性
        // 合成结果，关取正向视差
        auto& ema_in = need_lr ? m_final_disp_tex : m_fwd_disp_tex;
        auto& hist_tex = m_ema_flip ? m_ema_tex_b : m_ema_tex_a;
        auto& out_tex = m_ema_flip ? m_ema_tex_a : m_ema_tex_b;
        if (!m_ema_dispatcher->create_and_bind_descriptor_set(sad_bindings)) {
            if (!gpu_error_logged) {
                print(MES::_err, "<StereoCamera> 创建描述符集失败，回退 CPU SGBM");
                gpu_error_logged = true;
            }
            return false;
        }
        m_ema_dispatcher->bind_storage_image(0, &ema_in);
        m_ema_dispatcher->bind_storage_image(1, &hist_tex);
        m_ema_dispatcher->bind_storage_image(2, &out_tex);
        m_ema_dispatcher->set_push_constants({
            static_cast<uint32_t>(w),
            static_cast<uint32_t>(h)
        });
        result = m_ema_dispatcher->dispatch_global(static_cast<uint32_t>(w),
                                                   static_cast<uint32_t>(h));
        if (!result.success) {
            if (!gpu_error_logged) {
                print(MES::_err, "<StereoCamera> 时域 EMA 平滑 dispatch 失败: {}，回退 CPU SGBM", result.error_message);
                gpu_error_logged = true;
            }
            return false;
        }
        // T4/A3：image 写可见性屏障并入 dispatcher 已投递的发射闭包——dispatch_global
        // 闭包内 uav_barrier（掩码含 GL_SHADER_IMAGE_ACCESS_BARRIER_BIT）与
        // submit_and_wait 的 fence/glFinish 已保证后续读回可见；此处不再单独发射，
        // 不新增独立投递（C4 裸调用归位）。

        disparity.create(h, w, CV_32FC1);
        // 读 EMA 平滑后的视差（原三元 readback 分流删除：EMA 段已按 need_lr 汇流到 out）
        if (!out_tex->readback_pixels(disparity.data, rhi::texture_format::r32_float,
                                      0, 0, static_cast<uint32_t>(w), static_cast<uint32_t>(h))) {
            return false;
        }
        // readback 成功后才翻转历史侧：dispatch/readback 失败不翻转，历史保持
        // 上一帧有效值（避免失败帧的半成品污染下一帧的 hist 输入）
        m_ema_flip = !m_ema_flip;

        // 散斑过滤：把面积 <= speckle_window_size 的小连通区域填为无效哨兵值
        // -1000.0（与着色器 k_disp_invalid 同值，远离合法视差范围）
        // 注意：OpenCV 4.12 的 filterSpeckles 仅接受 CV_8UC1/CV_16SC1（不接受 CV_32F，
        // 直接传入会触发 CV_Assert 抛异常），故先 ×16 量化到 CV_16S 过滤再转回
        // CV_32F（亚像素精度保留 1/16，哨兵 -1000.0 ×16 = -16000 往返无损）。
        // maxDiff 与 SGBM 内部一致乘 DISP_SCALE=16（定点单位）；门槛只判
        // window > 0（SGBM 内部亦然）：range <= 0 时按 maxDiff = 0 执行过滤
        // （仅严格等值像素连通），而非跳过过滤
        if (p.speckle_window_size > 0) {
            constexpr double k_speckle_invalid_val = -1000.0;  // 与着色器哨兵同值（浮点域）
            cv::Mat disp16;
            disparity.convertTo(disp16, CV_16S, 16.0);
            cv::filterSpeckles(disp16,
                               k_speckle_invalid_val * static_cast<double>(cv::StereoMatcher::DISP_SCALE),  // 量化域 -16000
                               p.speckle_window_size,
                               static_cast<double>(p.speckle_range) * static_cast<double>(cv::StereoMatcher::DISP_SCALE));
            disp16.convertTo(disparity, CV_32F, 1.0 / 16.0);
        }

        // 可选诊断（默认关闭）：统计散斑过滤后最终视差的有效率，与上面的零描述子率
        // 并列打印，可直接对照「低纹理区宽 × margin 大 => 有效率低」的塌缩链。
        // 视差图已在 CPU 侧（readback 之后），纯遍历，不触碰 GL。
        if (census_diag_enabled() && use_census && m_depth_frame_seq % census_diag_every() == 0) {
            size_t valid = 0;
            for (int y = 0; y < h; ++y) {
                const float* row = disparity.ptr<float>(y);
                for (int x = 0; x < w; ++x) {
                    if (row[x] > -999.0f) ++valid;
                }
            }
            print(MES::_inf, "<StereoCamera> [census-diag] 帧={} 最终有效率={:.2f}% ({}/{}) margin={:.1f}位",
                  m_depth_frame_seq, 100.0 * valid / (static_cast<size_t>(w) * h),
                  valid, static_cast<size_t>(w) * h, uniqueness_ratio / 10.0);
        }
        return true;
    } catch (const std::exception& e) {
        if (!gpu_error_logged) {
            print(MES::_err, "<StereoCamera> GPU 深度计算异常: {}，回退 CPU SGBM", e.what());
            gpu_error_logged = true;
        }
        return false;
    }
}

bool StereoCamera::ensure_depth_textures(int w, int h) {
    const uint32_t uw = static_cast<uint32_t>(w);
    const uint32_t uh = static_cast<uint32_t>(h);

    // 快路径：9 张齐全且尺寸匹配 → 直接复用（尺寸不变时每帧零 create_texture，
    // 消除原每帧建/销 5 张纹理的 GL 对象开销）
    if (m_left_tex && m_right_tex && m_left_census_tex && m_right_census_tex &&
        m_fwd_disp_tex && m_rwd_disp_tex &&
        m_final_disp_tex && m_ema_tex_a && m_ema_tex_b &&
        m_gpu_tex_w == uw && m_gpu_tex_h == uh) {
        return true;
    }

    static bool tex_error_logged = false;  // 纹理创建失败只打一次，避免逐帧刷屏

    // 任一缺失或尺寸不符 → 整批重建（避免新旧尺寸混用导致读写越界）；
    // 先清尺寸缓存：重建失败时保持 0，下一帧必然重入本分支
    m_left_tex.reset();
    m_right_tex.reset();
    m_left_census_tex.reset();
    m_right_census_tex.reset();
    m_fwd_disp_tex.reset();
    m_rwd_disp_tex.reset();
    m_final_disp_tex.reset();
    m_ema_tex_a.reset();
    m_ema_tex_b.reset();
    m_gpu_tex_w = 0;
    m_gpu_tex_h = 0;

    const rhi::extents3d ext{uw, uh, 1};
    m_left_tex = m_depth_dispatcher->create_texture(
        rhi::texture_type::texture_2d, rhi::texture_format::r8_unorm,
        ext, 1, 1, rhi::texture_usage::storage);
    m_right_tex = m_depth_dispatcher->create_texture(
        rhi::texture_type::texture_2d, rhi::texture_format::r8_unorm,
        ext, 1, 1, rhi::texture_usage::storage);
    // 两张 Census 描述子图：rg32ui（r32g32_uint，T2 已补三后端映射），整数格式强制
    // NEAREST；census_enabled=false 时也创建（保持 9 张快路径条件简单、避免开关切换
    // 触发整批重建），只是不 dispatch 不读取。
    m_left_census_tex = m_depth_dispatcher->create_texture(
        rhi::texture_type::texture_2d, rhi::texture_format::r32g32_uint,
        ext, 1, 1, rhi::texture_usage::storage);
    m_right_census_tex = m_depth_dispatcher->create_texture(
        rhi::texture_type::texture_2d, rhi::texture_format::r32g32_uint,
        ext, 1, 1, rhi::texture_usage::storage);
    m_fwd_disp_tex = m_depth_dispatcher->create_texture(
        rhi::texture_type::texture_2d, rhi::texture_format::r32_float,
        ext, 1, 1, rhi::texture_usage::storage);
    m_rwd_disp_tex = m_depth_dispatcher->create_texture(
        rhi::texture_type::texture_2d, rhi::texture_format::r32_float,
        ext, 1, 1, rhi::texture_usage::storage);
    m_final_disp_tex = m_depth_dispatcher->create_texture(
        rhi::texture_type::texture_2d, rhi::texture_format::r32_float,
        ext, 1, 1, rhi::texture_usage::storage);
    m_ema_tex_a = m_depth_dispatcher->create_texture(
        rhi::texture_type::texture_2d, rhi::texture_format::r32_float,
        ext, 1, 1, rhi::texture_usage::storage);
    m_ema_tex_b = m_depth_dispatcher->create_texture(
        rhi::texture_type::texture_2d, rhi::texture_format::r32_float,
        ext, 1, 1, rhi::texture_usage::storage);

    if (m_ema_tex_a && m_ema_tex_b) {
        // EMA 历史初始化为无效哨兵：首帧/重建后 hist 判无效分支自然取 cur，
        // 无需额外首帧标志
        std::vector<float> invalid(static_cast<size_t>(uw) * uh, -1000.f);
        m_ema_tex_a->upload_data(invalid.data());
        m_ema_tex_b->upload_data(invalid.data());
    }

    // 9 张全部创建成功才算成功，任一失败回退 CPU（下次调用因尺寸缓存为 0 重试）
    if (!m_left_tex || !m_right_tex || !m_left_census_tex || !m_right_census_tex ||
        !m_fwd_disp_tex || !m_rwd_disp_tex ||
        !m_final_disp_tex || !m_ema_tex_a || !m_ema_tex_b) {
        if (!tex_error_logged) {
            print(MES::_err, "<StereoCamera> 创建 RHI 纹理失败，回退 CPU SGBM");
            tex_error_logged = true;
        }
        return false;
    }
    m_gpu_tex_w = uw;
    m_gpu_tex_h = uh;
    return true;
}

bool StereoCamera::ensure_gpu_pipeline(bool census_enabled) {
    // GL 上下文与创建线程亲和：管线只允许在专用深度线程上创建与使用
    if (std::this_thread::get_id() != m_depth_thread_id) return false;
    if (m_gpu_failed) return false;  // 已判定不可用，避免每帧重试

    // 运行期 census_enabled 切换：管线已就绪时只重编译主着色器，不重建上下文/纹理。
    // LDS 不足时 Census 模式不可编译，交给 stereo_depth_gpu 走 CPU 回退。
    if (m_gpu_ready) {
        // 与首次建管线同口径：驱动预检/LDS 屏蔽时有效主着色器恒为 SAD，
        // 用有效值比较避免"用户开关 true 但实际 SAD"时每帧误入重编译路径。
        const bool effective_census = census_enabled && !m_gpu_lds_census_blocked && !m_gpu_census_shader_blocked;
        if (m_gpu_census_shader_active == effective_census) return true;
        // 运行期切换主着色器同样可能抛 rhi_error（gl_shader 编译/链接失败），
        // 也必须包 try/catch，否则异常从本函数逃出后由深度线程入口触发 terminate。
        try {
            // LDS 判定在首次建管线时已算好，这里直接复用；同设备不会变。
            const bool main_census = census_enabled && !m_gpu_lds_census_blocked && !m_gpu_census_shader_blocked;
            rhi::compute_shader_config config;
            config.shader_source = main_census
                ? CV::gpu::shaders::k_stereo_depth_census_glsl
                : CV::gpu::shaders::k_stereo_depth_glsl;
            config.local_size_x = 16;
            config.local_size_y = 16;
            config.name = main_census ? "stereo_depth_census" : "stereo_depth";
            if (!m_depth_dispatcher->set_shader(config)) {
                print(MES::_war, "<StereoCamera> 切换主着色器失败（census_enabled={}），深度计算回退 CPU SGBM",
                      census_enabled);
                m_gpu_failed = true;
                return false;
            }
            m_gpu_census_shader_active = main_census;
            print(MES::_inf, "<StereoCamera> [GPU] 主着色器已切换为 {}（census_enabled={}）",
                  main_census ? "Census+Hamming" : "SAD", census_enabled);
            return true;
        } catch (const std::exception& e) {
            print(MES::_war, "<StereoCamera> 切换主着色器异常（已兜底，回退 CPU）: {}", e.what());
            m_gpu_failed = true;
            return false;
        } catch (...) {
            print(MES::_war, "<StereoCamera> 切换主着色器未知异常（已兜底，回退 CPU）");
            m_gpu_failed = true;
            return false;
        }
    }

    // T5：LDS 容量检查（Census 7×7 描述子 + 5×5 代价聚合窗实测共享内存 23680 B；
    // 3×3 聚合窗时为 21536 B，方案原设计 25888 B 是未做聚合前的口径）。只满足
    // GL 4.3 规范下限 16384 B 的实现无法编译该着色器（C5041）；低于 16384 B 连
    // 降级路径也无保证。此处只做能力判定与确定性降级：>=23680 正常走 Census；
    // [16384,23680) 记待办并让 Census 路径 CPU 回退（SSBO 版降级着色器 T8 前
    // 提供）；<16384 直接禁用 Census 并打日志。
    // SAD 路径不受影响（其共享内存 20480 B，同样需要 >=20480 才能跑）。
    // 判定结果在 device 就绪后填充，见步2.5。

    if (!rhi::backend_registry::instance().is_backend_registered(rhi::backend_type::opengl)) {
        print(MES::_war, "<StereoCamera> OpenGL 后端未注册，深度计算使用 CPU SGBM");
        m_gpu_failed = true;
        return false;
    }

    // R2 真机崩溃修复：六步创建链中 rhi 内部会抛异常——gl_shader 构造函数在着色器
    // 编译/链接失败时 throw rhi_error（gl_shader.h，rhi_error 继承 std::runtime_error），
    // 而 set_shader / 本函数 / 深度线程入口此前均无捕获，异常从 std::thread 入口逃逸
    // 即 std::terminate 崩进程（真机二轮崩溃窗口"上下文初始化成功之后、管线就绪之前"
    // 与此完全吻合）。现整体捕获转成"置失败标记 + 回退 CPU"，并维护步号 + 每步 inf
    // 进度日志：下次真机异常可按步号与异常文本精确定位崩溃步。
    // 统一清理：各步失败与异常路径都走 shutdown_gpu_pipeline_safe（对各成员空指针安全，且吞掉清理时的二次异常）。
    const auto gpu_start = std::chrono::steady_clock::now();
    const char* step = "创建/初始化 OpenGL 上下文";  // 当前步描述（异常日志定位崩溃步用）
    try {
        // 优先 opengl 后端：context → device → compute dispatcher → 立体匹配管线
        // （本函数仅在深度线程内被调用，context 在该线程创建并 makeContextCurrent）
        m_gpu_context = rhi::create_context(rhi::backend_type::opengl);
        if (!m_gpu_context) {
            print(MES::_war, "<StereoCamera> 创建 OpenGL 上下文失败，深度计算使用 CPU SGBM");
            m_gpu_failed = true;
            return false;
        }
        if (!m_gpu_context->initialize()) {
            print(MES::_war, "<StereoCamera> OpenGL 上下文初始化失败，深度计算使用 CPU SGBM");
            shutdown_gpu_pipeline_safe();
            m_gpu_failed = true;
            return false;
        }
        print(MES::_inf, "<StereoCamera> [GPU] 步1/6 上下文初始化成功 {} ms", elapsed_ms(gpu_start));

        step = "获取 OpenGL 设备";
        m_gpu_device = m_gpu_context->get_device();
        if (!m_gpu_device) {
            print(MES::_war, "<StereoCamera> 获取 OpenGL 设备失败，深度计算使用 CPU SGBM");
            shutdown_gpu_pipeline_safe();
            m_gpu_failed = true;
            return false;
        }
        print(MES::_inf, "<StereoCamera> [GPU] 步2/6 获取设备成功 {} ms", elapsed_ms(gpu_start));

        // 步2.5/7：LDS 降级判定（T1 已给 device_info 通道；查询失败/上报 0 时按
        // 真机保守值 32768 兜底，不误伤正常设备）。23680 是 T4/T5 实测 Census
        // 7×7 描述子 + 5×5 聚合窗着色器编译后实际占用（s_left_raw 1024 +
        // s_right_raw 4096 + s_right_census 2320 x 8 = 18560）。
        constexpr uint32_t k_census_lds_bytes = 23680;
        constexpr uint32_t k_gl_min_lds_bytes = 16384;
        const rhi::device_info dev_info = m_gpu_device->get_device_info();
        const uint32_t lds_bytes = dev_info.max_compute_shared_memory_size;
        m_gpu_lds_census_blocked = (lds_bytes != 0 && lds_bytes < k_census_lds_bytes);
        if (m_gpu_lds_census_blocked) {
            if (lds_bytes < k_gl_min_lds_bytes) {
                print(MES::_war, "<StereoCamera> [GPU] LDS={}B < GL 4.3 下限 {}B，Census 路径不可编译，将回退 CPU",
                      lds_bytes, k_gl_min_lds_bytes);
            } else {
                print(MES::_war, "<StereoCamera> [GPU] LDS={}B < Census 5×5 聚合实测 {}B，降级着色器未就绪（T8 前待办），Census 路径将回退 CPU",
                      lds_bytes, k_census_lds_bytes);
            }
        } else {
            print(MES::_inf, "<StereoCamera> [GPU] 步2.5/7 LDS 查询={}B（Census 需求 {}B，{}）",
                  lds_bytes == 0 ? 32768u : lds_bytes, k_census_lds_bytes,
                  lds_bytes == 0 ? "按保守值判定可编译" : "满足");
        }

        // 崩溃健壮性：AMD Radeon(TM) 610M（atio6axx 驱动）上编译 Census 主匹配着色器
        // k_stereo_depth_census_glsl 会触发 ucrtbase 0xC0000409 直接 abort（进程级，
        // 无法被 try/catch 捕获——真机 A/B 实证：步4强制 SAD 则管线就绪，首次深度计算
        // 重试编译 Census 即终止）。此处按 device_name 预检并永久标记屏蔽 Census 主着色器，
        // 改走已验证可编译的 SAD 主着色器；LDS 充足也不再尝试，避免 abort 复发。
        // 其他设备（如 NVIDIA 独显）不受影响，仍按 census_enabled 正常走 Census。
        m_gpu_census_shader_blocked = false;
        if (!dev_info.device_name.empty()) {
            const std::string& dn = dev_info.device_name;
            if (dn.find("Radeon(TM) 610M") != std::string::npos ||
                dn.find("Radeon 610M") != std::string::npos) {
                m_gpu_census_shader_blocked = true;
                print(MES::_war, "<StereoCamera> [GPU] 设备 {} 上 Census 主着色器编译会触发驱动 abort，永久降级 SAD（LDS={}B）",
                      dn, lds_bytes);
            }
        }

        step = "初始化主计算调度器";
        m_depth_dispatcher = std::make_unique<rhi::compute_shader_dispatcher>();
        if (!m_depth_dispatcher->initialize(m_gpu_device)) {
            print(MES::_war, "<StereoCamera> 初始化计算调度器失败，深度计算使用 CPU SGBM");
            shutdown_gpu_pipeline_safe();
            m_gpu_failed = true;
            return false;
        }
        print(MES::_inf, "<StereoCamera> [GPU] 步3/6 主调度器初始化成功 {} ms", elapsed_ms(gpu_start));

        step = "编译主着色器（stereo_depth 或 stereo_depth_census）";
        rhi::compute_shader_config config;
        // 用户裁定：census_enabled=false 必须逐字节回退原 SAD 着色器行为；
        // true 且 LDS 满足 23680 B 且驱动未被预检屏蔽时才编译 Census+Hamming 版。
        const bool main_census = census_enabled && !m_gpu_lds_census_blocked && !m_gpu_census_shader_blocked;
        config.shader_source = main_census
            ? CV::gpu::shaders::k_stereo_depth_census_glsl
            : CV::gpu::shaders::k_stereo_depth_glsl;
        config.local_size_x = 16;
        config.local_size_y = 16;
        config.name = main_census ? "stereo_depth_census" : "stereo_depth";
        if (!m_depth_dispatcher->set_shader(config)) {
            print(MES::_war, "<StereoCamera> 编译立体匹配着色器失败，深度计算使用 CPU SGBM");
            shutdown_gpu_pipeline_safe();
            m_gpu_failed = true;
            return false;
        }
        m_gpu_census_shader_active = main_census;
        print(MES::_inf, "<StereoCamera> [GPU] 步4/6 主着色器编译成功（{}） {} ms",
              main_census ? "Census+Hamming" : "SAD", elapsed_ms(gpu_start));

        // combine 调度器（R2.2 左右一致性检验 pass）：一个 dispatcher 只绑定一个着色器，
        // 正/反匹配与一致性合成需要两个着色器，故在同一 device 上建第二个 dispatcher。
        // （排查结论：compute_shader_dispatcher 为纯实例状态，initialize/set_shader 无
        // 静态/单例冲突，同 device 双实例安全，无需改单 dispatcher 交替方案。）
        step = "初始化 combine 调度器";
        m_combine_dispatcher = std::make_unique<rhi::compute_shader_dispatcher>();
        if (!m_combine_dispatcher->initialize(m_gpu_device)) {
            print(MES::_war, "<StereoCamera> 初始化一致性检验调度器失败，深度计算使用 CPU SGBM");
            shutdown_gpu_pipeline_safe();
            m_gpu_failed = true;
            return false;
        }

        step = "编译 combine 着色器（stereo_depth_combine）";
        rhi::compute_shader_config combine_config;
        combine_config.shader_source = CV::gpu::shaders::k_stereo_combine_glsl;
        combine_config.local_size_x = 16;
        combine_config.local_size_y = 16;
        combine_config.name = "stereo_depth_combine";
        if (!m_combine_dispatcher->set_shader(combine_config)) {
            print(MES::_war, "<StereoCamera> 编译一致性检验着色器失败，深度计算使用 CPU SGBM");
            shutdown_gpu_pipeline_safe();
            m_gpu_failed = true;
            return false;
        }
        print(MES::_inf, "<StereoCamera> [GPU] 步5/6 combine 调度器+着色器就绪 {} ms", elapsed_ms(gpu_start));

        // EMA 调度器（时域指数平滑 pass）：第三个着色器需要独立 dispatcher
        //（一个 dispatcher 只绑一个着色器），失败清理模式与 combine 完全一致
        step = "初始化 EMA 调度器";
        m_ema_dispatcher = std::make_unique<rhi::compute_shader_dispatcher>();
        if (!m_ema_dispatcher->initialize(m_gpu_device)) {
            print(MES::_war, "<StereoCamera> 初始化时域平滑调度器失败，深度计算使用 CPU SGBM");
            shutdown_gpu_pipeline_safe();
            m_gpu_failed = true;
            return false;
        }

        step = "编译 EMA 着色器（stereo_depth_ema）";
        rhi::compute_shader_config ema_config;
        ema_config.shader_source = CV::gpu::shaders::k_stereo_ema_glsl;
        ema_config.local_size_x = 16;
        ema_config.local_size_y = 16;
        ema_config.name = "stereo_depth_ema";
        if (!m_ema_dispatcher->set_shader(ema_config)) {
            print(MES::_war, "<StereoCamera> 编译时域平滑着色器失败，深度计算使用 CPU SGBM");
            shutdown_gpu_pipeline_safe();
            m_gpu_failed = true;
            return false;
        }
        print(MES::_inf, "<StereoCamera> [GPU] 步6/6 EMA 调度器+着色器就绪 {} ms", elapsed_ms(gpu_start));

        // 步7/7：Census 预计算调度器（census_enabled=true 且 LDS 允许时启用；
        // 编译失败不整个管线失败，Census 路径在 stereo_depth_gpu 内以空 dispatcher
        // 判定回退 CPU，SAD 路径照常可用——保证 off 模式行为不被新段波及）。
        if (m_gpu_lds_census_blocked) {
            print(MES::_inf, "<StereoCamera> [GPU] 步7/7 LDS 不足，跳过 Census 调度器创建 {} ms", elapsed_ms(gpu_start));
        } else {
            step = "初始化 Census 预计算调度器";
            m_census_dispatcher = std::make_unique<rhi::compute_shader_dispatcher>();
            if (!m_census_dispatcher->initialize(m_gpu_device)) {
                print(MES::_war, "<StereoCamera> 初始化 Census 调度器失败，Census 路径将回退 CPU（SAD 路径不受影响）");
                m_census_dispatcher.reset();
            } else {
                step = "编译 Census 着色器（stereo_census）";
                rhi::compute_shader_config census_config;
                census_config.shader_source = CV::gpu::shaders::k_stereo_census_glsl;
                census_config.local_size_x = 16;
                census_config.local_size_y = 16;
                census_config.name = "stereo_census";
                if (!m_census_dispatcher->set_shader(census_config)) {
                    print(MES::_war, "<StereoCamera> 编译 Census 着色器失败，Census 路径将回退 CPU（SAD 路径不受影响）");
                    m_census_dispatcher.reset();
                } else {
                    print(MES::_inf, "<StereoCamera> [GPU] 步7/7 Census 调度器+着色器就绪 {} ms", elapsed_ms(gpu_start));
                }
            }
        }

        m_gpu_ready = true;
        print(MES::_inf, "<StereoCamera> RHI OpenGL 深度计算管线就绪");
        return true;
    } catch (const std::exception& e) {
        // rhi 内部异常（gl_shader 编译/链接失败等）转确定性降级：清理 + 置失败标记，
        // 不再让异常逃出深度线程（此前会 std::terminate 崩进程）
        print(MES::_err, "<StereoCamera> GPU 管线创建异常（步: {}）: {}，深度计算回退 CPU SGBM",
              step, e.what());
        shutdown_gpu_pipeline_safe();
        m_gpu_failed = true;
        return false;
    } catch (...) {
        print(MES::_err, "<StereoCamera> GPU 管线创建未知异常（步: {}），深度计算回退 CPU SGBM", step);
        shutdown_gpu_pipeline_safe();
        m_gpu_failed = true;
        return false;
    }
}

// ==================== 停止与资源释放 ====================

void StereoCamera::shutdown_depth_compute() {
    // stop() 返回后采集循环已退出、不再有新投递；单次深度计算有界必然结束，
    // 故置退出标志后无限等待 join（无超时路径），防止析构后线程访问悬空 this（UAF）
    {
        std::lock_guard<std::mutex> lock(m_depth_wake_mutex);
        m_depth_quit = true;
    }
    m_depth_wake_cv.notify_all();
    if (m_depth_thread.joinable()) {
        m_depth_thread.join();
    }
}

void StereoCamera::shutdown_gpu_pipeline() {
    m_gpu_ready = false;
    m_depth_dispatcher.reset();
    m_combine_dispatcher.reset();  // R2.2 一致性检验调度器随主调度器一并释放
    m_ema_dispatcher.reset();      // EMA 时域平滑调度器一并释放
    m_census_dispatcher.reset();   // T5 Census 预计算调度器一并释放
    // 常驻深度纹理随管线销毁：尺寸缓存清零，下次进入 stereo_depth_gpu 必然
    // 重入 ensure_depth_textures 整批重建（避免拿到已销毁的陈旧纹理）
    m_left_tex.reset();
    m_right_tex.reset();
    m_left_census_tex.reset();     // T5 两张 Census 描述子图一并释放
    m_right_census_tex.reset();
    m_fwd_disp_tex.reset();
    m_rwd_disp_tex.reset();
    m_final_disp_tex.reset();
    m_ema_tex_a.reset();
    m_ema_tex_b.reset();
    m_gpu_tex_w = 0;
    m_gpu_tex_h = 0;
    m_gpu_census_shader_active = false;
    m_gpu_lds_census_blocked = false;
    m_gpu_device.reset();
    m_gpu_context.reset();  // 上下文析构时自行释放 GL 资源（深度线程退出前已解除当前绑定）
}

void StereoCamera::shutdown_gpu_pipeline_safe() {
    // 异常清理路径专用：GL 资源析构若再抛异常，会覆盖原异常或在栈展开时触发
    // std::terminate。这里吞掉一切二次异常，保证清理失败也不逃出调用者。
    try {
        shutdown_gpu_pipeline();
    } catch (const std::exception& e) {
        print(MES::_war, "<StereoCamera> 释放 GPU 管线异常（已忽略）: {}", e.what());
    } catch (...) {
        print(MES::_war, "<StereoCamera> 释放 GPU 管线未知异常（已忽略）");
    }
}

} // namespace CV
