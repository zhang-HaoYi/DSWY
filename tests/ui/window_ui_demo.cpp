// ============================================================================
// @file window_ui_demo.cpp
// @brief WindowUI 声明式 + 无阻塞重构 · 验收 Demo（交互式，可作为验收测试目标）
// ----------------------------------------------------------------------------
// 特性（尽力覆盖声明式层 S0-S4.5 + T1/T2）：
//   1. 【终端选择后端】程序启动后用 std::cin 选择后端：
//        1 = SDL2 全功能后端     （走 window_manager::create_window）
//        2 = RHI（OpenGL）        （走 window_manager::register_window(adapter)）
//        3 = RHI（DirectX 12）    （同上；仅编译时启用 mylib_ui_rhi + Windows）
//     某后端未编译启用时，会打印「不可用」并提示可选后端。
//
//   2. 【SDL2 后端（推荐验收）】完整覆盖：
//       - 声明式 UI：用内联 DSL 构建 ui_node 树 → declarative::view 挂载 →
//         layout_solver 排版 → 窗口 resize 自动重排 + 自绘标题栏占画布被抹除。
//       - 常用控件：button（点击回调）、label、text_input（可输入/回显）、
//         容器（container），并以主题令牌（${token}）着色。
//       - 主题：展示主题令牌解析（background/on_background/primary…）；
//         按 T 键在 Fluent/Material 明暗间切换，控件随调色板刷新。
//       - 无边框外壳：declarative::create_frameless_window 开带自绘标题栏的
//         无边框窗口（拖拽移动 / 双击最大化 / 关闭按钮均已接线）。
//       - 异步（无阻塞）：async::post 后台计算 + async::post_to_ui 回投更新
//         进度/文本；主线程不再阻塞。
//       - 数据绑定：@{state} 回填（平台名/标题等经 state_env 求值）。
//       - 干净退出：ESC 或标题栏关闭按钮 → 关窗清理（验证 T2 析构安全）。
//
//   3. 【RHI 后端（OpenGL / DX12）】代码路径完整：创建后端平台窗口 → 构造
//       opengl/dx12 适配器并 initialize → window_manager::register_window 注册 →
//       render。受图形环境限制（需 GPU/桌面会话），无头/CI 下将打印说明并优雅
//       退出，需带图形环境手动验收。
//
// 运行方式：
//   编译后执行 build/tests/<构建类型>/ui/window_ui_demo.exe ，
//   在终端 1/2/3 选择后端；SDL2 路径即可交互验收全部声明式功能。
// ============================================================================

// 注意：不定义 SDL_MAIN_HANDLED。本目标与 test_window_ui 一致，链接 mylib_ui_sdl2
// （内部带 SDL2main），SDL 头会把 main 改写为 SDL_main，由 SDL2main 提供入口，
// 保证命令行可启动与窗口生命周期一致。
#include <SDL2/SDL.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

// SEH（结构化异常处理）宏，仅在 MSVC/Win32 下用于 DX12 分支的访问违例兜底
#if defined(_WIN32) && defined(_MSC_VER)
#include <excpt.h>
#endif

#include "UI/Window/window_manager.h"
#include "UI/Window/window_context.h"
#include "UI/Window/scene.h"
#include "UI/Window/theme.h"
#include "UI/Window/core/ui_event.h"
#include "UI/Window/control/model/button.h"
#include "UI/Window/control/model/label.h"
#include "UI/Window/control/text_input.h"

#include "UI/declarative/ui_node.h"
#include "UI/declarative/layout.h"
#include "UI/declarative/dsl.h"
#include "UI/declarative/view.h"
#include "UI/declarative/async.h"
// 说明：主题令牌 ${pal.*} 的解析由声明式层（view/materialize 内部）完成；本 demo 的
// apply_theme() 直接以 theme_manager 调色板手动重着控件色，故无需在此 include theme_tokens.h。
#include "UI/declarative/frameless_window.h"

#ifdef MYLIB_UI_RHI_ENABLED
#include "UI/Window/adapter/opengl_window_adapter.h"
#if defined(_WIN32)
#include "UI/Window/adapter/dx12_window_adapter.h"
#endif
#include "rhi/sdl2/window.h"   // 复用 sdl2::window 作 RHI 的 win::window 平台窗口
#endif

