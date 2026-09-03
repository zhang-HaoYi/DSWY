// ============================================================================
// @file test_frameless_window.cpp
// @brief 声明式无边框窗口外壳 + RHI 窗口属性测试（S4.5 阶段）
//
// 测试场景：
//   1. make_ui_config：frameless_spec → ui_config 映射正确（borderless /
//      custom_titlebar / opacity / fullscreen / resizable / title / size / position）；
//   2. 默认 spec 合理（标题栏高度 32、阴影、可拖拽、双击最大化、is_main）；
//   3. 位置 -1 = 居中传递；
//   4. make_window_theme：frameless_spec → window_theme（标题栏高度/开关/颜色、
//      透明度、阴影、borderless）；
//   5. rhi_ui_context 窗口属性：无真实窗口时 setter 不崩溃、getters 返回缓存值。
//
// 纯逻辑为主，无需真实图形窗口；rhi 部分仅在链接到 mylib_ui_rhi 时启用。
// ============================================================================

#include <debug/test.hpp>

#include "UI/declarative/frameless_window.h"

#ifdef MYLIB_UI_RHI_ENABLED
#include "UI/Window/backend/rhi/rhi_ui_context.h"
#endif

using namespace ui;

// ============================================================
// 测试 1: make_ui_config —— frameless_spec → ui_config 映射
// ============================================================
DEBUG_TEST(frameless, make_ui_config_maps_fields) {
    ui::declarative::frameless_spec spec;
    spec.title = "Editor";
    spec.width = 1200;
    spec.height = 800;
    spec.x = 40;
    spec.y = 60;
    spec.resizable = false;
    spec.opacity = 0.85f;
    spec.fullscreen = true;
    spec.titlebar.enabled = false;      // 关闭自绘标题栏

    auto cfg = ui::declarative::make_ui_config(spec);

    // 基础：标题 / 尺寸 / 位置
    DEBUG_EXPECT_STREQ(cfg.title.c_str(), "Editor");
    DEBUG_EXPECT_EQ(cfg.width, 1200);
    DEBUG_EXPECT_EQ(cfg.height, 800);
    DEBUG_EXPECT_EQ(cfg.x, 40);
    DEBUG_EXPECT_EQ(cfg.y, 60);

    // 无边框核心语义恒为 true
    DEBUG_EXPECT_TRUE(cfg.borderless);
    // 自绘标题栏跟随 spec
    DEBUG_EXPECT_FALSE(cfg.custom_titlebar);
    // 窗口壳
    DEBUG_EXPECT_FALSE(cfg.resizable);
    DEBUG_EXPECT_TRUE(cfg.fullscreen);
    DEBUG_EXPECT_FLOAT_EQ(cfg.opacity, 0.85f, 1e-4f);
}

// ============================================================
// 测试 2: 默认 spec 合理
// ============================================================
DEBUG_TEST(frameless, default_spec_reasonable) {
    ui::declarative::frameless_spec spec;

    // 标题栏：默认开启、高 32、可拖拽、双击最大化
    DEBUG_EXPECT_TRUE(spec.titlebar.enabled);
    DEBUG_EXPECT_EQ(spec.titlebar.height, 32);
    DEBUG_EXPECT_TRUE(spec.titlebar.draggable);
    DEBUG_EXPECT_TRUE(spec.titlebar.double_click_maximize);

    // 阴影默认开启
    DEBUG_EXPECT_TRUE(spec.shadow_enabled);
    DEBUG_EXPECT_EQ(spec.shadow_radius, 8);

    // 尺寸 / 可缩放
    DEBUG_EXPECT_EQ(spec.width, 800);
    DEBUG_EXPECT_EQ(spec.height, 600);
    DEBUG_EXPECT_TRUE(spec.resizable);

    // 首窗焦点语义默认开启
    DEBUG_EXPECT_TRUE(spec.is_main);
}

// ============================================================
// 测试 3: 位置 -1（居中）原样传入 ui_config
// ============================================================
DEBUG_TEST(frameless, position_center_defaults) {
    ui::declarative::frameless_spec spec;   // x = y = -1
    auto cfg = ui::declarative::make_ui_config(spec);
    DEBUG_EXPECT_EQ(cfg.x, -1);
    DEBUG_EXPECT_EQ(cfg.y, -1);
}

