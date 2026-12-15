// ==============================================================================
// test_cv_stereo_census.cpp - Census 变换着色器与 CPU 参考实现对拍测试
//
// 覆盖范围：
// - CPU 参考实现本身的三条语义：48 位位序映射、严格大于比较（相等取 0）、
//   边界 clamp 复制边缘（与 0 填充的差异必须能被观测到）
// - 位序等价类：以 GLSL 位号公式的结构性质（邻位差分、双射值域、raw 单调、
//   32 位分界）做断言，不拿 CPU 参考实现当真理；两侧同时写错同一处也能发现
// - GPU 着色器 k_stereo_census_glsl 与 CPU 参考实现的逐像素逐位对拍：
//   平坦区、渐变、棋盘纹理、硬边缘、伪随机噪声、极小图（clamp 主导）、
//   非 16 整数倍尺寸（越界线程早退）
// - GPU 侧已知图案逐位断言：只点亮一个指定邻居，断言 uvec2 里恰好那一位，
//   期望位由 GLSL 公式给出，可区分"GPU 单独写错"与"两侧同错"
//
// 口径（为什么这样判）：
// - 位序、比较语义、边界语义由本文件的 CPU 参考实现独立表达，GPU 只负责与它
//   逐位相等；GPU 侧单独写错会在比对中暴露。
// - 但"两侧同错"是纯对拍抓不到的盲区：CPU 参考实现的位号公式与 GLSL 结构同构，
//   故另设位序等价类用例，判据只取位号公式的结构性质（行内差 1、列内差 7、
//   值域恰为 0..47、随 raw 单调、bit 31/32 分属 lo/hi），不从 CPU 侧推导。
// - 无可用 GL 上下文时 GPU 用例真空跑 PASS（debug::test 无 SKIP 状态），main
//   末尾追加真空跑计数自描述行；纯 CPU 用例不受影响，任何机器上都真跑。
// - 对拍粒度是位：49 像素窗去中心后 48 位，任何一位翻转都会计入 mismatch，
//   断言 mismatch 为 0 而非"容差内"。
// ==============================================================================

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

// 顺序约束：glew_init.h 必须在其它 GL 头之前；它自身使用 std::string 却不引入
// <string>，故标准头必须先行。
#include "rhi/opengl/glew_init.h"    // GLEW 先于其它 GL 头
#include "rhi/opengl/gl_device.h"    // gl_context / gl_device / gl_texture
#include "rhi/opengl/gl_bind_state.h"

#include "rhi/compute_shader.h"      // compute_shader_dispatcher / compute_shader_config
#include "rhi/descriptor_set.h"      // descriptor_binding / descriptor_type

#include "CV/gpu/shaders/stereo_depth_shader.h"   // k_stereo_census_glsl（纯字符串常量，无链接依赖）

#include "debug/test.hpp"

using namespace rhi;
using namespace rhi::opengl;

namespace {

    // ==========================================================================
    // 被验证语义的常量（与 k_stereo_census_glsl 内的同名常量必须一致）
    // ==========================================================================

    // Census 窗口边长与半径：7x7 去中心 48 位，装进 uvec2 两个 32 位字
    constexpr int k_census_window = 7;
    constexpr int k_census_radius = 3;
    // 中心像素的原始窗内序号：(3, 3) -> 3 * 7 + 3 = 24
    constexpr int k_center_raw_index = k_census_radius * k_census_window + k_census_radius;
    // 有效位数：49 去中心
    constexpr int k_census_bits = k_census_window * k_census_window - 1;

    // 真空跑计数：无可用 GL 上下文时夹具用例提前返回，debug::test 仍记 PASSED，
    // 但这些 PASSED 不构成覆盖，故累积计数并在 main 末尾自描述。
    constexpr int k_vacuous_case_total = 8;   // 夹具用例总数（纯 CPU 用例不在此列）
    int g_vacuous_case_count = 0;

    // ==========================================================================
    // CPU 参考实现
    // ==========================================================================

    // 48 位描述子：lo 承载 bit 0..31，hi 承载 bit 32..47
    struct census_descriptor {
        uint32_t lo = 0;
        uint32_t hi = 0;
    };

    // 窗内原始序号到有效位序号的映射：中心 24 号被剔除，其后的序号整体前移一位。
    // 例：raw 23 -> bit 23；raw 25 -> bit 24；raw 48 -> bit 47。
    int raw_index_to_bit(int raw_index) {
        return (raw_index < k_center_raw_index) ? raw_index : (raw_index - 1);
    }

    // 邻域偏移到有效位序号的映射（供位序用例直接对照）
    int offset_to_bit(int dx, int dy) {
        const int raw_index = (dy + k_census_radius) * k_census_window + (dx + k_census_radius);
        return raw_index_to_bit(raw_index);
    }

    // 按 GLSL 源码逐字转写的位号公式，独立于上面的 CPU 参考实现。
    // 出处：include/CV/gpu/shaders/stereo_depth_shader.h 的 k_stereo_census_glsl
    //   int raw_index = (dy + k_census_radius) * k_census_window + (dx + k_census_radius);
    //   if (raw_index == k_census_radius * k_census_window + k_census_radius) continue;
    //   int bit = (raw_index < 24) ? raw_index : (raw_index - 1);
    // 这里的 24 刻意保留字面量：GLSL 原文就写作 24（即 3 * 7 + 3），转写时不引用
    // 本文件的具名常量，避免与 CPU 参考实现共用同一个符号而丧失独立性。
    int glsl_bit_of_offset(int dx, int dy) {
        const int raw_index = (dy + k_census_radius) * k_census_window + (dx + k_census_radius);
        return (raw_index < 24) ? raw_index : (raw_index - 1);
    }