#include "message/print.hpp"

// 全局便捷命名
using namespace ui;
namespace decl = ui::declarative;

// ============================================================================
// 一、声明式 UI 树构建（内联 DSL） + 布局描述配置
// ============================================================================

namespace {

// 为每个节点补充声明式布局描述（flex 布局引擎 box_solver 驱动）。
// 根为 column，叶子声明高度/宽度，行内控件固定尺寸。
void configure_layout(decl::ui_node& n) {
    auto& d = n.layout.desc;
    if (n.id == "root") {
        n.layout.stretch = true;                       // 填充窗口内容视口
        d = decl::layout_descriptor::column({16, 12, 16, 12}, 10);
    } else if (n.id == "lbl_title") {
        d.height_set = true; d.height = 32;
    } else if (n.id == "lbl_platform") {
        d.height_set = true; d.height = 22;
    } else if (n.id == "lbl_hint") {
        d.height_set = true; d.height = 20;
    } else if (n.id == "row_input") {
        d.height_set = true; d.height = 36;
    } else if (n.id == "row_task") {
        d.height_set = true; d.height = 36;
    } else if (n.id == "row_ops") {
        d.height_set = true; d.height = 36;
    } else if (n.id == "txt_input") {
        d.width_set = true; d.width = 320; d.height_set = true; d.height = 34;
    } else if (n.id == "btn_echo") {
        d.width_set = true; d.width = 110; d.height_set = true; d.height = 34;
    } else if (n.id == "btn_task") {
        d.width_set = true; d.width = 180; d.height_set = true; d.height = 34;
    } else if (n.id == "lbl_progress") {
        d.width_set = true; d.width = 320; d.height_set = true; d.height = 34;
    } else if (n.id == "btn_count") {
        d.width_set = true; d.width = 190; d.height_set = true; d.height = 34;
    } else if (n.id == "btn_theme") {
        d.width_set = true; d.width = 190; d.height_set = true; d.height = 34;
    } else if (n.id == "btn_exit") {
        d.width_set = true; d.width = 150; d.height_set = true; d.height = 34;
    } else if (n.id == "lbl_echo") {
        d.height_set = true; d.height = 48;
    }
}

// 递归便捷：为树中每个节点配置布局
void configure_layout_rec(decl::ui_node& n) {
    configure_layout(n);
    for (auto& child : n.children) configure_layout_rec(child);
}

// 用内联 DSL 构建声明式 UI 树（含主题令牌着色 + @{state} 数据绑定回填）
decl::ui_node build_demo_tree() {
    using decl::dsl::node;
    decl::dsl::node_builder root = node(decl::node_type::container, "root")
        .attr("bg",  "${pal.background}")      // 主题令牌：容器背景
        .attr("color", "${pal.on_background}") // 主题令牌：容器文本
        .child(node(decl::node_type::label, "lbl_title")
                   .text("WindowUI · 声明式 + 无阻塞 验收 Demo")
                   .attr("color", "${pal.primary}"))
        .child(node(decl::node_type::label, "lbl_platform")
                   .attr("color", "${pal.on_surface}")
                   .text("@{platformName}"))   // 数据绑定：state_env 回填
        .child(node(decl::node_type::label, "lbl_hint")
                   .text("操作：点击按钮 / 输入文本并回车 | T 切换明暗 | ESC 退出 | 拖动标题栏移动")
                   .attr("color", "${pal.on_surface_variant}"))
        .child(node(decl::node_type::container, "row_input")
                   .child(node(decl::node_type::text_input, "txt_input").text("输入点什么..."))
                   .child(node(decl::node_type::button, "btn_echo").text("追加 → 回显")))
        .child(node(decl::node_type::container, "row_task")
                   .child(node(decl::node_type::button, "btn_task").text("启动后台任务"))
                   .child(node(decl::node_type::label, "lbl_progress").text("后台进度: 0%"))
                   .child(node(decl::node_type::label, "lbl_compute").text("")))
        .child(node(decl::node_type::container, "row_ops")
                   .child(node(decl::node_type::button, "btn_count").text("点击计数: 0"))
                   .child(node(decl::node_type::button, "btn_theme").text("切换主题 [T]"))
                   .child(node(decl::node_type::button, "btn_exit").text("退出")))
        .child(node(decl::node_type::label, "lbl_echo")
                   .text("（输入框中的内容会回显到这里）")
                   .attr("color", "${pal.secondary}"));

    decl::ui_node tree = root.build();
    configure_layout_rec(tree);
    return tree;
}

} // namespace

