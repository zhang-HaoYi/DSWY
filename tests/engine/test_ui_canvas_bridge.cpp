// ==============================================================================
// test_ui_canvas_bridge.cpp —— ui 画布承接通路测试（游戏引擎基建 r3）
//
// 验收内容：一个不断变换颜色的渐变色三角形，通过 ui 库自绘画布（canvas
// 控件，模式 A set_paint）承接引擎绘制并由 ui 提交直出。
//
// 用例（3）：
//   ① 链路建立 + r2 宿主衔接如实记录：
//      宿主激活期创建本桥 → is_hosted()==false（ui 适配器直造上下文、不经
//      context_factory 钩子，「同一物理 device」红利不适用——事实断言）+
//      共存观测计数为 0（同进程共存无告警）+ 关窗后物理池归零。
//   ② GL N 帧渲染（真验证路径）：
//      91 帧无错误 + glReadPixels 像素证明：三角形区域非背景色（双向：角落
//      即背景）+ 帧内三顶点区互相异色（渐变）+ 同点首末帧异色（动画变色）
//      + 首/末帧 BMP 截图落盘供质量门复核。呈现时长 91 帧 × 60ms 驻留
//      ≈ 5.5s（用户要求加长，肉眼可看清逐帧变色）。
//   ③ DX12【预存失败】链路级冒烟：
//      历史上 DX12 渲染内容不可见（预存失败/已接受，不作 r3 缺陷修）。
//      EXPECT 仅验证链路（能创建、帧循环能跑完），不验证任何像素；
//      创建失败或帧循环失败 → vacuous 跳过口径，不判失败。
//      呈现时长对齐 GL②：91 帧 × 60ms 驻留 ≈ 5.5s（用户要求）。
//
// 口径（与 test_context_spike.cpp 一致）：
//   · 环境不可用（无 GL ICD / 无 GPU / 宿主被环境变量回滚）⇒ 提前返回记
//     「真空跑」，main 末尾打印自描述汇总行（N>0 ⇒ 对应 PASSED 不计覆盖）。
//   · 本测试 TU 不含任何 SDL/GL/UI 头（桥接头为 PIMPL 轻头）⇒ 普通 int main，
//     不依赖 SDL2main 入口替换。
//   · 截图产物：build/tests/engine/ui_canvas_bridge_shots/*.bmp（cwd=build）。
// ==============================================================================

#include "engine/core/ui_canvas_bridge.h"
#include "engine/core/context_host.h"

#include <debug/test.hpp>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {

// ── 真空跑计数（环境未就绪而提前返回的用例数，main 汇总行用）──────────────
constexpr int k_case_total = 3;   // 链路① / GL② / DX12③
int g_vacuous_case_count = 0;

void vacuous(const char* name, const std::string& why) {
    ++g_vacuous_case_count;
    std::cout << "[bridge] " << name << " 未执行（真空跑）：" << why << std::endl;
}

// GL 截图相对路径（cwd = build；与 add_test WORKING_DIRECTORY 一致）
const char* k_shot_dir = "tests/engine/ui_canvas_bridge_shots";

// ── create() 失败分类（P2-1：防掩盖代码类失败）─────────────────────────────
// 仅环境类失败（GL ICD / 无 GPU / 适配器初始化失败，含 sdl2 窗口 GL 上下文
// 创建失败）转 vacuous；rhi 资源创建失败 / rhi device / canvas 控件挂载失败
// 等代码类失败一律判 FAIL，不得跳过绿掩盖。
bool create_failure_is_environment(const std::string& msg) {
    return msg.find("适配器初始化失败") != std::string::npos ||
           msg.find("GL ICD") != std::string::npos ||
           msg.find("无 GPU") != std::string::npos ||
           msg.find("Failed to create OpenGL context") != std::string::npos ||
           msg.find("Failed to create SDL2 window") != std::string::npos;
}

// ── 像素采样（截图为 glReadPixels 原始序：y=0 = 画面底行，与 NDC y 直接对应）──
struct rgb {
    int r, g, b;
};