    // 位序的语义定义，按遍历顺序直接数出来，不经过任何 raw_index 算术。
    // 定义：按行优先（dy 从 -3 到 +3，行内 dx 从 -3 到 +3）遍历 7x7 窗口，
    // 跳过中心 (0, 0)，第 n 个遇到的邻居就占第 n 位（n 从 0 起）。
    // 这与 GLSL 的闭式公式是两条独立路径：这里是数出来的顺序，那里是
    // (dy+3)*7+(dx+3) 减一。两者相等才是"行优先去中心"这件事被真正钉住。
    // 返回 -1 表示该偏移是中心或不在窗口内。
    int enumerated_bit_of_offset(int dx, int dy) {
        int bit = 0;
        for (int ey = -k_census_radius; ey <= k_census_radius; ++ey) {
            for (int ex = -k_census_radius; ex <= k_census_radius; ++ex) {
                if (ex == 0 && ey == 0) {
                    continue;   // 中心不占位
                }
                if (ex == dx && ey == dy) {
                    return bit;
                }
                ++bit;
            }
        }
        return -1;
    }

    // 单像素描述子：严格大于比较（相等取 0）+ 边界 clamp 复制边缘
    census_descriptor census_reference_pixel(const std::vector<uint8_t>& gray,
                                             int width, int height, int x, int y) {
        const int center = static_cast<int>(gray[static_cast<size_t>(y) * width + x]);
        census_descriptor desc;
        for (int dy = -k_census_radius; dy <= k_census_radius; ++dy) {
            for (int dx = -k_census_radius; dx <= k_census_radius; ++dx) {
                const int raw_index = (dy + k_census_radius) * k_census_window + (dx + k_census_radius);
                if (raw_index == k_center_raw_index) {
                    continue;   // 中心像素不参与比较
                }
                // 边界 clamp 复制边缘：坐标钳到图像范围，绝不越界取 0
                const int ix = std::min(std::max(x + dx, 0), width - 1);
                const int iy = std::min(std::max(y + dy, 0), height - 1);
                const int neighbor = static_cast<int>(gray[static_cast<size_t>(iy) * width + ix]);
                if (neighbor > center) {          // 严格大于；相等取 0
                    const int bit = raw_index_to_bit(raw_index);
                    if (bit < 32) {
                        desc.lo |= (1u << bit);
                    } else {
                        desc.hi |= (1u << (bit - 32));
                    }
                }
            }
        }
        return desc;
    }