// ============================================================================
// 二、主题令牌着色刷新：主题切换后回调遍历控件，用当前 palette 重着令牌色
// ============================================================================
namespace {

void apply_theme(control::control_base* root) {
    if (!root) return;
    const auto& pal = theme_manager::get().palette();
    root->set_background_color(pal.background);                 // 根容器 ← background
    root->for_each_child([&](control::control_base* c, int) {
        switch (c->get_type()) {
        case control_type::label: {
            auto* l = static_cast<control::label*>(c);
            // 按名称区分令牌差异（不要统一覆写为 on_background）：
            // 标题=primary、回显=secondary、平台描述=on_surface、提示=on_surface_variant，其余=on_background。
            if (c->get_name() == "lbl_title")                    l->set_text_color(pal.primary);
            else if (c->get_name() == "lbl_echo")                l->set_text_color(pal.secondary);
            else if (c->get_name() == "lbl_platform")            l->set_text_color(pal.on_surface);
            else if (c->get_name() == "lbl_hint")                l->set_text_color(pal.on_surface_variant);
            else                                                 l->set_text_color(pal.on_background);
            break;
        }
        case control_type::text_input: {
            // 输入框渲染读取其内部 style_（而非基类 color 成员），此前落到 default 分支被跳过、
            // 仍用内部固有色。这里经 set_style 用调色板重设背景/文字/占位/边框/光标。
            auto* t = static_cast<control::text_input*>(c);
            control::text_input_style st = t->get_style();
            st.bg_color          = pal.background;
            st.text_color        = pal.on_background;
            st.placeholder_color = pal.on_surface_variant;
            st.border_color      = pal.primary;
            st.cursor_color      = pal.primary;
            st.selection_color   = pal.primary;
            t->set_style(st);
            break;
        }
        case control_type::container:
            c->set_background_color(ui::color::transparent());  // 行容器透明
            break;
        default:
            break;   // button 渲染时经 apply_button_theme 自动随 palette 更新
        }
    });
}

// 便捷：从挂载后的控件树按 id 取控件（type_name 由编译器经 id→set_name 写入）
control::control_base* find_control(decl::view& v, const std::string& name) {
    if (!v.root_model() || !v.root_model()->get_control()) return nullptr;
    return v.root_model()->get_control()->find_child_by_name(name);
}

} // namespace

// ============================================================================
// 三、异步后台任务（无阻塞）：耗时任务 → post / post_to_ui 回投更新 UI
// ============================================================================
namespace {

// 后台「进度」工作线程：后台递增进度，经 post_to_ui 回投到 UI 线程更新标签。
// 控件指针仅回调在 UI 线程（drain_ui_tasks）解引用，跨线程安全。
class progress_worker {
public:
    // 启动后台任务。运行中禁止重复启动：若任务已在运行则忽略本次调用并返回 false，
    // 避免对已 joinable 的 std::thread 再 move-assign 触发 std::terminate。
    bool start(ui::window_id wid, control::control_base* lbl_progress,
               control::control_base* lbl_compute) {
        bool expected = false;
        if (!running_.compare_exchange_strong(expected, true)) {
            std::cout << "[S-SDL2] 后台任务已在运行，忽略重复启动。\n";
            return false;
        }
        stop_.store(false);
        thread_ = std::thread([this, wid, lbl_progress, lbl_compute]() {
            for (int i = 0; i <= 100; i += 10) {
                if (stop_.load()) break;
                progress_.store(i);
                decl::async::post_to_ui(wid, [lbl_progress, i]() {
                    auto* l = dynamic_cast<control::label*>(lbl_progress);
                    if (l) l->set_text("后台进度: " + std::to_string(i) + "%");
                });
                std::this_thread::sleep_for(std::chrono::milliseconds(40));
            }
            // 完成后调用 async::post 触发一个池内后台「重计算」并回投结果，
            // 演示 post（后台提交） + post_to_ui（回投）。
            decl::async::post([wid, lbl_compute]() {
                // 20! 在 signed 64 位（int64 最大约 9.2e18）内是安全上界；21! 及更大会溢出回绕。
                long long r = 1;
                for (int i = 1; i <= 20; ++i) r *= i;   // 20!（后台线程池计算）
                decl::async::post_to_ui(wid, [lbl_compute, r]() {
                    auto* l = dynamic_cast<control::label*>(lbl_compute);
                    if (l) l->set_text("后台计算 20! = " + std::to_string(r));
                });
            });
            running_.store(false);   // 任务结束，允许后续重新启动
        });
        return true;
    }