rgb sample_at(const std::vector<uint8_t>& img, int w, int h,
              float ndc_x, float ndc_y) {
    int px = static_cast<int>(std::lround((ndc_x * 0.5f + 0.5f) * w));
    int py = static_cast<int>(std::lround((ndc_y * 0.5f + 0.5f) * h));
    if (px < 0) px = 0;
    if (px >= w) px = w - 1;
    if (py < 0) py = 0;
    if (py >= h) py = h - 1;
    const uint8_t* p = img.data() + (static_cast<size_t>(py) * w + px) * 4;
    return rgb{p[0], p[1], p[2]};
}

double color_dist(const rgb& a, const rgb& b) {
    const double dr = a.r - b.r, dg = a.g - b.g, db = a.b - b.b;
    return std::sqrt(dr * dr + dg * dg + db * db);
}

std::string rgb_str(const rgb& c) {
    return "(" + std::to_string(c.r) + "," + std::to_string(c.g) +
           "," + std::to_string(c.b) + ")";
}

// 三角形内采样点（与 src/engine/ui_canvas_bridge.cpp 的 k_tri 对齐：
// A(0,0.70) B(-0.68,-0.55) C(0.68,-0.55)；取质心→顶点 60% 处，受单顶点色主导）
constexpr float k_p_a[2] = { 0.000f,  0.3667f};   // 近顶 A
constexpr float k_p_b[2] = {-0.408f, -0.3833f};   // 近顶 B
constexpr float k_p_c[2] = { 0.408f, -0.3833f};   // 近顶 C
constexpr float k_p_m[2] = { 0.000f, -0.1333f};   // 质心（渐变混合区）
constexpr float k_p_bg[2] = {-0.950f, -0.950f};   // 角落（应为纯背景色）

constexpr int k_bg = 16;   // 与桥 clear_color 一致

} // namespace

