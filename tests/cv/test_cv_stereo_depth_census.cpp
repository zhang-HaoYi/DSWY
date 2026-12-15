// test_cv_stereo_depth_census.cpp
// Census + Hamming 主匹配着色器的单元测试（T4）。
//
// 覆盖四件事：
//   1) C2/C9 字节级护栏：k_stereo_depth_glsl（SAD 回退路径）与 combine/EMA 两段
//      必须与 T4 动手前逐字节相同，用 FNV-1a 64 位指纹钉死，任何人改动一个字节
//      都会让用例失败。
//   2) 语义正确性：合成视差图已知答案，|d_out - d_true| < 0.5。
//   3) 实现正确性：CPU 参考实现与 GPU 逐像素对拍（C10 要求），用来抓瓦片光圈、
//      字节打包、锚点下标这类"算错一位就整体平移"的错误。
//   4) 结构护栏：反向 pass 锚点一致性（全无效率 < 90%）、唯一性绝对余量口径、
//      域宽 1 的退化路径、亚像素确实产生非整数偏移。
//
// 头顺序约束：glew_init.h 必须先于其它 GL 头，且它自身使用 std::string 却不引入
// <string>，故标准头必须先行。

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "rhi/opengl/glew_init.h"    // GLEW 先于其它 GL 头
#include "rhi/opengl/gl_device.h"    // gl_context / gl_device / gl_texture
#include "rhi/opengl/gl_bind_state.h"

#include "rhi/compute_shader.h"      // compute_shader_dispatcher / compute_shader_config
#include "rhi/descriptor_set.h"      // descriptor_binding / descriptor_type

#include "CV/gpu/shaders/stereo_depth_shader.h"   // 四个着色器源码常量

#include "debug/test.hpp"

using namespace rhi;
using namespace rhi::opengl;

namespace {

    // ==========================================================================
    // 与着色器内同名常量必须逐字一致的口径常量
    // ==========================================================================

    constexpr int k_census_window = 7;
    constexpr int k_census_radius = 3;
    constexpr int k_center_raw_index = k_census_radius * k_census_window + k_census_radius;
    constexpr int k_census_bits = k_census_window * k_census_window - 1;
    // 代价聚合窗：与着色器 k_census_half / k_census_agg 一致（固定 5x5，
    // 不跟随 block_size——单像素 Hamming 信噪比不足，必须空间聚合）。
    // T5 修复轮方向 B（用户 2026-12-10 裁定）：由 3x3 提到 5x5，根治真实低纹理
    // 场景下代价面空间连贯性不足、LR 后残留碎片化孤立点被 filterSpeckles 清空的
    // 问题。本 CPU 参考实现是「与当前着色器同式的参考模型」，不是历史常量快照，
    // 故聚合窗尺寸随着色器同步演进；判据方向、位序、严格大于语义、锚点公式与
    // 亚像素段一律不变。
    constexpr int k_census_half = 2;
    constexpr int k_census_agg = 2 * k_census_half + 1;
    // 无效视差哨兵：与着色器 k_disp_invalid 一致
    constexpr float k_disp_invalid = -1000.0f;

    // 真空跑计数：无可用 GL 上下文时夹具用例提前返回，框架仍记 PASSED，
    // 但那些 PASSED 不构成覆盖，故累积计数并在 main 末尾自描述。
    // 夹具用例总数（需要 GL 上下文的那三个），无 GL 时它们会真空跑
    constexpr int k_vacuous_case_total = 3;
    int g_vacuous_case_count = 0;

    // ==========================================================================
    // FNV-1a 64 位指纹：用来钉死"本轮不该改"的着色器源码
    // ==========================================================================

    // FNV-1a 64：偏移基 0xCBF29CE484222325，质数 0x100000001B3。
    // 这两个常数必须逐位准确，写错任意一位指纹就整体失效而用例仍会"通过"，
    // 故本函数另有已知向量自检用例。
    uint64_t fnv1a64(const char* text) {
        uint64_t hash_v = 14695981039346656037ull;  // FNV 偏移基
        for (const unsigned char* p = reinterpret_cast<const unsigned char*>(text); *p != 0; ++p) {
            hash_v ^= static_cast<uint64_t>(*p);
            hash_v *= 1099511628211ull;             // FNV 质数
        }
        return hash_v;
    }

    // 本轮实测值（T4 落地后工作区字节，由独立脚本对同一字符串计算后填入）。
    // k_stereo_depth_glsl 相对 HEAD 只改了注释（:276 附近的性能说明），着色器
    // 语句零改动，故 census_enabled=false 的回退行为与 HEAD 一致。
    constexpr uint64_t k_fingerprint_stereo_depth_glsl = 0x2A5F7816773CA754ull;
    constexpr uint64_t k_fingerprint_stereo_combine_glsl = 0x564582572153EA7Cull;
    constexpr uint64_t k_fingerprint_stereo_ema_glsl = 0x693E552AD5126BE7ull;

    // ==========================================================================
    // CPU 参考实现：与 k_stereo_depth_census_glsl 逐句对应
    // ==========================================================================

    struct census_bits {
        uint32_t lo = 0u;
        uint32_t hi = 0u;
    };

    int clamp_int(int value, int low, int high) {
        return value < low ? low : (value > high ? high : value);
    }

    // 取灰度原值，坐标越界按边缘复制（与着色器装载阶段的 clamp 一致）
    int gray_at(const std::vector<uint8_t>& gray, int width, int height, int x, int y) {
        const int cx = clamp_int(x, 0, width - 1);
        const int cy = clamp_int(y, 0, height - 1);
        return static_cast<int>(gray[static_cast<size_t>(cy) * width + cx]);
    }