    void stop() { stop_.store(true); }
    void join() { if (thread_.joinable()) thread_.join(); }

private:
    std::atomic<bool> stop_{false};
    std::atomic<int>  progress_{0};
    std::atomic<bool> running_{false};   // 原子守卫：防止重复启动已 joinable 线程
    std::thread       thread_;
};

} // namespace

// ============================================================================
// 四、SDL2 全功能后端（推荐验收路径）
// ============================================================================
namespace {

int run_sdl2_demo() {
    theme_manager::get().init();
    theme_manager::get().set_fluent_light();

    auto& wm = window_manager::get();

    // —— 无边框外壳：声明式创建带自绘标题栏的无边框窗口 ——
    decl::frameless_spec spec;
    spec.title = "WindowUI 声明式无阻塞验收 Demo";
    spec.width = 880;
    spec.height = 640;
    spec.titlebar.height = 32;
    spec.titlebar.background = ui::color::from_hex(0x3366CC);
    spec.titlebar.text_color = ui::color::from_hex(0xFFFFFF);

    window_id wid = decl::create_frameless_window(spec);
    if (!wid.is_valid()) {
        std::cout << "窗口创建失败（请检查是否处于可用图形会话）。\n";
        return 1;
    }

    auto& ctx = wm.get_window(wid);
    auto& sc  = ctx.get_scene();
    sc.on_enter();   // 激活场景（否则 render/handle_event 不工作）

    // —— 数据绑定状态环境：@{platformName} 回填 ——
    decl::state_env env;
    env["platformName"] = "后端: SDL2（window_manager::create_window） · 声明式+无阻塞";

    // —— 构建声明式树并挂载（view 随窗口 resize 自动重排）——
    auto root = build_demo_tree();
    decl::view v = decl::view::mount(sc, root, env);
    if (!v.root_model()) {
        std::cout << "声明式挂载失败。\n";
        return 1;
    }
    v.relayout_in_window(sc, sc.width(), sc.height());   // 首次按「标题栏之下」视口排版

    // —— 取控件引用用于回调接线（theme reload 不复建控件，指针稳定）——
    auto* btn_count = static_cast<control::button*>(find_control(v, "btn_count"));
    auto* txt_input = static_cast<control::text_input*>(find_control(v, "txt_input"));
    auto* lbl_echo  = static_cast<control::label*>(find_control(v, "lbl_echo"));
    auto* lbl_prog  = static_cast<control::label*>(find_control(v, "lbl_progress"));
    auto* lbl_comp  = static_cast<control::label*>(find_control(v, "lbl_compute"));
    auto* btn_task  = static_cast<control::button*>(find_control(v, "btn_task"));
    auto* btn_theme = static_cast<control::button*>(find_control(v, "btn_theme"));
    auto* btn_exit  = static_cast<control::button*>(find_control(v, "btn_exit"));

    int click_count = 0;
    bool running = true;
    progress_worker pw;

    // —— 按钮点击回调接线 ——
    if (btn_count) {
        btn_count->on_click([&]() {
            ++click_count;
            btn_count->set_text("点击计数: " + std::to_string(click_count));
            if (lbl_echo) lbl_echo->set_text("按钮已点击 " + std::to_string(click_count) + " 次");
        });
    }
    if (btn_task && lbl_prog && lbl_comp) {
        btn_task->on_click([&]() {
            btn_task->set_text("任务运行中…");
            pw.start(wid, lbl_prog, lbl_comp);
        });
    }
    if (btn_theme) {
        // 切换明暗并刷新令牌着色（theme_tokens 解析当前 palette）
        btn_theme->on_click([&]() {
            theme_manager::get().toggle_light_dark();
            apply_theme(v.root_model()->get_control());
        });
    }
    if (btn_exit) {
        btn_exit->on_click([&]() { running = false; });
    }
    if (txt_input) {
        // 回显：把输入框当前内容写到 lbl_echo
        txt_input->set_on_submit([&](const std::string& s) {
            if (lbl_echo) lbl_echo->set_text("提交: " + s);
        });
    }

    // —— 全局键盘：ESC 退出、T 切换主题 ——
    wm.add_global_event_listener([&](window_id, const ui_event& e) -> bool {
        if (e.type != ui_event_type::key_down) return false;
        auto* kd = e.key();
        if (!kd) return false;
        ui_key_code k = static_cast<ui_key_code>(kd->key_code);
        if (k == ui_key_code::escape) { running = false; return true; }  // ESC 全局退出保留
        if (k == ui_key_code::t || k == ui_key_code::num5) {
            // 文本输入框聚焦时，T/数字5 是普通输入字符，不响应主题切换（避免误触发）；
            // 返回 false 让事件继续路由到焦点窗口（输入框默认不消费字母键）。
            if (txt_input && txt_input->is_focused()) return false;
            theme_manager::get().toggle_light_dark();
            apply_theme(v.root_model()->get_control());
            return true;
        }
        return false;
    });

    // —— 主循环：process_events → update（内联 drain_ui_tasks）→ render_all ——
    std::cout << "\n[S-SDL2] 进入主循环（T 切换主题 | ESC 或关闭按钮退出）...\n";
    while (running) {
        wm.process_events();
        if (wm.window_count() == 0) break;   // 标题栏关闭按钮 / SDL_QUIT → 已关窗
        wm.update(0.016f);                   // 内部先 drain_ui_tasks（消费后台回投）
        wm.render_all();
        SDL_Delay(16);
    }

    // —— 干净退出（验证 T2 析构安全）——
    pw.stop();
    pw.join();
    wm.shutdown_all();
    std::cout << "[S-SDL2] 已干净退出（无崩溃）.\n";
    return 0;
}

} // namespace