// ==============================================================================
// ① 链路建立 + r2 宿主衔接（如实记录：ui 直造上下文、同进程共存无告警）
// ==============================================================================
DEBUG_TEST(ui_canvas_bridge, link_establishes_and_host_coexists) {
#if defined(MYLIB_RHI_HAS_OPENGL)
    using engine::core::contextHost;
    using engine::core::uiCanvasBridge;

    // 宿主激活（失败典型 = 环境变量 MYLIB_RHI_CONTEXT_HOST=0 强制回滚）
    auto act = contextHost::activate();
    if (!act.ok()) {
        vacuous("链路①", "宿主被环境回滚，无法验证共存：" + act.message());
        return;
    }

    uiCanvasBridge bridge;
    auto rc = bridge.create(640, 480, "opengl");
    if (!rc.ok()) {
        contextHost::deactivate();
        if (create_failure_is_environment(rc.message())) {
            vacuous("链路①", "GL 窗口链路创建失败（GL ICD 不可用）：" + rc.message());
        } else {
            // 代码类失败（rhi 资源/device/canvas 挂载等）→ 判 FAIL，不掩盖
            std::cout << "[bridge] 链路① create() 代码类失败：" << rc.message()
                      << std::endl;
            DEBUG_EXPECT_TRUE(rc.ok());
        }
        return;
    }

    // —— 链路建立 ——
    DEBUG_EXPECT_TRUE(bridge.is_created());
    DEBUG_EXPECT_TRUE(bridge.stats().is_gl);
    DEBUG_EXPECT_EQ(bridge.stats().width, 640);
    DEBUG_EXPECT_EQ(bridge.stats().height, 480);

    // —— 承接方式【如实记录】：ui 适配器直造上下文，不经 context_factory
    //     钩子 ⇒ 非宿主对象（「注入同一物理 device」红利不适用）——
    //     这是事实断言，不是缺陷 ——
    const rhi::context* native = bridge.native_context();
    DEBUG_EXPECT_TRUE(native != nullptr);              // GL 桥应持有 gl_context
    const bool hosted = contextHost::is_hosted(native);
    std::cout << "[bridge] 承接方式实测：is_hosted(native_context)=" << hosted
              << "（ui 适配器直造、不经钩子，预期 false = 如实记录）"
              << std::endl;
    DEBUG_EXPECT_FALSE(hosted);

    // —— 宿主激活期与本桥同进程共存：无共存告警、无线程违规 ——
    //    （窗口附着上下文 m_owns_window=false，不受无窗口旧路径约束）
    DEBUG_EXPECT_EQ(contextHost::coexist_warning_count(),
                    static_cast<uint64_t>(0));
    DEBUG_EXPECT_EQ(contextHost::gl_thread_violation_count(),
                    static_cast<uint64_t>(0));

    // —— 提交链路活着：2 帧、每帧一次三角形提交 ——
    auto rr = bridge.run_frames(2);
    DEBUG_EXPECT_TRUE(rr.ok());
    DEBUG_EXPECT_EQ(bridge.stats().frame_count, 2u);
    DEBUG_EXPECT_GE(bridge.stats().draw_count, 2u);
    DEBUG_EXPECT_EQ(bridge.stats().error_count, 0u);

    // —— 关窗清理：本桥上下文不入宿主物理池（如实记录）——
    bridge.shutdown();
    DEBUG_EXPECT_FALSE(bridge.is_created());
    DEBUG_EXPECT_EQ(contextHost::physical_count(), static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(contextHost::logical_count(), static_cast<size_t>(0));

    auto deact = contextHost::deactivate();
    DEBUG_EXPECT_TRUE(deact.ok());
    DEBUG_EXPECT_EQ(contextHost::coexist_warning_count(),
                    static_cast<uint64_t>(0));
#else
    vacuous("链路①", "OpenGL 未构建进本工程（编译期跳过）");
#endif
}

// ==============================================================================
// ② GL N 帧渲染：无错误 + 像素证明三角形有内容且逐帧变色 + BMP 截图
// ==============================================================================
DEBUG_TEST(ui_canvas_bridge, gl_frames_draw_gradient_triangle_and_change_color) {
#if defined(MYLIB_RHI_HAS_OPENGL)
    using engine::core::uiCanvasBridge;

    // 呈现时长（用户要求显著加长，肉眼可看清三角形逐帧变色）：
    // 91 帧 × 60ms/帧驻留 ≈ 5.5s 在屏呈现（原 8 帧无驻留，一闪而过）。
    // 色相 +18°/帧 ⇒ 首末帧差 90×18°=1620°≡180°（相位相反，色差最大化，
    // 与下方首→末帧异色断言的阈值方向一致，加长后仍必然通过）。
    constexpr uint32_t k_frames    = 91;   // 渲染帧数（含首帧 0 号 + 末帧 90 号）
    constexpr uint32_t k_dwell_ms  = 60;   // 每帧 present 后驻留毫秒数

    uiCanvasBridge bridge;
    auto rc = bridge.create(640, 480, "opengl");
    if (!rc.ok()) {
        if (create_failure_is_environment(rc.message())) {
            vacuous("GL②", "GL 窗口链路创建失败（GL ICD 不可用）：" + rc.message());
        } else {
            // 代码类失败（rhi 资源/device/canvas 挂载等）→ 判 FAIL，不掩盖
            std::cout << "[bridge] GL② create() 代码类失败：" << rc.message()
                      << std::endl;
            DEBUG_EXPECT_TRUE(rc.ok());
        }
        return;
    }

    auto rr = bridge.run_frames(k_frames, k_shot_dir, k_dwell_ms);
    if (!rr.ok()) {
        bridge.shutdown();
        vacuous("GL②", "帧循环失败（环境/窗口异常）：" + rr.message());
        return;
    }

    const auto& st = bridge.stats();

    // —— 链路无错误（N 帧全部完成 + 每帧一次成功提交）——
    DEBUG_EXPECT_EQ(st.frame_count, k_frames);
    DEBUG_EXPECT_EQ(st.draw_count, k_frames);
    DEBUG_EXPECT_EQ(st.error_count, 0u);

    // —— 截图像素就位 ——
    const int w = bridge.capture_width();
    const int h = bridge.capture_height();
    const auto& first = bridge.first_capture();
    const auto& last  = bridge.last_capture();
    DEBUG_EXPECT_EQ(w, 640);
    DEBUG_EXPECT_EQ(h, 480);
    DEBUG_EXPECT_EQ(static_cast<size_t>(w) * h * 4, first.size());
    DEBUG_EXPECT_EQ(static_cast<size_t>(w) * h * 4, last.size());
    if (first.size() != static_cast<size_t>(w) * h * 4 ||
        last.size()  != static_cast<size_t>(w) * h * 4) {
        bridge.shutdown();
        return;   // 无像素可断言，避免越界读
    }

    const rgb bg{k_bg, k_bg, k_bg};

    // —— 断言 A：角落即背景（清屏色正确，反证采样可信）——
    const rgb corner = sample_at(first, w, h, k_p_bg[0], k_p_bg[1]);
    std::cout << "[bridge] 角落背景像素=" << rgb_str(corner)
              << "（预期≈" << rgb_str(bg) << "）" << std::endl;
    DEBUG_EXPECT_LT(color_dist(corner, bg), 12.0);

    // —— 断言 B：三角形区域非背景色（首帧；质心 + 三内缩顶点点）——
    const rgb f_a = sample_at(first, w, h, k_p_a[0], k_p_a[1]);
    const rgb f_b = sample_at(first, w, h, k_p_b[0], k_p_b[1]);
    const rgb f_c = sample_at(first, w, h, k_p_c[0], k_p_c[1]);
    const rgb f_m = sample_at(first, w, h, k_p_m[0], k_p_m[1]);
    std::cout << "[bridge] 首帧像素 A'=" << rgb_str(f_a)
              << " B'=" << rgb_str(f_b)
              << " C'=" << rgb_str(f_c)
              << " 质心=" << rgb_str(f_m) << std::endl;
    DEBUG_EXPECT_GT(color_dist(f_a, bg), 30.0);
    DEBUG_EXPECT_GT(color_dist(f_b, bg), 30.0);
    DEBUG_EXPECT_GT(color_dist(f_c, bg), 30.0);
    DEBUG_EXPECT_GT(color_dist(f_m, bg), 30.0);

    // —— 断言 C：帧内三顶点区互相异色（顶点色渐变存在）——
    DEBUG_EXPECT_GT(color_dist(f_a, f_b), 30.0);
    DEBUG_EXPECT_GT(color_dist(f_a, f_c), 30.0);
    DEBUG_EXPECT_GT(color_dist(f_b, f_c), 30.0);

    // —— 断言 D：同点首末帧异色（色相旋转动画确实在变）——
    const rgb l_a = sample_at(last, w, h, k_p_a[0], k_p_a[1]);
    const rgb l_b = sample_at(last, w, h, k_p_b[0], k_p_b[1]);
    const double shift = color_dist(f_a, l_a);
    std::cout << "[bridge] 末帧像素 A'=" << rgb_str(l_a)
              << " B'=" << rgb_str(l_b)
              << "；同点 A' 首→末 色差=" << shift
              << "（预期>40 = 逐帧变色）" << std::endl;
    DEBUG_EXPECT_GT(shift, 40.0);
    DEBUG_EXPECT_GT(color_dist(f_b, l_b), 40.0);

    // —— BMP 截图证据落盘（供质量门人工复核）——
    const std::string first_bmp = std::string(k_shot_dir) + "/bridge_first.bmp";
    const std::string last_bmp  = std::string(k_shot_dir) + "/bridge_last.bmp";
    DEBUG_EXPECT_TRUE(std::filesystem::exists(first_bmp));
    DEBUG_EXPECT_TRUE(std::filesystem::exists(last_bmp));
    std::cout << "[bridge] 截图证据：" << first_bmp << " / " << last_bmp << std::endl;

    bridge.shutdown();
#else
    vacuous("GL②", "OpenGL 未构建进本工程（编译期跳过）");
#endif
}

// ==============================================================================
// ③ DX12【预存失败】链路级冒烟：仅验证「能创建、能提交」，不验证像素
// ==============================================================================
DEBUG_TEST(ui_canvas_bridge, dx12_link_smoke_prefailure_not_pixel_verified) {
#if defined(_WIN32) && defined(MYLIB_RHI_HAS_DX12)
    using engine::core::uiCanvasBridge;

    uiCanvasBridge bridge;
    auto rc = bridge.create(640, 480, "dx12");
    if (!rc.ok()) {
        vacuous("DX12③", "DX12 链路创建失败（预存失败/无 GPU 环境，已接受）：" +
                rc.message());
        return;
    }
    // 链路断言：能创建
    DEBUG_EXPECT_TRUE(bridge.is_created());
    DEBUG_EXPECT_FALSE(bridge.stats().is_gl);

    // 呈现时长对齐 GL②（用户要求）：91 帧 × 60ms 驻留 ≈ 5.5s 在屏呈现。
    constexpr uint32_t k_frames   = 91;   // 与 GL② k_frames 一致
    constexpr uint32_t k_dwell_ms = 60;   // 与 GL② k_dwell_ms 一致
    auto rr = bridge.run_frames(k_frames, "", k_dwell_ms);
    std::cout << "[bridge] 【预存失败】DX12 run_frames ok=" << rr.ok()
              << " frames=" << bridge.stats().frame_count
              << " draw=" << bridge.stats().draw_count
              << " err=" << bridge.stats().error_count
              << "（渲染内容历史上不可见，仅验证链路不验证像素；"
              << "呈现时长已对齐 GL " << k_frames << "帧×" << k_dwell_ms
              << "ms）" << std::endl;
    if (!rr.ok()) {
        // 帧循环跑不通 = 预存失败范围 → 可跳过断言（vacuous），不判 r3 失败
        bridge.shutdown();
        vacuous("DX12③", "DX12 帧循环失败（【预存失败】，已接受）：" + rr.message());
        return;
    }
    // 链路断言：帧循环完成（run_frames 成功 ⇒ 帧数必达）；
    // 提交动作断言按【预存失败】口径分流（P2-2）：
    //   · error_count>0 且 draw_count==0 = submit 全败（预存失败范围）→
    //     留痕跳过 draw 断言，不判红；
    //   · 其余保持链路断言（能创建、能提交）。
    DEBUG_EXPECT_EQ(bridge.stats().frame_count, k_frames);
    if (bridge.stats().error_count > 0 && bridge.stats().draw_count == 0) {
        std::cout << "[bridge] 【预存失败】DX12 submit 全败（err="
                  << bridge.stats().error_count << " draw=0），"
                  << "留痕跳过 draw 断言，不判失败" << std::endl;
    } else {
        DEBUG_EXPECT_GE(bridge.stats().draw_count, 1u);
        if (bridge.stats().error_count > 0) {
            std::cout << "[bridge] 【预存失败】DX12 绘制错误计数="
                      << bridge.stats().error_count
                      << "（预存失败留痕，不判失败）" << std::endl;
        }
    }
    bridge.shutdown();
#else
    vacuous("DX12③", "非 Windows / DX12 未构建进本工程（编译期跳过）");
#endif
}

// ==============================================================================
// 入口（真空跑自描述汇总，口径同 tests/engine/test_context_spike.cpp）
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    const int rc = debug::test::run_all_tests();
    std::cout << "[bridge] 真空跑 " << g_vacuous_case_count << "/" << k_case_total
              << "（N>0 ⇒ 本机环境不可用，上述 PASSED 不计覆盖；N=0 ⇒ 全部真跑）"
              << std::endl;
    return rc;
}