    // 7x7 去中心 48 位描述子，位序与 k_stereo_census_glsl 逐位一致
    census_bits census_of(const std::vector<uint8_t>& gray, int width, int height, int x, int y) {
        census_bits bits;
        const int center_v = gray_at(gray, width, height, x, y);
        for (int dy = -k_census_radius; dy <= k_census_radius; ++dy) {
            for (int dx = -k_census_radius; dx <= k_census_radius; ++dx) {
                const int raw_index = (dy + k_census_radius) * k_census_window + (dx + k_census_radius);
                if (raw_index == k_center_raw_index) {
                    continue;
                }
                const int nb_v = gray_at(gray, width, height, x + dx, y + dy);
                if (nb_v > center_v) {  // 严格大于：相等取 0
                    const int bit = (raw_index < k_center_raw_index) ? raw_index : (raw_index - 1);
                    if (bit < 32) {
                        bits.lo |= (1u << static_cast<uint32_t>(bit));
                    } else {
                        bits.hi |= (1u << static_cast<uint32_t>(bit - 32));
                    }
                }
            }
        }
        return bits;
    }

    int hamming_bits(census_bits a, census_bits b) {
        const uint32_t diff_lo = a.lo ^ b.lo;
        const uint32_t diff_hi = a.hi ^ b.hi;
        int count = 0;
        for (int b_idx = 0; b_idx < 32; ++b_idx) {
            if ((diff_lo & (1u << b_idx)) != 0u) {
                ++count;
            }
            if ((diff_hi & (1u << b_idx)) != 0u) {
                ++count;
            }
        }
        return count;
    }

    // 视差 d 处的聚合代价：左目 3x3 窗内每个像素的 Census 描述子与右目对应
    // 描述子逐一异或求和。与着色器的 census_cost 同式：右目坐标同样按瓦片
    // 装载时的 clamp 语义钳到图像内，左目描述子由 census_of 自行钳边。
    float census_cost_at(const std::vector<uint8_t>& left_gray,
                         const std::vector<census_bits>& right_census,
                         int width, int height, int x, int y, int d) {
        float sum_v = 0.0f;
        for (int by = -k_census_half; by <= k_census_half; ++by) {
            const int ry = clamp_int(y + by, 0, height - 1);
            for (int bx = -k_census_half; bx <= k_census_half; ++bx) {
                const census_bits lc = census_of(left_gray, width, height, x + bx, y + by);
                const int rx = clamp_int(x + bx - d, 0, width - 1);
                const census_bits rc = right_census[static_cast<size_t>(ry) * width + rx];
                sum_v += static_cast<float>(hamming_bits(lc, rc));
            }
        }
        return sum_v;
    }

    // 单视差 raw SAD（整块遍历，与着色器亚像素段同式）
    float sad_at(const std::vector<uint8_t>& left_gray,
                 const std::vector<uint8_t>& right_gray,
                 int width, int height, int x, int y, int d, int half_block) {
        float sum_v = 0.0f;
        for (int dy = -half_block; dy <= half_block; ++dy) {
            for (int dx = -half_block; dx <= half_block; ++dx) {
                const int l_v = gray_at(left_gray, width, height, x + dx, y + dy);
                const int r_v = gray_at(right_gray, width, height, x - d + dx, y + dy);
                sum_v += static_cast<float>(l_v > r_v ? l_v - r_v : r_v - l_v);
            }
        }
        return sum_v;
    }

    // 平滑值：域两端是半窗，内部是三点 [0.25, 0.5, 0.25]
    float smooth_at(const std::vector<uint8_t>& left_gray,
                    const std::vector<census_bits>& right_census,
                    int width, int height, int x, int y,
                    int d, int min_disparity, int max_disparity) {
        const float h_c = census_cost_at(left_gray, right_census, width, height, x, y, d);
        if (d == min_disparity) {
            const float h_n = census_cost_at(left_gray, right_census, width, height, x, y, d + 1);
            return 0.75f * h_c + 0.25f * h_n;
        }
        if (d == max_disparity - 1) {
            const float h_p = census_cost_at(left_gray, right_census, width, height, x, y, d - 1);
            return 0.25f * h_p + 0.75f * h_c;
        }
        const float h_p = census_cost_at(left_gray, right_census, width, height, x, y, d - 1);
        const float h_n = census_cost_at(left_gray, right_census, width, height, x, y, d + 1);
        return 0.25f * h_p + 0.5f * h_c + 0.25f * h_n;
    }

    // 完整 CPU 参考匹配：返回视差值，无效返回哨兵
    float cpu_match_pixel(const std::vector<uint8_t>& left_gray,
                          const std::vector<uint8_t>& right_gray,
                          const std::vector<census_bits>& right_census,
                          int width, int height, int x, int y,
                          int min_disparity, int max_disparity,
                          int block_size, int uniqueness_ratio) {
        const int disp_range = max_disparity - min_disparity;
        if (disp_range <= 0) {
            return k_disp_invalid;
        }
        const int half_block = block_size / 2;

        // Pass A：升序遍历，严格小于才替换（并列取更小视差，与着色器一致）
        float best_sm = 0.0f;
        int best_d = min_disparity;
        if (disp_range == 1) {
            best_d = min_disparity;
            best_sm = census_cost_at(left_gray, right_census, width, height, x, y, min_disparity);
        } else {
            best_sm = smooth_at(left_gray, right_census, width, height, x, y,
                                min_disparity, min_disparity, max_disparity);
            best_d = min_disparity;
            for (int d = min_disparity + 1; d <= max_disparity - 1; ++d) {
                const float cand = smooth_at(left_gray, right_census, width, height, x, y,
                                             d, min_disparity, max_disparity);
                if (cand < best_sm) {
                    best_sm = cand;
                    best_d = d;
                }
            }
        }

        // Pass B：排除 |d - best_d| <= 1 后的最小平滑值
        float second_sm = 1e30f;
        if (uniqueness_ratio > 0 && disp_range >= 2) {
            for (int d = min_disparity; d <= max_disparity - 1; ++d) {
                if (std::abs(d - best_d) <= 1) {
                    continue;
                }
                const float cand = smooth_at(left_gray, right_census, width, height, x, y,
                                             d, min_disparity, max_disparity);
                if (cand < second_sm) {
                    second_sm = cand;
                }
            }
        }

        // 唯一性：绝对余量口径
        bool valid = true;
        if (uniqueness_ratio > 0 &&
            second_sm < best_sm + static_cast<float>(uniqueness_ratio) / 10.0f) {
            valid = false;
        }
        if (!valid) {
            return k_disp_invalid;
        }

        // 亚像素：SAD 域三点二次曲线顶点
        float delta = 0.0f;
        if (best_d > min_disparity && best_d < max_disparity - 1) {
            const float sad_c = sad_at(left_gray, right_gray, width, height, x, y, best_d, half_block);
            const float sad_m0 = sad_at(left_gray, right_gray, width, height, x, y, best_d - 1, half_block);
            const float sad_p0 = sad_at(left_gray, right_gray, width, height, x, y, best_d + 1, half_block);
            float sm_left = 0.0f;
            if (best_d - 1 == min_disparity) {
                sm_left = 0.75f * sad_m0 + 0.25f * sad_c;
            } else {
                const float sad_l = sad_at(left_gray, right_gray, width, height, x, y,
                                           best_d - 2, half_block);
                sm_left = 0.25f * sad_l + 0.5f * sad_m0 + 0.25f * sad_c;
            }
            float sm_right = 0.0f;
            if (best_d + 1 == max_disparity - 1) {
                sm_right = 0.25f * sad_c + 0.75f * sad_p0;
            } else {
                const float sad_r = sad_at(left_gray, right_gray, width, height, x, y,
                                           best_d + 2, half_block);
                sm_right = 0.25f * sad_c + 0.5f * sad_p0 + 0.25f * sad_r;
            }
            const float sm_center = 0.25f * sad_m0 + 0.5f * sad_c + 0.25f * sad_p0;
            const float denom = sm_left - 2.0f * sm_center + sm_right;
            if (std::abs(denom) >= 1e-6f) {
                delta = 0.5f * (sm_left - sm_right) / denom;
            }
            delta = std::max(-0.5f, std::min(0.5f, delta));
        }
        return static_cast<float>(best_d) + delta;
    }