    // 全图描述子：按行优先展开，每个像素两个 uint32（lo, hi）
    std::vector<uint32_t> census_reference_image(const std::vector<uint8_t>& gray,
                                                 int width, int height) {
        std::vector<uint32_t> out(static_cast<size_t>(width) * height * 2, 0u);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const census_descriptor desc = census_reference_pixel(gray, width, height, x, y);
                const size_t slot = (static_cast<size_t>(y) * width + x) * 2;
                out[slot] = desc.lo;
                out[slot + 1] = desc.hi;
            }
        }
        return out;
    }

    // 描述子取位（bit 0..47）
    bool descriptor_bit(const census_descriptor& desc, int bit) {
        if (bit < 32) {
            return (desc.lo & (1u << bit)) != 0u;
        }
        return (desc.hi & (1u << (bit - 32))) != 0u;
    }

    // 描述子的置位总数
    int descriptor_popcount(const census_descriptor& desc) {
        int count = 0;
        uint32_t lo = desc.lo;
        uint32_t hi = desc.hi;
        while (lo != 0u) {
            lo &= (lo - 1u);
            ++count;
        }
        while (hi != 0u) {
            hi &= (hi - 1u);
            ++count;
        }
        return count;
    }

    // ==========================================================================
    // 合成图像（无外部依赖，确定性生成）
    // ==========================================================================

    // 平坦区：整幅同灰度，描述子必然全 0（邻域无一处比中心亮）
    std::vector<uint8_t> make_flat(int width, int height, uint8_t value) {
        return std::vector<uint8_t>(static_cast<size_t>(width) * height, value);
    }

    // 线性渐变：亮度沿 x 单调上升，描述子随位置稳定变化，覆盖大量位组合
    std::vector<uint8_t> make_gradient(int width, int height) {
        std::vector<uint8_t> img(static_cast<size_t>(width) * height, 0);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const int v = (x * 255) / std::max(width - 1, 1);
                img[static_cast<size_t>(y) * width + x] = static_cast<uint8_t>(v);
            }
        }
        return img;
    }

    // 棋盘纹理：高低交替，邻域亮暗分布均衡，检验位序在各方向上的正确性
    std::vector<uint8_t> make_checker(int width, int height, int cell) {
        std::vector<uint8_t> img(static_cast<size_t>(width) * height, 0);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const bool dark = (((x / cell) + (y / cell)) % 2) == 0;
                img[static_cast<size_t>(y) * width + x] = dark ? 32 : 224;
            }
        }
        return img;
    }

    // 硬边缘：左半暗右半亮，跨边缘的描述子应出现整列置位
    std::vector<uint8_t> make_hard_edge(int width, int height) {
        std::vector<uint8_t> img(static_cast<size_t>(width) * height, 0);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                img[static_cast<size_t>(y) * width + x] = (x < width / 2) ? 20 : 235;
            }
        }
        return img;
    }

    // 伪随机噪声：确定性线性同余，覆盖全灰度域与任意位组合
    std::vector<uint8_t> make_noise(int width, int height, uint32_t seed) {
        std::vector<uint8_t> img(static_cast<size_t>(width) * height, 0);
        uint32_t state = seed;
        for (size_t i = 0; i < img.size(); ++i) {
            state = state * 1664525u + 1013904223u;
            img[i] = static_cast<uint8_t>((state >> 24) & 0xFFu);
        }
        return img;
    }

    // ==========================================================================
    // GPU 侧：纹理创建与 dispatch 辅助
    // ==========================================================================

    // 上传灰度图到 r8 纹理（sampled + transfer_dst：imageLoad 读 + upload 写）
    //
    // 像素存储对齐必须显式声明为 1：GL_UNPACK_ALIGNMENT 默认 4，r8 纹理的行字节
    // 数等于宽度，宽度不是 4 的倍数时上传会按 4 字节对齐补齐而错位。RHI 的
    // gl_texture::upload_data 未设置该状态（见 include/rhi/opengl/gl_resources.h
    // 的上传路径），故调用方须自行声明。这是 GL 客户端状态、不属于纹理对象，
    // 用例结束前恢复默认值 4，不给同进程后续用例留副作用。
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

    // 创建 rg32ui 描述子输出纹理（storage + transfer_src：imageStore 写 + readback 读）
    std::unique_ptr<texture> make_census_texture(device& dev, uint32_t width, uint32_t height) {
        return dev.create_texture(
            texture_type::texture_2d, texture_format::r32g32_uint,
            extents3d{width, height, 1}, 1, 1,
            texture_usage::storage | texture_usage::transfer_src);
    }

    // ==========================================================================
    // 纯 CPU 用例：不需要 GL 上下文，任何机器上都真跑
    // ==========================================================================

    // 位序：逐个邻域偏移单独点亮，验证该偏移落在预期的位上。
    // 做法：构造 9x9 图，中心 (4,4) 取 100，其余取 0；然后每次把某一个偏移的
    // 像素改成 200（比中心亮），此时描述子必须恰好只有该偏移对应的那一位为 1。
    DEBUG_TEST(census_cpu_reference, bit_order_maps_each_offset) {
        const int width = 9;
        const int height = 9;
        const int cx = 4;
        const int cy = 4;
        int checked = 0;
        for (int dy = -k_census_radius; dy <= k_census_radius; ++dy) {
            for (int dx = -k_census_radius; dx <= k_census_radius; ++dx) {
                if (dx == 0 && dy == 0) {
                    continue;   // 中心不参与，不产生位
                }
                std::vector<uint8_t> img = make_flat(width, height, 0);
                img[static_cast<size_t>(cy) * width + cx] = 100;                 // 中心 100
                img[static_cast<size_t>(cy + dy) * width + (cx + dx)] = 200;     // 仅该邻域更亮

                const census_descriptor desc = census_reference_pixel(img, width, height, cx, cy);
                const int expected_bit = offset_to_bit(dx, dy);

                // 恰好一位被点亮，且就是预期那一位
                DEBUG_EXPECT_EQ(descriptor_popcount(desc), 1);
                DEBUG_EXPECT_TRUE(descriptor_bit(desc, expected_bit));
                ++checked;
            }
        }
        // 48 个非中心偏移全部检查过，一位不多一位不少
        DEBUG_EXPECT_EQ(checked, k_census_bits);
    }

    // 严格大于比较：邻域等于中心取 0，大于中心才取 1，小于中心取 0。
    DEBUG_TEST(census_cpu_reference, strict_greater_equal_yields_zero) {
        const int width = 9;
        const int height = 9;
        const int cx = 4;
        const int cy = 4;

        // 情形一：整幅同灰度 -> 全部相等 -> 描述子全 0
        {
            std::vector<uint8_t> img = make_flat(width, height, 128);
            const census_descriptor desc = census_reference_pixel(img, width, height, cx, cy);
            DEBUG_EXPECT_EQ(desc.lo, 0u);
            DEBUG_EXPECT_EQ(desc.hi, 0u);
        }

        // 情形二：三个邻域分别取 等于 / 大于 / 小于 中心，只有"大于"那一位置 1
        {
            const int equal_dx = 1;
            const int equal_dy = 0;
            const int greater_dx = -1;
            const int greater_dy = 2;
            const int less_dx = 0;
            const int less_dy = -3;

            std::vector<uint8_t> img = make_flat(width, height, 0);
            img[static_cast<size_t>(cy) * width + cx] = 100;
            img[static_cast<size_t>(cy + equal_dy) * width + (cx + equal_dx)] = 100;     // 相等
            img[static_cast<size_t>(cy + greater_dy) * width + (cx + greater_dx)] = 101; // 大 1
            img[static_cast<size_t>(cy + less_dy) * width + (cx + less_dx)] = 99;        // 小 1

            const census_descriptor desc = census_reference_pixel(img, width, height, cx, cy);
            DEBUG_EXPECT_EQ(descriptor_popcount(desc), 1);
            DEBUG_EXPECT_TRUE(descriptor_bit(desc, offset_to_bit(greater_dx, greater_dy)));
            DEBUG_EXPECT_FALSE(descriptor_bit(desc, offset_to_bit(equal_dx, equal_dy)));
            DEBUG_EXPECT_FALSE(descriptor_bit(desc, offset_to_bit(less_dx, less_dy)));
        }
    }

    // 边界语义：clamp 复制边缘，不能用 0 填充。
    // 做法：3x3 图，中心 (1,1) 取 10，其余取 200。窗口远大于图像，绝大多数邻域
    // 落在图外——clamp 时它们复制到最近的边缘像素（200，比中心亮）全部置 1，
    // 共 48 位；0 填充时它们取 0（比中心暗）全部置 0，只剩图内 8 个邻域置 1。
    // 两者差异 40 位，任何一侧语义写错都会被这个用例抓到。
    DEBUG_TEST(census_cpu_reference, boundary_clamps_edges_not_zero_fill) {
        const int width = 3;
        const int height = 3;
        std::vector<uint8_t> img = make_flat(width, height, 200);
        img[static_cast<size_t>(1) * width + 1] = 10;

        const census_descriptor desc = census_reference_pixel(img, width, height, 1, 1);

        // clamp 语义：48 位全置 1（图外邻域复制到亮边缘）
        DEBUG_EXPECT_EQ(descriptor_popcount(desc), k_census_bits);
        DEBUG_EXPECT_EQ(desc.lo, 0xFFFFFFFFu);
        DEBUG_EXPECT_EQ(desc.hi, 0xFFFFu);

        // 反证：若按 0 填充，只有图内 8 个邻域（3x3 去中心）会置 1
        int zero_fill_popcount = 0;
        for (int dy = -k_census_radius; dy <= k_census_radius; ++dy) {
            for (int dx = -k_census_radius; dx <= k_census_radius; ++dx) {
                if (dx == 0 && dy == 0) {
                    continue;
                }
                const bool inside = (1 + dx >= 0) && (1 + dx < width) && (1 + dy >= 0) && (1 + dy < height);
                if (inside) {
                    ++zero_fill_popcount;   // 图内邻域是 200 > 10
                }
            }
        }
        DEBUG_EXPECT_EQ(zero_fill_popcount, 8);
        DEBUG_EXPECT_NE(descriptor_popcount(desc), zero_fill_popcount);
    }

    // 48 位编码逐位一致：单调斜坡图案上手工可推导的期望掩码。
    // 做法：9x9 图取 value(x, y) = 16 * x + y。中心 (4, 4) 的值是 68，邻域
    // (4+dx, 4+dy) 的值是 68 + 16 * dx + dy，故"比中心亮"等价于 16 * dx + dy > 0。
    // 逐 dx 推导：dx = 1, 2, 3 时对全部 7 个 dy 成立（7 * 3 = 21 位）；
    // dx = 0 时仅 dy = 1, 2, 3 成立（3 位）；dx = -1, -2, -3 时恒不成立（0 位）。
    // 合计 24 位。
    DEBUG_TEST(census_cpu_reference, ramp_pattern_matches_hand_derived_mask) {
        const int width = 9;
        const int height = 9;
        const int cx = 4;
        const int cy = 4;

        std::vector<uint8_t> img(static_cast<size_t>(width) * height, 0);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                img[static_cast<size_t>(y) * width + x] = static_cast<uint8_t>(16 * x + y);
            }
        }

        const census_descriptor desc = census_reference_pixel(img, width, height, cx, cy);

        // 期望掩码由手工推导的判据 16 * dx + dy > 0 逐位重建
        census_descriptor expected;
        for (int dy = -k_census_radius; dy <= k_census_radius; ++dy) {
            for (int dx = -k_census_radius; dx <= k_census_radius; ++dx) {
                if (dx == 0 && dy == 0) {
                    continue;
                }
                if (16 * dx + dy > 0) {
                    const int bit = offset_to_bit(dx, dy);
                    if (bit < 32) {
                        expected.lo |= (1u << bit);
                    } else {
                        expected.hi |= (1u << (bit - 32));
                    }
                }
            }
        }

        DEBUG_EXPECT_EQ(descriptor_popcount(expected), 24);   // 7 * 3 + 3
        DEBUG_EXPECT_EQ(desc.lo, expected.lo);
        DEBUG_EXPECT_EQ(desc.hi, expected.hi);

        // 抽样复核几个方向的边界位，确保不是两侧同错
        DEBUG_EXPECT_TRUE(descriptor_bit(desc, offset_to_bit(1, -3)));    // 16 - 3 = 13 > 0
        DEBUG_EXPECT_TRUE(descriptor_bit(desc, offset_to_bit(3, 3)));     // 48 + 3 > 0
        DEBUG_EXPECT_TRUE(descriptor_bit(desc, offset_to_bit(0, 3)));     // 0 + 3 > 0
        DEBUG_EXPECT_FALSE(descriptor_bit(desc, offset_to_bit(0, -3)));   // 0 - 3 < 0
        DEBUG_EXPECT_FALSE(descriptor_bit(desc, offset_to_bit(-1, 3)));   // -16 + 3 < 0
    }

    // ==========================================================================
    // 位序等价类用例：判据取自 GLSL 定义的结构性质，不拿 CPU 参考实现当真理
    //
    // 为什么单独设这一组：本文件其余的位序用例（bit_order_maps_each_offset 等）
    // 的期望值来自 offset_to_bit，而 offset_to_bit 与 GLSL 的位号公式结构同构
    // （同一 raw 公式、同一中心特判、同一减一映射）。两侧同犯一个位序错时，
    // 那种对拍全绿也发现不了。下面四条改用位序的结构性质做断言，任一侧单独
    // 写错、或两侧同时写错同一处，都会在结构性质上塌陷。
    //
    // 位号公式的出处（include/CV/gpu/shaders/stereo_depth_shader.h，
    // k_stereo_census_glsl 的 main 内）：
    //   int raw_index = (dy + k_census_radius) * k_census_window + (dx + k_census_radius);
    //   if (raw_index == k_census_radius * k_census_window + k_census_radius) continue;
    //   int bit = (raw_index < 24) ? raw_index : (raw_index - 1);
    // 即 k_census_window = 7、k_census_radius = 3、中心 raw = 3 * 7 + 3 = 24。
    // 由此可独立推出三条结构性质：
    //   (1) 行内 dx 加 1 使 raw 加 1；列内 dy 加 1 使 raw 加 7。
    //   (2) raw 在 [0, 23] 原样保留、[24, 48] 减一，故 48 个非中心 raw 恰好
    //       映到 0..47，是一一满射。
    //   (3) 该映射保序，故 bit 随 raw 单调递增。
    // ==========================================================================

    // 邻位关系：同一行相邻两邻居的位号差恒为 1，同一列上下相邻的位号差恒为 7，
    // 唯一例外是跨过中心 raw = 24 的那一对（中心被剔除，间隙处不成立）。
    //
    // 为什么这条能抓住邻域转置：转置会把 raw 换成 (dx + 3) * 7 + (dy + 3)，
    // 于是行内加 1 变成加 7、列内加 1 变成加 1，两条等式同时左右互换。
    // 断言写死"行内差 1、列内差 7"，转置后行内差 7、列内差 1，必然失败。
    // 这条判据不经过任何 CPU 参考实现，纯粹是位号公式的差分性质。
    DEBUG_TEST(census_cpu_reference, bit_order_neighbor_adjacency) {
        int horizontal_pairs = 0;
        int vertical_pairs = 0;

        for (int dy = -k_census_radius; dy <= k_census_radius; ++dy) {
            for (int dx = -k_census_radius; dx < k_census_radius; ++dx) {
                const int raw_left = (dy + k_census_radius) * k_census_window
                                     + (dx + k_census_radius);
                const int raw_right = raw_left + 1;
                // 跨过中心的相邻对：raw 与 raw + 1 之一是中心 24，bit 差不是 1
                if (raw_left == k_center_raw_index || raw_right == k_center_raw_index) {
                    continue;
                }
                DEBUG_EXPECT_EQ(glsl_bit_of_offset(dx + 1, dy) - glsl_bit_of_offset(dx, dy), 1);
                ++horizontal_pairs;
            }
        }

        for (int dx = -k_census_radius; dx <= k_census_radius; ++dx) {
            for (int dy = -k_census_radius; dy < k_census_radius; ++dy) {
                const int raw_top = (dy + k_census_radius) * k_census_window
                                    + (dx + k_census_radius);
                const int raw_bottom = raw_top + k_census_window;
                // 同列上下两点必须落在中心的同一侧：若 raw 区间 (raw_top, raw_bottom]
                // 跨过 24，上点不减去一而下点减去一，位号差退化为 6 而非 7。
                // 这类跨中轴的对（raw 21 -> 28、22 -> 29、23 -> 30、18 -> 25、
                // 19 -> 26、20 -> 27 共 6 对）是减一映射在中心处跳一次的正常结果，
                // 不是位序错误，故排除在等式断言之外。
                const bool both_above = (raw_top > k_center_raw_index);
                const bool both_below = (raw_bottom < k_center_raw_index);
                if (!both_above && !both_below) {
                    continue;
                }
                DEBUG_EXPECT_EQ(glsl_bit_of_offset(dx, dy + 1) - glsl_bit_of_offset(dx, dy), 7);
                ++vertical_pairs;
            }
        }

        // 计数核对：行向 7 行 × 6 对 = 42，中心所在行扣掉夹住 raw 24 的 2 对 = 40；
        // 列向 7 列 × 6 对 = 42，扣掉上述 6 对跨中轴的、以及两端恰为 24 的 2 对，
        // 得 34。这两个数字是"排除项恰好这么多个"的可执行核对：若跳过条件写错
        // （多排或少排），计数立刻对不上。
        DEBUG_EXPECT_EQ(horizontal_pairs, 40);
        DEBUG_EXPECT_EQ(vertical_pairs, 34);
    }

    // 双射与值域：48 个非中心偏移的位号集合恰为 0..47，无重复无空洞；
    // 中心不占位（49 格去 1 得 48 位）。
    //
    // 判据来源：raw 在 [0, 23] 原样、[24, 48] 减一，是 48 个源值到 48 个目标值
    // 的一一映射，故值域必为 0..47。这里同时用 enumerated_bit_of_offset
    // （按遍历顺序数出来的位号）做交叉核对：两条独立路径给出同一张表，
    // 才说明"行优先去中心"这件事被钉住。转置会改变 42/48 个偏移的位号，
    // 交叉核对立刻失败。
    DEBUG_TEST(census_cpu_reference, bit_order_bijection_and_range) {
        bool seen[k_census_bits] = {};
        int assigned = 0;

        for (int dy = -k_census_radius; dy <= k_census_radius; ++dy) {
            for (int dx = -k_census_radius; dx <= k_census_radius; ++dx) {
                if (dx == 0 && dy == 0) {
                    // 中心不占位：遍历计数路径对它返回 -1
                    DEBUG_EXPECT_EQ(enumerated_bit_of_offset(dx, dy), -1);
                    continue;
                }
                const int bit = glsl_bit_of_offset(dx, dy);
                DEBUG_EXPECT_GE(bit, 0);
                DEBUG_EXPECT_LT(bit, k_census_bits);
                // 无重复：每一位只能被一个偏移占用
                DEBUG_EXPECT_FALSE(seen[bit]);
                seen[bit] = true;
                ++assigned;
                // 与按遍历顺序数出来的位号一致（独立于 raw 算术的第二条路径）
                DEBUG_EXPECT_EQ(bit, enumerated_bit_of_offset(dx, dy));
            }
        }

        // 无空洞：0..47 每一位都被占用
        int holes = 0;
        for (int bit = 0; bit < k_census_bits; ++bit) {
            if (!seen[bit]) {
                ++holes;
            }
        }
        DEBUG_EXPECT_EQ(assigned, k_census_bits);
        DEBUG_EXPECT_EQ(holes, 0);
    }

    // 顺序一致性：位号随 raw_index = (dy + 3) * 7 + (dx + 3) 单调递增。
    // 这是"行优先、去中心、减一"的完整定义——比"逐偏移查表"更强，因为
    // 它约束的是位号与窗内遍历顺序的关系，而不是某一对具体数值。
    //
    // 转置后 raw 换成 (dx + 3) * 7 + (dy + 3)，位号相对原 raw 不再单调，
    // 断言必然失败。
    DEBUG_TEST(census_cpu_reference, bit_order_monotonic_in_raw_index) {
        // 按 raw_index 升序收集 (raw, bit) 对，只收非中心
        int previous_raw = -1;
        int previous_bit = -1;
        int checked = 0;

        for (int raw_index = 0; raw_index < k_census_window * k_census_window; ++raw_index) {
            if (raw_index == k_center_raw_index) {
                continue;   // 中心被剔除，不产生位
            }
            const int dy = raw_index / k_census_window - k_census_radius;
            const int dx = raw_index % k_census_window - k_census_radius;
            const int bit = glsl_bit_of_offset(dx, dy);

            // 严格递增：后一个 raw 的位号必须大于前一个
            DEBUG_EXPECT_GT(bit, previous_bit);
            // 增量恒为 1：减一映射在每个非中心 raw 上都只偏移一次
            if (previous_raw >= 0) {
                DEBUG_EXPECT_EQ(bit - previous_bit, 1);
            }
            previous_raw = raw_index;
            previous_bit = bit;
            ++checked;
        }
        DEBUG_EXPECT_EQ(checked, k_census_bits);
        // 首尾钉死：raw 0 是 bit 0，raw 48 是 bit 47
        DEBUG_EXPECT_EQ(glsl_bit_of_offset(-k_census_radius, -k_census_radius), 0);
        DEBUG_EXPECT_EQ(glsl_bit_of_offset(k_census_radius, k_census_radius), k_census_bits - 1);
    }

    // 跨 32 位分界：bit 31 落在 lo（.x），bit 32 落在 hi（.y），且这两个位对应
    // 的邻居在 raw 上相邻（raw 32 与 raw 33，中间不隔中心）。
    //
    // 分界推导：GLSL 写 if (bit < 32) lo_bits |= 1u << bit; else hi_bits |=
    // 1u << (bit - 32); 故 bit 31 是 lo 的最高位、bit 32 是 hi 的最低位。
    // raw 32 -> bit 31、raw 33 -> bit 32，两者 raw 差 1，说明分界正好落在
    // 窗内连续两个邻居之间，没有跳号。
    //
    // 转置后 bit 31 落在 (dx, dy) = (1, 1)，与 raw 32/33 的对应关系全部错位，
    // 断言失败。
    DEBUG_TEST(census_cpu_reference, bit_order_crosses_word_boundary) {
        // 反解 raw 32 / raw 33 对应的偏移：raw = (dy + 3) * 7 + (dx + 3)
        const int lo_raw = 32;
        const int hi_raw = 33;
        const int lo_dy = lo_raw / k_census_window - k_census_radius;
        const int lo_dx = lo_raw % k_census_window - k_census_radius;
        const int hi_dy = hi_raw / k_census_window - k_census_radius;
        const int hi_dx = hi_raw % k_census_window - k_census_radius;

        DEBUG_EXPECT_EQ(glsl_bit_of_offset(lo_dx, lo_dy), 31);   // lo 的最高位
        DEBUG_EXPECT_EQ(glsl_bit_of_offset(hi_dx, hi_dy), 32);   // hi 的最低位
        // 两者在 raw 上相邻，中间不隔中心（中心 raw 24 < 32）
        DEBUG_EXPECT_EQ(hi_raw - lo_raw, 1);
        DEBUG_EXPECT_LT(k_center_raw_index, lo_raw);

        // 具体偏移复核（可从 raw 公式手算）：
        // raw 32 = (1 + 3) * 7 + (1 + 3) -> dy = 1, dx = 1
        DEBUG_EXPECT_EQ(lo_dy, 1);
        DEBUG_EXPECT_EQ(lo_dx, 1);
        // raw 33 = (1 + 3) * 7 + (2 + 3) -> dy = 1, dx = 2
        DEBUG_EXPECT_EQ(hi_dy, 1);
        DEBUG_EXPECT_EQ(hi_dx, 2);

        // 边界两侧的邻居位号必须正好差 1，且分属两个字
        DEBUG_EXPECT_EQ(glsl_bit_of_offset(hi_dx, hi_dy) - glsl_bit_of_offset(lo_dx, lo_dy), 1);
        DEBUG_EXPECT_LT(glsl_bit_of_offset(lo_dx, lo_dy), 32);
        DEBUG_EXPECT_GE(glsl_bit_of_offset(hi_dx, hi_dy), 32);
        // 再往外一位仍在 hi 内，且位号连续：raw 34 -> bit 33
        DEBUG_EXPECT_EQ(glsl_bit_of_offset(3, 1), 33);
        // 往内一位仍在 lo 内，且位号连续：raw 31 -> bit 30
        DEBUG_EXPECT_EQ(glsl_bit_of_offset(0, 1), 30);
    }

    // ==========================================================================
    // GPU 夹具：真实 GL 上下文 + 计算调度器
    // ==========================================================================

    class census_fixture : public ::debug::test::test_fixture {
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
                dispatcher_ = std::make_unique<compute_shader_dispatcher>();
                ready_ = dispatcher_->initialize(device_);
            }
            if (!ready_) {
                std::cout << "[Census 探针] 未初始化，跳过（真空跑）" << std::endl;
            }
        }

        void tear_down() override {
            dispatcher_.reset();
            device_.reset();
            if (context_) {
                context_->shutdown();
            }
            context_.reset();
            reset_gl_bind_state();
        }

        // 未就绪时计一次真空跑并返回 false，用例首行据此提前返回
        bool gl_ready(const char* case_name) {
            if (ready_) {
                return true;
            }
            ++g_vacuous_case_count;
            std::cout << "[Census 探针] " << case_name << " 未初始化，跳过（真空跑）" << std::endl;
            return false;
        }

        // 一次完整对拍：上传灰度 -> dispatch census -> 读回 -> 与 CPU 逐位比对。
        // 返回不一致的位数（0 表示完全一致）；-1 表示 GPU 路径本身失败。
        long long compare_gpu_with_cpu(const std::vector<uint8_t>& gray,
                                       uint32_t width, uint32_t height,
                                       const char* case_name) {
            std::vector<uint32_t> gpu_out;
            if (!run_census(gray, width, height, gpu_out, case_name)) {
                return -1;
            }

            const std::vector<uint32_t> cpu_out = census_reference_image(gray, static_cast<int>(width),
                                                                         static_cast<int>(height));
            long long mismatch_bits = 0;
            long long mismatch_pixels = 0;
            for (size_t i = 0; i < cpu_out.size(); i += 2) {
                const uint32_t lo_xor = cpu_out[i] ^ gpu_out[i];
                const uint32_t hi_xor = cpu_out[i + 1] ^ gpu_out[i + 1];
                if (lo_xor != 0u || hi_xor != 0u) {
                    ++mismatch_pixels;
                    for (int b = 0; b < 32; ++b) {
                        if ((lo_xor & (1u << b)) != 0u) {
                            ++mismatch_bits;
                        }
                        if ((hi_xor & (1u << b)) != 0u) {
                            ++mismatch_bits;
                        }
                    }
                }
            }
            std::cout << "[Census 探针] " << case_name << " 尺寸 " << width << "x" << height
                      << "，像素 " << (width * height) << "，不一致像素 " << mismatch_pixels
                      << "，不一致位 " << mismatch_bits << std::endl;
            return mismatch_bits;
        }

        // 只跑 GPU 侧并读回原始描述子（不参与任何 CPU 比对）。
        // 供"已知图案断言特定位"的用例使用：那些用例的期望位由 GLSL 位号公式
        // 直接给出，不看 CPU 参考实现的输出。
        bool run_census(const std::vector<uint8_t>& gray,
                        uint32_t width, uint32_t height,
                        std::vector<uint32_t>& gpu_out,
                        const char* case_name) {
            std::unique_ptr<texture> src = make_source_texture(*device_, gray, width, height);
            if (!src) {
                std::cout << "[Census 探针] " << case_name << " 源纹理创建失败" << std::endl;
                return false;
            }
            std::unique_ptr<texture> dst = make_census_texture(*device_, width, height);
            if (!dst) {
                std::cout << "[Census 探针] " << case_name << " 输出纹理创建失败" << std::endl;
                return false;
            }

            compute_shader_config config;
            config.shader_source = CV::gpu::shaders::k_stereo_census_glsl;
            config.entry_point = "main";
            config.local_size_x = 16;
            config.local_size_y = 16;
            config.name = "stereo_census";   // 着色器缓存键，同一份源码固定同名
            config.push_constants = {width, height};
            if (!dispatcher_->set_shader(config)) {
                std::cout << "[Census 探针] " << case_name << " set_shader 失败（着色器编译或链接未通过）"
                          << std::endl;
                return false;
            }

            const std::vector<descriptor_binding> bindings = {
                {0, descriptor_type::storage_image, 1, static_cast<uint32_t>(shader_stage::compute)},
                {1, descriptor_type::storage_image, 1, static_cast<uint32_t>(shader_stage::compute)},
            };
            if (!dispatcher_->create_and_bind_descriptor_set(bindings)) {
                std::cout << "[Census 探针] " << case_name << " 描述符集绑定失败" << std::endl;
                return false;
            }
            dispatcher_->bind_storage_image(0, &src);
            dispatcher_->bind_storage_image(1, &dst);
            dispatcher_->set_push_constants(config.push_constants);

            const compute_result result = dispatcher_->dispatch_global(width, height);
            if (!result.is_valid()) {
                std::cout << "[Census 探针] " << case_name << " dispatch 失败："
                          << result.error_message << std::endl;
                return false;
            }
            // image 写 -> 读回链必须同步（项目铁律）
            glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);

            gpu_out.assign(static_cast<size_t>(width) * height * 2, 0u);
            if (!dst->readback_pixels(gpu_out.data(), texture_format::r32g32_uint,
                                      0, 0, width, height)) {
                std::cout << "[Census 探针] " << case_name << " 读回失败" << std::endl;
                return false;
            }
            return true;
        }

        std::unique_ptr<gl_context> context_;
        std::shared_ptr<device> device_;
        std::unique_ptr<compute_shader_dispatcher> dispatcher_;
        bool ready_ = false;
    };

    // 平坦区：描述子必须全 0（邻域无一处比中心亮），GPU 与 CPU 逐位一致
    DEBUG_TEST_F(census_fixture, flat_image_yields_zero_descriptor) {
        if (!gl_ready("flat_image_yields_zero_descriptor")) {
            return;
        }
        const uint32_t width = 32;
        const uint32_t height = 32;
        const std::vector<uint8_t> gray = make_flat(static_cast<int>(width), static_cast<int>(height), 128);
        const long long mismatch = compare_gpu_with_cpu(gray, width, height, "平坦区");
        DEBUG_EXPECT_EQ(mismatch, 0);

        // 额外确认全 0 语义确实成立，而不是两侧同错成非 0
        const census_descriptor center_desc = census_reference_pixel(gray, static_cast<int>(width),
                                                                     static_cast<int>(height), 16, 16);
        DEBUG_EXPECT_EQ(center_desc.lo, 0u);
        DEBUG_EXPECT_EQ(center_desc.hi, 0u);
    }

    // 线性渐变：覆盖大量位组合，检验位序在各方向的一致性
    DEBUG_TEST_F(census_fixture, gradient_image_matches_cpu) {
        if (!gl_ready("gradient_image_matches_cpu")) {
            return;
        }
        const uint32_t width = 48;
        const uint32_t height = 32;
        const std::vector<uint8_t> gray = make_gradient(static_cast<int>(width), static_cast<int>(height));
        const long long mismatch = compare_gpu_with_cpu(gray, width, height, "渐变");
        DEBUG_EXPECT_EQ(mismatch, 0);
    }

    // 棋盘纹理：亮暗交替，检验各方向偏移的位映射
    DEBUG_TEST_F(census_fixture, checker_texture_matches_cpu) {
        if (!gl_ready("checker_texture_matches_cpu")) {
            return;
        }
        const uint32_t width = 40;
        const uint32_t height = 40;
        const std::vector<uint8_t> gray = make_checker(static_cast<int>(width), static_cast<int>(height), 3);
        const long long mismatch = compare_gpu_with_cpu(gray, width, height, "棋盘");
        DEBUG_EXPECT_EQ(mismatch, 0);
    }

    // 硬边缘：跨边缘整列置位，检验严格大于比较在等值/差值边界上的行为
    DEBUG_TEST_F(census_fixture, hard_edge_matches_cpu) {
        if (!gl_ready("hard_edge_matches_cpu")) {
            return;
        }
        const uint32_t width = 32;
        const uint32_t height = 32;
        const std::vector<uint8_t> gray = make_hard_edge(static_cast<int>(width), static_cast<int>(height));
        const long long mismatch = compare_gpu_with_cpu(gray, width, height, "硬边缘");
        DEBUG_EXPECT_EQ(mismatch, 0);
    }

    // 伪随机噪声：任意位组合，是位序错误最容易暴露的图案
    DEBUG_TEST_F(census_fixture, noise_matches_cpu) {
        if (!gl_ready("noise_matches_cpu")) {
            return;
        }
        const uint32_t width = 33;
        const uint32_t height = 29;
        const std::vector<uint8_t> gray = make_noise(static_cast<int>(width), static_cast<int>(height), 20261206u);
        const long long mismatch = compare_gpu_with_cpu(gray, width, height, "噪声");
        DEBUG_EXPECT_EQ(mismatch, 0);
    }

    // 极小图：窗口远大于图像，几乎全部邻域走 clamp 分支——GPU 侧边界语义的
    // 唯一有效护栏（若 GPU 用了 0 填充，此处必然大面积不一致）
    DEBUG_TEST_F(census_fixture, tiny_image_clamp_matches_cpu) {
        if (!gl_ready("tiny_image_clamp_matches_cpu")) {
            return;
        }
        const uint32_t width = 3;
        const uint32_t height = 3;
        std::vector<uint8_t> gray = make_flat(static_cast<int>(width), static_cast<int>(height), 200);
        gray[static_cast<size_t>(1) * width + 1] = 10;   // 中心暗、四周亮：clamp 与 0 填充差异最大
        const long long mismatch = compare_gpu_with_cpu(gray, width, height, "极小图 clamp");
        DEBUG_EXPECT_EQ(mismatch, 0);
    }

    // 非 16 整数倍尺寸：越界线程早退，检验坐标系与写入范围的正确性
    DEBUG_TEST_F(census_fixture, odd_size_matches_cpu) {
        if (!gl_ready("odd_size_matches_cpu")) {
            return;
        }
        const uint32_t width = 37;
        const uint32_t height = 23;
        const std::vector<uint8_t> gray = make_noise(static_cast<int>(width), static_cast<int>(height), 7717u);
        const long long mismatch = compare_gpu_with_cpu(gray, width, height, "奇数尺寸");
        DEBUG_EXPECT_EQ(mismatch, 0);
    }

    // 已知图案逐位断言：只有某个特定邻居亮，GPU 输出的 uvec2 里必须恰好
    // 那一位被置位——期望位由 GLSL 位号公式直接给出，不查 CPU 参考实现的输出。
    //
    // 与 compare_gpu_with_cpu 的区别：对拍只能证明两侧一致，两侧同错时全绿。
    // 这里把"哪一位该亮"写死在断言里，GPU 侧单独写错（含位序转置）必然失败，
    // 与 CPU 侧对不对无关。
    //
    // 探针按 raw = (dy + 3) * 7 + (dx + 3) 手算，覆盖 bit < 32 与 bit >= 32：
    //   (-3, -3) raw 0  -> bit 0   lo 最低位
    //   (0, -3)  raw 3  -> bit 3   窗顶行中列
    //   (-3, 0)  raw 21 -> bit 21  窗左列中行
    //   (1, 1)   raw 32 -> bit 31  lo 最高位（分界内侧）
    //   (2, 1)   raw 33 -> bit 32  hi 最低位（分界外侧）
    //   (0, 3)   raw 45 -> bit 44  窗底行中列
    //   (3, 3)   raw 48 -> bit 47  hi 最高位
    // 其中 (0, -3) 与 (-3, 0) 是一对关键对照：转置会把它们互换（bit 3 与 bit 21），
    // 故这两条断言同时钉住了"行优先"的方向，而不是仅仅钉住"有个 48 位双射"。
    DEBUG_TEST_F(census_fixture, known_pattern_lights_exactly_one_expected_bit) {
        if (!gl_ready("known_pattern_lights_exactly_one_expected_bit")) {
            return;
        }
        const uint32_t width = 9;
        const uint32_t height = 9;
        const int cx = 4;
        const int cy = 4;

        // 逐邻居构造：中心 100，目标邻居 200（更亮），其余 0（更暗）
        const int probe_dx[7] = {-3, 0, -3, 1, 2, 0, 3};
        const int probe_dy[7] = {-3, -3, 0, 1, 1, 3, 3};
        // 期望位由 GLSL 公式手算，不从 offset_to_bit 取
        const int expected_bits[7] = {0, 3, 21, 31, 32, 44, 47};

        for (int i = 0; i < 7; ++i) {
            std::vector<uint8_t> gray = make_flat(static_cast<int>(width), static_cast<int>(height), 0);
            gray[static_cast<size_t>(cy) * width + cx] = 100;
            gray[static_cast<size_t>(cy + probe_dy[i]) * width + (cx + probe_dx[i])] = 200;

            std::vector<uint32_t> gpu_out;
            if (!run_census(gray, width, height, gpu_out, "已知图案")) {
                DEBUG_EXPECT_TRUE(false);   // GPU 路径失败，直接判本用例失败
                return;
            }

            // 只取中心像素的描述子（其余像素受 clamp 与边界影响，不在此断言）
            const size_t slot = (static_cast<size_t>(cy) * width + cx) * 2;
            const uint32_t gpu_lo = gpu_out[slot];
            const uint32_t gpu_hi = gpu_out[slot + 1];
            const int want = expected_bits[i];

            // 恰好一位：整个 48 位描述子的置位数为 1
            int popcount = 0;
            for (int b = 0; b < 32; ++b) {
                if ((gpu_lo & (1u << b)) != 0u) {
                    ++popcount;
                }
                if ((gpu_hi & (1u << b)) != 0u) {
                    ++popcount;
                }
            }
            std::cout << "[Census 探针] 已知图案 偏移(" << probe_dx[i] << "," << probe_dy[i]
                      << ") 期望位 " << want << "，GPU lo=0x" << std::hex << gpu_lo
                      << " hi=0x" << gpu_hi << std::dec << "，置位数 " << popcount << std::endl;
            DEBUG_EXPECT_EQ(popcount, 1);

            // 且就是预期那一位：按 GLSL 的 bit < 32 分界取字
            if (want < 32) {
                DEBUG_EXPECT_EQ(gpu_lo, (1u << want));
                DEBUG_EXPECT_EQ(gpu_hi, 0u);
            } else {
                DEBUG_EXPECT_EQ(gpu_lo, 0u);
                DEBUG_EXPECT_EQ(gpu_hi, (1u << (want - 32)));
            }
        }
    }

} // namespace

int main(int argc, char** argv) {
    ::debug::test::init(&argc, argv);
    const int rc = ::debug::test::run_all_tests();
    std::cout << "[Census 探针] 真空跑 " << g_vacuous_case_count << "/" << k_vacuous_case_total
              << "（N>0 表示本机无可用 GL 上下文，GPU 用例未构成覆盖；纯 CPU 用例不受影响）"
              << std::endl;
    return rc;
}