// ============================================================
// 测试 4: make_window_theme —— frameless_spec → window_theme
// ============================================================
DEBUG_TEST(frameless, make_window_theme_maps_titlebar) {
    ui::declarative::frameless_spec spec;
    spec.titlebar.enabled = true;
    spec.titlebar.height = 40;
    spec.titlebar.draggable = false;
    spec.titlebar.double_click_maximize = false;
    spec.titlebar.background = ui::color::from_hex(0x112233);
    spec.titlebar.text_color = ui::color::from_hex(0xEEEEEE);
    spec.opacity = 0.9f;
    spec.shadow_enabled = false;
    spec.shadow_radius = 4;

    ui::window_theme base;               // 空基准主题
    base.border_width = 2;               // 验证「保留 base 其余字段」
    auto wt = ui::declarative::make_window_theme(spec, base);

    // 标题栏映射
    DEBUG_EXPECT_TRUE(wt.titlebar.enabled);
    DEBUG_EXPECT_EQ(wt.titlebar.height, 40);
    DEBUG_EXPECT_FALSE(wt.titlebar.draggable);
    DEBUG_EXPECT_FALSE(wt.titlebar.double_click_maximize);
    DEBUG_EXPECT_TRUE(wt.titlebar.background == ui::color::from_hex(0x112233));
    DEBUG_EXPECT_TRUE(wt.titlebar.text_color == ui::color::from_hex(0xEEEEEE));

    // 壳映射
    DEBUG_EXPECT_FALSE(wt.shadow_enabled);
    DEBUG_EXPECT_EQ(wt.shadow_radius, 4);
    DEBUG_EXPECT_FLOAT_EQ(wt.opacity, 0.9f, 1e-4f);
    DEBUG_EXPECT_TRUE(wt.borderless);

    // base 其余字段被保留
    DEBUG_EXPECT_EQ(wt.border_width, 2);
}

// ============================================================
// 补充 ①: 非法 spec 处理 —— 宽高≤0 兜底默认 / opacity 越界夹取 [0,1] /
//          titlebar disabled 仍保留 height 字段
//  (S4.5 映射做防御：把 0/负尺寸与越界透明度夹取到合法区间再透传下游)
// ============================================================
DEBUG_TEST(frameless, illegal_spec_sanitized) {
    ui::declarative::frameless_spec spec;
    spec.width = 0;                // 非法：宽度 ≤ 0
    spec.height = -5;              // 非法：高度 ≤ 0
    spec.opacity = 2.0f;           // 非法：透明度 > 1
    spec.titlebar.enabled = false; // 关闭自绘标题栏

    // ui_config：宽/高 ≤0 兜底为默认 800×600；opacity 越界夹取 [0,1]
    auto cfg = ui::declarative::make_ui_config(spec);
    DEBUG_EXPECT_EQ(cfg.width, 800);
    DEBUG_EXPECT_EQ(cfg.height, 600);
    DEBUG_EXPECT_FLOAT_EQ(cfg.opacity, 1.0f, 1e-4f);
    DEBUG_EXPECT_FALSE(cfg.custom_titlebar);

    // 负透明度同样被夹取到 0
    spec.opacity = -0.5f;
    cfg = ui::declarative::make_ui_config(spec);
    DEBUG_EXPECT_FLOAT_EQ(cfg.opacity, 0.0f, 1e-4f);

    // window_theme：titlebar 关闭但 height 仍保留 spec 值；opacity 同样夹取 [0,1]
    ui::window_theme base;
    spec.opacity = 2.0f;
    auto wt = ui::declarative::make_window_theme(spec, base);
    DEBUG_EXPECT_FALSE(wt.titlebar.enabled);
    DEBUG_EXPECT_EQ(wt.titlebar.height, 32);
    DEBUG_EXPECT_FLOAT_EQ(wt.opacity, 1.0f, 1e-4f);
}