    // ==========================================================================
    // 合成图像生成器
    // ==========================================================================

    // 线性同余噪声：纹理足够"不重复"，Census 描述子区分度高，适合已知答案用例
    std::vector<uint8_t> make_noise(int width, int height, uint32_t seed) {
        std::vector<uint8_t> gray(static_cast<size_t>(width) * height, 0u);
        uint32_t state = seed;
        for (size_t i = 0; i < gray.size(); ++i) {
            state = state * 1664525u + 1013904223u;
            gray[i] = static_cast<uint8_t>((state >> 24) & 0xFFu);
        }
        return gray;
    }

    // 由左目按已知视差生成右目：right(x, y) = left(x + d_true, y)，越界取边缘
    // 推导：场景点在左目 x 处、右目 x - d 处成像，故 right(x - d) = left(x)，
    //       即 right(x) = left(x + d)。逐像素常数 d_true 时上式对全部 x 成立。
    std::vector<uint8_t> shift_to_right(const std::vector<uint8_t>& left_gray,
                                        int width, int height, int d_true) {
        std::vector<uint8_t> right_gray(static_cast<size_t>(width) * height, 0u);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                right_gray[static_cast<size_t>(y) * width + x] =
                    left_gray[static_cast<size_t>(y) * width + clamp_int(x + d_true, 0, width - 1)];
            }
        }
        return right_gray;
    }

    // 由一张更宽的随机场裁剪出左右目，构成严格满足 right(x - d) = left(x) 的已知答案对。
    //
    // 不能用 shift_to_right 的越界取边缘版本：匹配时 d 可以取到 max_disparity-1，
    // 凡是 x < d 的像素其右目采样坐标 x-d 都被钳到 0，整列描述子退化成同一个常数，
    // 于是代价面在这些像素上出现大片虚假零值，argmin 被随机带到远处。裁剪版让
    // left(x) = field(margin + x)、right(x) = field(margin + d_true + x)，只要
    // x 留在内部区，任何 d 与任何 Census 光圈偏移都落在 field 内，不触发任何钳位。
    struct cropped_pair {
        std::vector<uint8_t> left;
        std::vector<uint8_t> right;
        int x_lo = 0;   // 内部区左边界：此处起 d 全范围都不钳位
        int x_hi = 0;   // 内部区右边界（开区间）
        int y_lo = 0;
        int y_hi = 0;
    };

    cropped_pair make_cropped_pair(int width, int height, int d_true, int max_disparity,
                                   uint32_t seed) {
        const int margin = k_census_radius + 1;
        const int field_width = width + d_true + 2 * k_census_radius + 8;
        const std::vector<uint8_t> field = make_noise(field_width, height, seed);
        cropped_pair pair;
        pair.left.resize(static_cast<size_t>(width) * height);
        pair.right.resize(static_cast<size_t>(width) * height);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                pair.left[static_cast<size_t>(y) * width + x] =
                    field[static_cast<size_t>(y) * field_width + (margin + x)];
                pair.right[static_cast<size_t>(y) * width + x] =
                    field[static_cast<size_t>(y) * field_width + (margin + d_true + x)];
            }
        }
        pair.x_lo = max_disparity + k_census_radius + k_census_half + 1;
        pair.x_hi = width - k_census_radius - 2;
        pair.y_lo = k_census_radius + k_census_half + 1;
        pair.y_hi = height - k_census_radius - k_census_half - 2;
        return pair;
    }

    // 周期竖条纹：同一描述子在 x 与 x + period 处完全相同，用于构造真实歧义
    std::vector<uint8_t> make_stripes(int width, int height, int period) {
        std::vector<uint8_t> gray(static_cast<size_t>(width) * height, 0u);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                gray[static_cast<size_t>(y) * width + x] =
                    (((x / period) % 2) == 0) ? static_cast<uint8_t>(30) : static_cast<uint8_t>(220);
            }
        }
        return gray;
    }

    // ==========================================================================
    // 纹理构造与调度
    // ==========================================================================

    // 上传灰度图到 r8 纹理。像素存储对齐必须显式声明为 1：GL_UNPACK_ALIGNMENT
    // 默认 4，r8 纹理行字节数等于宽度，宽度非 4 倍数时上传会补齐而错位。RHI 的
    // upload_data 未设置该状态，故调用方自行声明并在结束前恢复默认值 4。
    std::unique_ptr<texture> make_source_texture(device& dev,
                                                const std::vector<uint8_t>& gray,
                                                uint32_t width, uint32_t height) {
        std::unique_ptr<texture> tex = dev.create_texture(
            texture_type::texture_2d, texture_format::r8_unorm,
            extents3d{width, height, 1}, 1, 1,
            texture_usage::sampled | texture_usage::transfer_dst);
        if (!tex) {
            return nullptr;
        }
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        tex->upload_data(gray.data());
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        return tex;
    }

    // 48 位描述子纹理：census 着色器写、匹配着色器读，故 storage 即可覆盖两侧
    std::unique_ptr<texture> make_census_texture(device& dev, uint32_t width, uint32_t height) {
        return dev.create_texture(
            texture_type::texture_2d, texture_format::r32g32_uint,
            extents3d{width, height, 1}, 1, 1,
            texture_usage::storage | texture_usage::transfer_src);
    }

    // 视差输出纹理：imageStore 写 + readback 读
    std::unique_ptr<texture> make_disparity_texture(device& dev, uint32_t width, uint32_t height) {
        return dev.create_texture(
            texture_type::texture_2d, texture_format::r32_float,
            extents3d{width, height, 1}, 1, 1,
            texture_usage::storage | texture_usage::transfer_src);
    }

    // ==========================================================================
    // GPU 夹具：真实 GL 上下文 + 两个调度器（census 预计算 / 主匹配）
    // ==========================================================================

    class stereo_depth_census_fixture : public ::debug::test::test_fixture {
    protected:
        void set_up() override {
            context_ = std::make_unique<gl_context>();
            try {
                ready_ = context_->initialize();
            } catch (...) {
                ready_ = false;
            }
            if (ready_) {
                device_ = context_->get_device();
                ready_ = (device_ != nullptr);
            }
            if (ready_) {
                census_dispatcher_ = std::make_unique<compute_shader_dispatcher>();
                ready_ = census_dispatcher_->initialize(device_);
            }
            if (ready_) {
                match_dispatcher_ = std::make_unique<compute_shader_dispatcher>();
                ready_ = match_dispatcher_->initialize(device_);
            }
            if (!ready_) {
                std::cout << "[T4 探针] 未初始化，跳过（真空跑）" << std::endl;
            }
        }

        void tear_down() override {
            match_dispatcher_.reset();
            census_dispatcher_.reset();
            device_.reset();
            if (context_) {
                context_->shutdown();
            }
            context_.reset();
            reset_gl_bind_state();
        }

        bool gl_ready(const char* case_name) {
            if (ready_) {
                return true;
            }
            ++g_vacuous_case_count;
            std::cout << "[T4 探针] " << case_name << " 未初始化，跳过（真空跑）" << std::endl;
            return false;
        }

        // 在指定灰度图上跑一次 Census 预计算，返回描述子纹理（供匹配着色器读）
        std::unique_ptr<texture> run_census(const std::vector<uint8_t>& gray,
                                           uint32_t width, uint32_t height,
                                           const char* case_name) {
            std::unique_ptr<texture> src = make_source_texture(*device_, gray, width, height);
            std::unique_ptr<texture> dst = make_census_texture(*device_, width, height);
            if (!src || !dst) {
                std::cout << "[T4 探针] " << case_name << " census 纹理创建失败" << std::endl;
                return nullptr;
            }

            compute_shader_config config;
            config.shader_source = CV::gpu::shaders::k_stereo_census_glsl;
            config.entry_point = "main";
            config.local_size_x = 16;
            config.local_size_y = 16;
            config.name = "stereo_census";
            config.push_constants = {width, height};
            if (!census_dispatcher_->set_shader(config)) {
                std::cout << "[T4 探针] " << case_name << " census set_shader 失败" << std::endl;
                return nullptr;
            }
            const std::vector<descriptor_binding> bindings = {
                {0, descriptor_type::storage_image, 1, static_cast<uint32_t>(shader_stage::compute)},
                {1, descriptor_type::storage_image, 1, static_cast<uint32_t>(shader_stage::compute)},
            };
            if (!census_dispatcher_->create_and_bind_descriptor_set(bindings)) {
                std::cout << "[T4 探针] " << case_name << " census 描述符集失败" << std::endl;
                return nullptr;
            }
            census_dispatcher_->bind_storage_image(0, &src);
            census_dispatcher_->bind_storage_image(1, &dst);
            census_dispatcher_->set_push_constants(config.push_constants);
            const compute_result result = census_dispatcher_->dispatch_global(width, height);
            if (!result.is_valid()) {
                std::cout << "[T4 探针] " << case_name << " census dispatch 失败："
                          << result.error_message << std::endl;
                return nullptr;
            }
            glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
            return dst;
        }

        // 跑一次主匹配。left_gray 作 binding 0，right_gray 作 binding 1，
        // right_census 作 binding 2（必须是 right_gray 的 Census 预计算结果）。
        bool run_match(const std::vector<uint8_t>& left_gray,
                       const std::vector<uint8_t>& right_gray,
                       std::unique_ptr<texture>& right_census,
                       uint32_t width, uint32_t height,
                       int min_disparity, int max_disparity,
                       int block_size, int uniqueness_ratio,
                       std::vector<float>& out_disp,
                       const char* case_name) {
            std::unique_ptr<texture> left_tex = make_source_texture(*device_, left_gray, width, height);
            std::unique_ptr<texture> right_tex = make_source_texture(*device_, right_gray, width, height);
            std::unique_ptr<texture> disp_tex = make_disparity_texture(*device_, width, height);
            if (!left_tex || !right_tex || !disp_tex || !right_census) {
                std::cout << "[T4 探针] " << case_name << " 纹理创建失败" << std::endl;
                return false;
            }

            compute_shader_config config;
            config.shader_source = CV::gpu::shaders::k_stereo_depth_census_glsl;
            config.entry_point = "main";
            config.local_size_x = 16;
            config.local_size_y = 16;
            config.name = "stereo_depth_census";
            config.push_constants = {width, height,
                                     static_cast<uint32_t>(block_size),
                                     static_cast<uint32_t>(min_disparity),
                                     static_cast<uint32_t>(max_disparity),
                                     static_cast<uint32_t>(uniqueness_ratio)};
            if (!match_dispatcher_->set_shader(config)) {
                std::cout << "[T4 探针] " << case_name
                          << " 主匹配 set_shader 失败（GLSL 编译或链接未通过）" << std::endl;
                return false;
            }
            const std::vector<descriptor_binding> bindings = {
                {0, descriptor_type::storage_image, 1, static_cast<uint32_t>(shader_stage::compute)},
                {1, descriptor_type::storage_image, 1, static_cast<uint32_t>(shader_stage::compute)},
                {2, descriptor_type::storage_image, 1, static_cast<uint32_t>(shader_stage::compute)},
                {3, descriptor_type::storage_image, 1, static_cast<uint32_t>(shader_stage::compute)},
            };
            if (!match_dispatcher_->create_and_bind_descriptor_set(bindings)) {
                std::cout << "[T4 探针] " << case_name << " 主匹配描述符集失败" << std::endl;
                return false;
            }
            match_dispatcher_->bind_storage_image(0, &left_tex);
            match_dispatcher_->bind_storage_image(1, &right_tex);
            match_dispatcher_->bind_storage_image(2, &right_census);
            match_dispatcher_->bind_storage_image(3, &disp_tex);
            match_dispatcher_->set_push_constants(config.push_constants);
            const compute_result result = match_dispatcher_->dispatch_global(width, height);
            if (!result.is_valid()) {
                std::cout << "[T4 探针] " << case_name << " 主匹配 dispatch 失败："
                          << result.error_message << std::endl;
                return false;
            }
            glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);

            out_disp.assign(static_cast<size_t>(width) * height, 0.0f);
            if (!disp_tex->readback_pixels(out_disp.data(), texture_format::r32_float,
                                           0, 0, width, height)) {
                std::cout << "[T4 探针] " << case_name << " 读回失败" << std::endl;
                return false;
            }
            return true;
        }

        std::unique_ptr<gl_context> context_;
        std::shared_ptr<device> device_;
        std::unique_ptr<compute_shader_dispatcher> census_dispatcher_;
        std::unique_ptr<compute_shader_dispatcher> match_dispatcher_;
        bool ready_ = false;
    };

    // ==========================================================================
    // 用例 1：C2 / C9 字节级护栏
    // ==========================================================================

    // SAD 回退路径（k_stereo_depth_glsl）与 combine / EMA 两段必须逐字节不变。
    // 用 FNV-1a 指纹钉死：改一个字符就失败，且失败信息直接打印新指纹，便于确认
    // 是"有意改动"还是"误伤"。
    DEBUG_TEST(stereo_depth_census_source, untouched_shader_bytes_pinned) {
        const uint64_t sad_hash = fnv1a64(CV::gpu::shaders::k_stereo_depth_glsl);
        const uint64_t combine_hash = fnv1a64(CV::gpu::shaders::k_stereo_combine_glsl);
        const uint64_t ema_hash = fnv1a64(CV::gpu::shaders::k_stereo_ema_glsl);
        std::cout << "[T4 探针] 指纹 k_stereo_depth_glsl=0x" << std::hex << sad_hash
                  << " k_stereo_combine_glsl=0x" << combine_hash
                  << " k_stereo_ema_glsl=0x" << ema_hash << std::dec << std::endl;

        DEBUG_EXPECT_EQ(sad_hash, k_fingerprint_stereo_depth_glsl);
        DEBUG_EXPECT_EQ(combine_hash, k_fingerprint_stereo_combine_glsl);
        DEBUG_EXPECT_EQ(ema_hash, k_fingerprint_stereo_ema_glsl);

        // 语义护栏：SAD 回退路径必须是纯 SAD（不得混入 Census 或 Hamming），
        // 新增的 Census 匹配段必须是纯 Hamming（不得残留 abs 差值累加）。
        const std::string sad_src(CV::gpu::shaders::k_stereo_depth_glsl);
        const std::string census_match_src(CV::gpu::shaders::k_stereo_depth_census_glsl);
        DEBUG_EXPECT_TRUE(sad_src.find("bitCount") == std::string::npos);
        DEBUG_EXPECT_TRUE(sad_src.find("census_image") == std::string::npos);
        DEBUG_EXPECT_TRUE(sad_src.find("s_right_census") == std::string::npos);
        DEBUG_EXPECT_TRUE(sad_src.find("abs(") != std::string::npos);
        DEBUG_EXPECT_TRUE(census_match_src.find("bitCount") != std::string::npos);
        DEBUG_EXPECT_TRUE(census_match_src.find("hamming48") != std::string::npos);
        // 两段必须是不同源码，否则"回退"没有意义
        DEBUG_EXPECT_TRUE(sad_src != census_match_src);
        // 新段不得污染 C9 段落：combine / EMA 里不应出现 census 相关标识
        const std::string combine_src(CV::gpu::shaders::k_stereo_combine_glsl);
        const std::string ema_src(CV::gpu::shaders::k_stereo_ema_glsl);
        DEBUG_EXPECT_TRUE(combine_src.find("census_image") == std::string::npos);
        DEBUG_EXPECT_TRUE(ema_src.find("census_image") == std::string::npos);
    }

    // 共享内存预算：三段共享数组按声明尺寸折算必须不超过 23680 B（5x5 聚合窗口径；
    // 3x3 时是 21536 B。真机实测上限 49152 可分配、65536 不可分配）。尺寸口径与
    // 着色器内常量逐项对应。
    // 右目描述子瓦片不再需要描述子半径 3 的余量——描述子已在 rg32ui 图里按像素
    // 预计算，瓦片只按代价聚合窗半径 k_census_half 扩边。
    DEBUG_TEST(stereo_depth_census_source, shared_memory_budget_within_probe_limit) {
        constexpr int k_left_w = 16 + 2 * 8;
        constexpr int k_left_h = 16 + 2 * 8;
        constexpr int k_right_w = 16 + 2 * 8 + 96;
        constexpr int k_right_h = 16 + 2 * 8;
        constexpr int k_rc_w = 16 + 2 * k_census_half + 96;
        constexpr int k_rc_h = 16 + 2 * k_census_half;
        // 原值按 4 像素打包进 1 个 uint
        constexpr int left_raw_bytes = k_left_w * k_left_h;          // 1024
        constexpr int right_raw_bytes = k_right_w * k_right_h;       // 4096
        constexpr int right_census_bytes = k_rc_w * k_rc_h * 8;      // 20 x 116 x 8 = 18560
        constexpr int total_bytes = left_raw_bytes + right_raw_bytes + right_census_bytes;

        DEBUG_EXPECT_EQ(k_census_half, 2);
        DEBUG_EXPECT_EQ(k_census_agg, 5);                            // 窗边长
        DEBUG_EXPECT_EQ(k_census_agg * k_census_agg, 25);            // 窗内描述子总数
        DEBUG_EXPECT_EQ(left_raw_bytes, 1024);
        DEBUG_EXPECT_EQ(right_raw_bytes, 4096);
        DEBUG_EXPECT_EQ(k_rc_w, 116);
        DEBUG_EXPECT_EQ(k_rc_h, 20);
        DEBUG_EXPECT_EQ(right_census_bytes, 18560);
        DEBUG_EXPECT_EQ(total_bytes, 23680);
        // 打包不跨行：行宽必须是 4 的倍数
        DEBUG_EXPECT_EQ(k_left_w % 4, 0);
        DEBUG_EXPECT_EQ(k_right_w % 4, 0);
        // 瓦片列向覆盖复核：最坏情况 lx=15、bx=k_census_agg-1=4、d=min 时列下标
        // = 15 + 4 - min + max = 19 + disp_range <= 19 + 96 = 115 < 116
        constexpr int worst_col = 16 + k_census_half + 96;
        DEBUG_EXPECT_TRUE(worst_col < k_rc_w);
        // 行向覆盖复核：ly=15、by=k_census_agg-1=4 -> 行下标 19 < 20
        constexpr int worst_row = 16 + k_census_half;
        DEBUG_EXPECT_TRUE(worst_row < k_rc_h);
        // 左目描述子光圈复核：中心偏移 k_census_half 再叠描述子半径 3，须 <= HALF_MAX
        DEBUG_EXPECT_TRUE(k_census_half + k_census_radius <= 8);
    }

    // ==========================================================================
    // 用例 2：CPU 参考实现自身与解析真值一致（不需要 GL 上下文）
    // ==========================================================================

    // 常数视差合成对上，CPU 参考实现必须复现 d_true，且余量判据不应误杀。
    DEBUG_TEST(stereo_depth_census_cpu, reference_recovers_known_disparity) {
        const int width = 48;
        const int height = 40;
        const int d_true = 10;
        const int min_disparity = 0;
        const int max_disparity = 32;
        const cropped_pair pair = make_cropped_pair(width, height, d_true, max_disparity, 0x5EED1234u);
        const std::vector<uint8_t>& left_gray = pair.left;
        const std::vector<uint8_t>& right_gray = pair.right;

        std::vector<census_bits> right_census(static_cast<size_t>(width) * height);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                right_census[static_cast<size_t>(y) * width + x] =
                    census_of(right_gray, width, height, x, y);
            }
        }

        int checked = 0;
        int wrong = 0;
        float worst_error = 0.0f;
        // 只查内部区：x 小于 max_disparity 时右目采样必然钳位，真值不成立
        for (int y = pair.y_lo; y < pair.y_hi; ++y) {
            for (int x = pair.x_lo; x < pair.x_hi; ++x) {
                const float got = cpu_match_pixel(left_gray, right_gray, right_census,
                                                 width, height, x, y,
                                                 min_disparity, max_disparity, 5, 20);
                ++checked;
                if (got <= k_disp_invalid + 1.0f) {
                    ++wrong;
                    continue;
                }
                const float err = std::abs(got - static_cast<float>(d_true));
                worst_error = std::max(worst_error, err);
                if (!(err < 0.5f)) {
                    ++wrong;
                }
            }
        }
        std::cout << "[T4 探针] CPU 参考：检查 " << checked << " 像素，错误 " << wrong
                  << "，最大误差 " << worst_error << std::endl;
        DEBUG_EXPECT_TRUE(checked > 0);
        DEBUG_EXPECT_EQ(wrong, 0);
        DEBUG_EXPECT_TRUE(worst_error < 0.5f);
    }

    // ==========================================================================
    // 用例 3：GPU 已知答案（质量门第 3 项）
    // ==========================================================================

    DEBUG_TEST_F(stereo_depth_census_fixture, synthetic_disparity_known_answer) {
        if (!gl_ready("synthetic_disparity_known_answer")) {
            return;
        }
        const uint32_t width = 64;
        const uint32_t height = 64;
        const int d_true = 10;
        const int min_disparity = 0;
        const int max_disparity = 32;
        const cropped_pair pair = make_cropped_pair(static_cast<int>(width), static_cast<int>(height),
                                                    d_true, max_disparity, 0x5EED1234u);
        const std::vector<uint8_t>& left_gray = pair.left;
        const std::vector<uint8_t>& right_gray = pair.right;

        std::unique_ptr<texture> right_census = run_census(right_gray, width, height,
                                                           "synthetic_disparity_known_answer");
        if (!right_census) {
            DEBUG_EXPECT_TRUE(false);
            return;
        }
        std::vector<float> out_disp;
        if (!run_match(left_gray, right_gray, right_census, width, height,
                       min_disparity, max_disparity, 5, 20, out_disp,
                       "synthetic_disparity_known_answer")) {
            DEBUG_EXPECT_TRUE(false);
            return;
        }

        int checked = 0;
        int invalid_count = 0;
        int out_of_tolerance = 0;
        int fractional_count = 0;
        float worst_error = 0.0f;
        for (uint32_t y = static_cast<uint32_t>(pair.y_lo); y < static_cast<uint32_t>(pair.y_hi); ++y) {
            for (uint32_t x = static_cast<uint32_t>(pair.x_lo); x < static_cast<uint32_t>(pair.x_hi); ++x) {
                const float got = out_disp[static_cast<size_t>(y) * width + x];
                ++checked;
                if (got <= k_disp_invalid + 1.0f) {
                    ++invalid_count;
                    continue;
                }
                const float frac = std::abs(got - static_cast<float>(static_cast<int>(got + 0.5f)));
                if (frac > 0.1f) {
                    ++fractional_count;
                }
                const float err = std::abs(got - static_cast<float>(d_true));
                worst_error = std::max(worst_error, err);
                if (!(err < 0.5f)) {
                    ++out_of_tolerance;
                }
            }
        }
        std::cout << "[T4 探针] 已知答案：检查 " << checked << " 像素，无效 " << invalid_count
                  << "，超差 " << out_of_tolerance << "，亚像素像素 " << fractional_count
                  << "，最大误差 " << worst_error << std::endl;
        DEBUG_EXPECT_TRUE(checked > 0);
        DEBUG_EXPECT_EQ(invalid_count, 0);
        DEBUG_EXPECT_EQ(out_of_tolerance, 0);
        DEBUG_EXPECT_TRUE(worst_error < 0.5f);
        // 亚像素确实在起作用：噪声纹理的 SAD 曲线几乎不会三点共线，若 delta 恒为 0
        // 说明拟合被绕过（例如误用了 Hamming 域曲线），必须至少有一部分非整数输出。
        DEBUG_EXPECT_TRUE(fractional_count > 0);
    }

    // ==========================================================================
    // 用例 4：GPU 与 CPU 参考逐像素对拍（C10）
    // ==========================================================================

    DEBUG_TEST_F(stereo_depth_census_fixture, gpu_matches_cpu_reference) {
        if (!gl_ready("gpu_matches_cpu_reference")) {
            return;
        }
        const uint32_t width = 48;
        const uint32_t height = 40;
        const int d_true = 7;
        const int min_disparity = 0;
        const int max_disparity = 24;
        const int block_size = 5;
        const int uniqueness_ratio = 20;
        const cropped_pair pair = make_cropped_pair(static_cast<int>(width), static_cast<int>(height),
                                                    d_true, max_disparity, 0xC0FFEE11u);
        const std::vector<uint8_t>& left_gray = pair.left;
        const std::vector<uint8_t>& right_gray = pair.right;

        std::unique_ptr<texture> right_census = run_census(right_gray, width, height,
                                                           "gpu_matches_cpu_reference");
        if (!right_census) {
            DEBUG_EXPECT_TRUE(false);
            return;
        }
        std::vector<float> out_disp;
        if (!run_match(left_gray, right_gray, right_census, width, height,
                       min_disparity, max_disparity, block_size, uniqueness_ratio, out_disp,
                       "gpu_matches_cpu_reference")) {
            DEBUG_EXPECT_TRUE(false);
            return;
        }

        std::vector<census_bits> right_census_cpu(static_cast<size_t>(width) * height);
        for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < width; ++x) {
                right_census_cpu[static_cast<size_t>(y) * width + x] =
                    census_of(right_gray, static_cast<int>(width), static_cast<int>(height),
                              static_cast<int>(x), static_cast<int>(y));
            }
        }

        int mismatch = 0;
        float worst_diff = 0.0f;
        int invalid_both = 0;
        for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < width; ++x) {
                const float got = out_disp[static_cast<size_t>(y) * width + x];
                const float want = cpu_match_pixel(left_gray, right_gray, right_census_cpu,
                                                   static_cast<int>(width), static_cast<int>(height),
                                                   static_cast<int>(x), static_cast<int>(y),
                                                   min_disparity, max_disparity,
                                                   block_size, uniqueness_ratio);
                if (got <= k_disp_invalid + 1.0f && want <= k_disp_invalid + 1.0f) {
                    ++invalid_both;
                    continue;
                }
                const float diff = std::abs(got - want);
                worst_diff = std::max(worst_diff, diff);
                // 亚像素分母可能接近 0，两侧浮点运算次序不同会有极小差；1e-4 足够严
                if (!(diff < 1e-4f)) {
                    ++mismatch;
                    if (mismatch <= 5) {
                        std::cout << "[T4 探针] 对拍不一致 (" << x << "," << y << ") gpu="
                                  << got << " cpu=" << want << std::endl;
                    }
                }
            }
        }
        std::cout << "[T4 探针] 对拍：一致无效 " << invalid_both << "，不一致 " << mismatch
                  << "，最大差 " << worst_diff << std::endl;
        DEBUG_EXPECT_EQ(mismatch, 0);
        DEBUG_EXPECT_TRUE(worst_diff < 1e-4f);
    }

    // ==========================================================================
    // 用例 5：C2 回退语义（SAD 段仍是不含 Census 的独立实现）
    // ==========================================================================

    // k_stereo_depth_glsl 是 census_enabled=false 的回退路径。指纹用例只能证明
    // "字节没变"，本用例补上语义一侧：它必须仍是纯 SAD 实现，不得被改造成
    // 依赖 Census 纹理的版本，否则回退路径在 CPU 侧换绑定时会缺 binding。
    //
    // 断言的是标识符而不是自然语言单词：注释里出现 "Census" 说明文字无害，
    // 真正决定行为的是 binding 声明与内建函数调用。
    DEBUG_TEST(stereo_depth_census_source, sad_fallback_stays_pure_sad) {
        const std::string sad_src(CV::gpu::shaders::k_stereo_depth_glsl);
        const std::string census_src(CV::gpu::shaders::k_stereo_depth_census_glsl);
        // 回退段：不得出现任何 Census 记号
        DEBUG_EXPECT_TRUE(sad_src.find("census_image") == std::string::npos);
        DEBUG_EXPECT_TRUE(sad_src.find("hamming48") == std::string::npos);
        DEBUG_EXPECT_TRUE(sad_src.find("bitCount") == std::string::npos);
        DEBUG_EXPECT_TRUE(sad_src.find("s_right_census") == std::string::npos);
        // 回退段仍必须是 3 个 binding（无右目描述子纹理）
        DEBUG_EXPECT_TRUE(sad_src.find("binding = 2") != std::string::npos);
        DEBUG_EXPECT_TRUE(sad_src.find("binding = 3") == std::string::npos);
        // 新段：必须用 Hamming，且必须有 4 个 binding
        DEBUG_EXPECT_TRUE(census_src.find("hamming48") != std::string::npos);
        DEBUG_EXPECT_TRUE(census_src.find("bitCount") != std::string::npos);
        DEBUG_EXPECT_TRUE(census_src.find("binding = 3") != std::string::npos);
        // 新段仍保留 SAD 用于亚像素精化（质量门第 2 项：亚像素走 SAD 域）
        DEBUG_EXPECT_TRUE(census_src.find("abs(") != std::string::npos);
    }

    // ==========================================================================
    // 用例 6：R2 锚点一致性护栏（质量门第 1 项）
    // ==========================================================================

    // 反向 pass 由 CPU 侧把视差域取负（min/max 同时变号）后复用同一段着色器，
    // 锚点若被改写成按绝对值或按 disp_range 计算就会静默错位：输出仍是非空图像，
    // 只是整体偏掉若干像素。本用例用文本护栏钉死两条锚点公式的写法。
    DEBUG_TEST(stereo_depth_census_source, anchor_formula_uses_signed_max_disparity) {
        const std::string src(CV::gpu::shaders::k_stereo_depth_census_glsl);
        // 右目原值瓦片锚点：与 SAD 版逐字相同
        DEBUG_EXPECT_TRUE(src.find("tile_x - HALF_MAX - max_disparity + j") != std::string::npos);
        // 右目 Census 瓦片锚点：同样只用 max_disparity 的代数值
        DEBUG_EXPECT_TRUE(src.find("tile_x - k_census_half - max_disparity + j") != std::string::npos);
        // 反例：以下写法一旦出现即说明锚点被"修正"过，反向 pass 必然错位
        DEBUG_EXPECT_TRUE(src.find("abs(max_disparity)") == std::string::npos);
        DEBUG_EXPECT_TRUE(src.find("tile_x - HALF_MAX - disp_range") == std::string::npos);
        DEBUG_EXPECT_TRUE(src.find("tile_x - k_census_half - disp_range") == std::string::npos);
        // 右目描述子取用下标同样只依赖 max_disparity 的代数值。注意基准里不带
        // k_census_half：块内偏移 (bx - k_census_half) 已经自带那一项，再加一次
        // 会让整块代价面平移一列，正向也会整体偏 1 像素。
        DEBUG_EXPECT_TRUE(src.find("int rc_col_base = lx + max_disparity;") != std::string::npos);
        DEBUG_EXPECT_TRUE(src.find("int rc_col_base = lx + k_census_half") == std::string::npos);
    }

    // 反向 pass 实跑：把左右目互换、视差域取负后跑同一段着色器，全无效率必须
    // 远低于 90%（护栏阈值）。若锚点错位，反向匹配会几乎全判无效或整体偏移。
    DEBUG_TEST_F(stereo_depth_census_fixture, reverse_pass_invalid_ratio_guard) {
        if (!gl_ready("reverse_pass_invalid_ratio_guard")) {
            return;
        }
        const uint32_t width = 64;
        const uint32_t height = 64;
        const int d_true = 10;
        const int min_fwd = 0;
        const int max_fwd = 32;
        // CPU 侧的反向域换算，与 stereo_camera.cpp:907-909 同式
        const int min_rev = -(max_fwd - 1);
        const int max_rev = 1 - min_fwd;

        const cropped_pair pair = make_cropped_pair(static_cast<int>(width), static_cast<int>(height),
                                                    d_true, max_fwd, 0x5EED1234u);
        const std::vector<uint8_t>& left_gray = pair.left;
        const std::vector<uint8_t>& right_gray = pair.right;

        // 反向：参考目是右目，故描述子纹理取左目
        std::unique_ptr<texture> left_census = run_census(left_gray, width, height,
                                                          "reverse_pass_invalid_ratio_guard");
        if (!left_census) {
            DEBUG_EXPECT_TRUE(false);
            return;
        }
        std::vector<float> rev_disp;
        if (!run_match(right_gray, left_gray, left_census, width, height,
                       min_rev, max_rev, 5, 20, rev_disp,
                       "reverse_pass_invalid_ratio_guard")) {
            DEBUG_EXPECT_TRUE(false);
            return;
        }

        // 内部区域统计。反向 pass 的采样坐标是 x - d，而 d 全为负数，等价于
        // x + |d|，越界发生在右边缘；正向是 x - d 越界在左边缘。故反向的内部区
        // 是正向的镜像：左侧只留描述子与聚合窗的余量，右侧留满整个视差跨度。
        const int rev_x_lo = k_census_radius + k_census_half + 1;
        const int rev_x_hi = static_cast<int>(width) - (max_fwd - 1) - k_census_radius - k_census_half - 2;
        const int rev_y_lo = pair.y_lo;
        const int rev_y_hi = pair.y_hi;
        int total = 0;
        int invalid_count = 0;
        int matches_true = 0;
        for (int y = rev_y_lo; y < rev_y_hi; ++y) {
            for (int x = rev_x_lo; x < rev_x_hi; ++x) {
                ++total;
                const float got = rev_disp[static_cast<size_t>(y) * width + static_cast<size_t>(x)];
                if (got <= k_disp_invalid + 1.0f) {
                    ++invalid_count;
                    continue;
                }
                if (std::abs(got - static_cast<float>(-d_true)) < 0.5f) {
                    ++matches_true;
                }
            }
        }
        const double invalid_ratio = (total > 0) ? (static_cast<double>(invalid_count) / total) : 1.0;
        std::cout << "[T4 探针] 反向 pass：内部像素 " << total << "，无效 " << invalid_count
                  << "（" << (invalid_ratio * 100.0) << "%），命中真值 " << matches_true
                  << "（期望视差 " << (-d_true) << "）" << std::endl;

        // 护栏：反向全无效率必须低于 90%
        DEBUG_EXPECT_TRUE(invalid_ratio < 0.9);
        // 锚点正确时反向视差应集中在 -d_true
        DEBUG_EXPECT_TRUE(matches_true > total / 2);
    }

} // namespace

int main(int argc, char** argv) {
    const ::debug::test::runner_config config = ::debug::test::init(&argc, argv);
    const int rc = ::debug::test::run_all_tests(config);
    std::cout << "[T4 探针] 真空跑 " << g_vacuous_case_count << "/" << k_vacuous_case_total
              << "（N>0 表示本机无可用 GL 上下文，GPU 用例未构成覆盖；纯 CPU 用例不受影响）"
              << std::endl;
    return rc;
}