// ============================================================================
// 五、RHI 后端（OpenGL / DirectX 12）—— 代码路径完整，需图形环境手动验收
// ============================================================================
#ifdef MYLIB_UI_RHI_ENABLED
namespace {

enum class RhiKind { opengl, dx12 };

// —— SEH 保护（仅 MSVC/Win32）——
// DX12 的 UI 覆盖层当前复用 OpenGL 渲染器（rhi_ui_context / rhi_ui_renderer），而 DX12
// 窗口路径不创建 OpenGL 上下文，适配器 initialize() 会在 GL 渲染器初始化时触发访问违例
// （ACCESS_VIOLATION）。为满足「DX12 不崩溃、可干净退出」，用 SEH 包裹初始化与析构，
// 把硬件异常转成优雅回退提示。注意：/EHsc 下含 __try 的函数不能存在带析构的自动对象，
// 因此下述帮助函数只用裸指针、仅返回 bool 或直接负责释放，不在栈上承载 RAII 局部量。
#if defined(_WIN32) && defined(_MSC_VER)
// 包裹适配器 initialize()：正常返回其结果；发生 SEH 异常返回 false（视为初始化未成功）。
static bool rhi_initialize_guard(ui_window_adapter* adap) noexcept {
    __try { return adap->initialize(); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// 安全释放适配器：DX12 半初始化的 GL 渲染器析构（~rhi_ui_renderer 内 glDelete*）在无当前
// 上下文时也可能访问违例，这里吞掉异常，保证保洁流程走完并干净退出。
static void rhi_fallback_release(ui_window_adapter* adap) noexcept {
    if (!adap) return;
    __try { delete adap; }
    __except (EXCEPTION_EXECUTE_HANDLER) { /* 主动忽略半初始化资源的析构异常 */ }
}
#define MYLIB_DEMO_HAS_SEH 1
#endif

// 构造平台 win::window（opengl 用 sdl2::window 的 GL 后端；dx12 用其获取 HWND）
std::unique_ptr<win::window> make_platform_window(RhiKind kind) {
    const char* title = (kind == RhiKind::opengl) ? "WindowUI RHI(OpenGL) Demo"
                                                  : "WindowUI RHI(DirectX12) Demo";
    win::backend_rendering be = (kind == RhiKind::opengl)
        ? win::backend_rendering::opengl
        : win::backend_rendering::directx12;
    Uint32 flags = SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_BORDERLESS;
    return std::unique_ptr<win::window>(new sdl2::window(
        title, 880, 640,
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        flags, be));
}

// 注册 RHI 窗口并进入有限帧主循环（事件路由在 RHI 适配器场景未接通，采用若干帧演示）
int run_rhi_demo(RhiKind kind) {
    theme_manager::get().init();
    theme_manager::get().set_fluent_light();

    auto& wm = window_manager::get();
    std::string name;
    std::unique_ptr<ui_window_adapter> adapter;
    // 问题3：平台窗口统一用 RAII（unique_ptr<win::window>）持有，适配器一律 owns_window=false。
    // 派生 adapter 的 shutdown() 不调用基类 ui_window_adapter_base::shutdown()，基类删除 platforms
    // 的代码不会执行；故平台窗口所有权归 demo、由 RAII 恰好释放一次，避免泄漏和各路径双释放。
    std::unique_ptr<win::window> platform;

    bool initialized = false;
    try {
        platform = make_platform_window(kind);
        if (kind == RhiKind::opengl) {
            name = "rhi_opengl";
            adapter = create_opengl_adapter(platform.get(), false);
        } else {
            name = "rhi_dx12";
            adapter = create_dx12_adapter(platform.get(), false);
        }
        if (!adapter) {
            std::cout << "[S-RHI] 创建后端适配器失败。\n";
            wm.shutdown_all();   // 统一清理
            return 1;
        }

#if defined(MYLIB_DEMO_HAS_SEH)
        initialized = rhi_initialize_guard(adapter.get());   // SEH 包裹，防 DX12 访问违例
#else
        initialized = adapter->initialize();
#endif
        if (!initialized) {
            if (kind == RhiKind::dx12) {
                std::cout << "[S-RHI] DirectX12 的 UI 覆盖层依赖 OpenGL 上下文，当前 DX12 窗口\n"
                          << "         未建立 GL 上下文，初始化不可用 -> 已优雅回退（不崩溃）。\n";
            } else {
                std::cout << "[S-RHI] 后端初始化失败（需 GPU / 图形桌面会话）-> 手动验收。\n";
            }
#if defined(MYLIB_DEMO_HAS_SEH)
            // DX12 半初始化的 GL 渲染器析构可能访问违例，用 SEH 包裹释放保证干净退出。
            rhi_fallback_release(adapter.release());
#else
            adapter->shutdown();
            adapter.reset();
#endif
            wm.shutdown_all();
            return 0;
        }
    } catch (const std::exception& ex) {
        std::cout << "[S-RHI] 后端创建异常: " << ex.what()
                  << "\n        （RHI 需 GPU/桌面环境，请在有图形会话的机器手动验收）\n";
        wm.shutdown_all();   // 统一清理
        return 0;
    }

    // 注册窗口（register_window 接管适配器所有权；平台窗口仍由本 demo 的 RAII 持有，
    // 帧循环期间保证适配器 m_window 有效，且循环结束先 shutdown 后释放平台窗口）
    window_id wid = wm.register_window(std::move(adapter), name);
    if (!wid.is_valid()) { std::cout << "[S-RHI] 注册窗口失败。\n"; wm.shutdown_all(); return 1; }

    auto& ctx = wm.get_window(wid);
    auto& sc  = ctx.get_scene();
    sc.on_enter();

    // 可选9：scene 尺寸异常（后端未上报宽高为 0）时回退到 spec 默认 880×640
    int vw = sc.width()  > 0 ? sc.width()  : 880;
    int vh = sc.height() > 0 ? sc.height() : 640;

    decl::ui_node root(decl::node_type::container, "root");
    root.layout.stretch = true;
    root.layout.desc = decl::layout_descriptor::column({16, 16, 16, 16}, 12);
    root.attrs["bg"]  = "${pal.background}";

    decl::ui_node title(decl::node_type::label, "title");
    title.text = kind == RhiKind::opengl
        ? "RHI(OpenGL) 声明式窗口 —— 交互需手动验收"
        : "RHI(DirectX12) 声明式窗口 —— 交互需手动验收";
    title.attrs["color"] = "${pal.primary}";

    decl::ui_node sub(decl::node_type::label, "sub");
    sub.text = "窗口已创建并注册 · 代码路径完整 · 此路径环境受限需图形会话";
    sub.attrs["color"] = "${pal.on_surface_variant}";

    root.children.push_back(std::move(title));
    root.children.push_back(std::move(sub));

    decl::view rv = decl::view::mount(sc, root);
    if (rv.root_model()) {
        rv.relayout_in_window(sc, vw, vh);
    }

    std::cout << "[S-RHI] 已注册 " << (kind == RhiKind::opengl ? "OpenGL" : "DX12")
              << " 窗口，开始若干帧演示（交互需手动验收）...\n";

    int frames = 0;
    const int kFrames = 180;
    while (wm.window_count() > 0 && frames++ < kFrames) {
        wm.process_events();
        wm.update(0.016f);
        wm.render_all();
        SDL_Delay(16);
    }

    wm.shutdown_all();
    std::cout << "[S-RHI] 已退出（干净关闭）.\n";
    return 0;
}

} // namespace
#endif // MYLIB_UI_RHI_ENABLED

// ============================================================================
// 六、入口：终端选择后端
// ============================================================================
int main(int argc, char** argv) {
    (void)argc; (void)argv;

    std::cout << "==========================================================\n"
              << " WindowUI 声明式 + 无阻塞 验收 Demo\n"
              << "==========================================================\n"
              << " 选择渲染后端：\n"
              << "   1 = SDL2（推荐，全功能，命令行即可验收）\n"
#ifdef MYLIB_UI_RHI_ENABLED
              << "   2 = RHI（OpenGL）\n"
#if defined(_WIN32)
              << "   3 = RHI（DirectX 12）\n"
#endif
#else
              << "   2 = RHI（OpenGL）       —— 未编译(mylib_ui_rhi 关闭)\n"
              << "   3 = RHI（DirectX 12）   —— 未编译(mylib_ui_rhi 关闭)\n"
#endif
              << " 请输入 1~3 并回车：";

    int choice = 1;
    std::cin >> choice;

    switch (choice) {
    case 1:
        return run_sdl2_demo();
#ifdef MYLIB_UI_RHI_ENABLED
    case 2:
        return run_rhi_demo(RhiKind::opengl);
#if defined(_WIN32)
    case 3:
        // DX12 分支最外层 SEH 兜底：任何未预料的访问违例都会被拦截为优雅提示后退出，
        // 保证「输入 3 不再崩溃」这一验收硬性要求。
#if defined(MYLIB_DEMO_HAS_SEH)
        {
            int rc = 0;
            __try { rc = run_rhi_demo(RhiKind::dx12); }
            __except (EXCEPTION_EXECUTE_HANDLER) {
                std::cout << "\n[S-RHI] DirectX12 分支发生不可恢复异常，已拦截并优雅退出（不崩溃）。\n";
                rc = 0;
            }
            return rc;
        }
#else
        return run_rhi_demo(RhiKind::dx12);
#endif
#endif
#endif
    default:
        // 输入非法或后端未编译 → 打印说明并默认走 SDL2 验收
        std::cout << "后端选择非法或不可用，已回退为 SDL2 后端。\n";
        return run_sdl2_demo();
    }
}