// ============================================================
// 补充 ②: 映射同态/单调 —— spec 字段切换 → 输出逐字段联动
// ============================================================
DEBUG_TEST(frameless, mapping_homomorphism_toggles) {
    ui::declarative::frameless_spec on_spec;
    on_spec.titlebar.enabled = true;
    on_spec.resizable = true;
    on_spec.shadow_enabled = true;
    on_spec.fullscreen = false;

    ui::declarative::frameless_spec off_spec = on_spec;
    off_spec.titlebar.enabled = false;
    off_spec.resizable = false;
    off_spec.shadow_enabled = false;
    off_spec.fullscreen = true;

    auto on_cfg  = ui::declarative::make_ui_config(on_spec);
    auto off_cfg = ui::declarative::make_ui_config(off_spec);

    // borderless 恒真（无边框核心语义），不随 spec 变化
    DEBUG_EXPECT_TRUE(on_cfg.borderless);
    DEBUG_EXPECT_TRUE(off_cfg.borderless);
    // custom_titlebar 随 titlebar.enabled 单调联动
    DEBUG_EXPECT_TRUE(on_cfg.custom_titlebar);
    DEBUG_EXPECT_FALSE(off_cfg.custom_titlebar);
    // resizable / fullscreen 直映
    DEBUG_EXPECT_TRUE(on_cfg.resizable);
    DEBUG_EXPECT_FALSE(off_cfg.resizable);
    DEBUG_EXPECT_FALSE(on_cfg.fullscreen);
    DEBUG_EXPECT_TRUE(off_cfg.fullscreen);

    // window_theme 同态（shadow_enabled 联动；borderless 恒真）
    ui::window_theme base;
    auto on_wt  = ui::declarative::make_window_theme(on_spec, base);
    auto off_wt = ui::declarative::make_window_theme(off_spec, base);
    DEBUG_EXPECT_TRUE(on_wt.shadow_enabled);
    DEBUG_EXPECT_FALSE(off_wt.shadow_enabled);
    DEBUG_EXPECT_TRUE(on_wt.borderless);
    DEBUG_EXPECT_TRUE(off_wt.borderless);
}

// ============================================================
// 测试 5: rhi_ui_context 窗口属性 —— 无真实窗口亦安全、getters 返回缓存
// ============================================================
#ifdef MYLIB_UI_RHI_ENABLED
DEBUG_TEST(frameless, rhi_context_window_props_safe_no_window) {
    ui::rhi_ui_context ctx;

    // 无真实窗口：setter 仅记录缓存，不崩溃；getters 读回缓存
    ctx.set_position(100, 120);
    int px = 0, py = 0;
    ctx.get_position(px, py);
    DEBUG_EXPECT_EQ(px, 100);
    DEBUG_EXPECT_EQ(py, 120);

    ctx.set_min_size(320, 240);
    ctx.set_max_size(1920, 1080);
    ctx.set_fullscreen(false);
    ctx.set_always_on_top(false);
    ctx.set_borderless(true);
    ctx.minimize();                          // 无窗口 → 安全空转，不崩溃
    DEBUG_EXPECT_EQ(ctx.get_native_window_id(), 0u);

    ctx.set_opacity(0.5f);
    DEBUG_EXPECT_FLOAT_EQ(ctx.get_opacity(), 0.5f, 1e-4f);

    // 既有 set_size 更新尺寸（渲染器未初始化时仅改缓存）
    ctx.set_size(640, 480);
    DEBUG_EXPECT_EQ(ctx.get_width(), 640);
    DEBUG_EXPECT_EQ(ctx.get_height(), 480);
}

DEBUG_TEST(frameless, rhi_set_opacity_clamps_no_window) {
    ui::rhi_ui_context ctx;
    // 无外部窗口：set_opacity 对越界值做 [0,1] 夹取后写缓存，getter 读回夹取值
    ctx.set_opacity(-0.5f);
    DEBUG_EXPECT_FLOAT_EQ(ctx.get_opacity(), 0.0f, 1e-4f);
    ctx.set_opacity(1.8f);
    DEBUG_EXPECT_FLOAT_EQ(ctx.get_opacity(), 1.0f, 1e-4f);
    // 合法值原样
    ctx.set_opacity(0.75f);
    DEBUG_EXPECT_FLOAT_EQ(ctx.get_opacity(), 0.75f, 1e-4f);
}
#endif

// ============================================================
// 主函数
// ============================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}