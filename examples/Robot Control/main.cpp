// ==============================================================================
// examples/Robot Control/main.cpp —— Robot Control 机器人控制系统主程序（T1）
//
// T1 范围（方案 §6）：工程骨架 + 跨进程组播最小闭环 + 3D/2D 混排 spike + 事件冒烟
//
// ── UI 路径（硬约束 C2）───────────────────────────────────────────────────────
//   ui_backend_type::opengl + opengl_window_adapter 帧流程：
//     begin_frame → begin_3d_scene → 3D 绘制 → end_3d_scene
//       → render_ui_overlay → UI 覆盖层 → finish_ui_overlay → render_ui(present+swap)
//   SDL2 仅作窗口/事件与兼容依赖，不启用 sdl2 原生 UI 路径。
//
// ── 事件（方案 §5 风险 2）─────────────────────────────────────────────────────
//   rhi_ui_context::process_events() 是空实现，事件必须**外部推入**：
//   window_manager::process_events() 泵 SDL 事件 → 全局监听器 →
//   rhi_ui_context::dispatch_event() 外推给注册的处理器。
//
// ── 跨进程（硬约束 C3）───────────────────────────────────────────────────────
//   message::node + enable_multicast_discovery(组播地址/端口，来自 config/，
//   缺失用默认 239.255.42.97:14550)；订阅 sim_robot_node 心跳、发布 UI 状态，
//   日志用方案 §4.10 统一格式。
//
// ── 自动化冒烟（--smoke [帧数]）─────────────────────────────────────────────
//   用 SDL_PushEvent 把 鼠标移动/点击/窗口关闭 事件推进**真实事件泵**，
//   走与真实点击完全相同的 route → dispatch_event 链路，跑完自动退出（退出码 0），
//   供无人值守验收；人工点击走的是同一条链路。
// ==============================================================================

// 网络模块（winsock2）必须先于 windows.h/GLEW 引入；LEAN_AND_MEAN 断掉
// windows.h 反向包含 winsock.h 的冲突路径。
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "message/node/node_handle.h"       // ← 必须最先（winsock2 顺序）
#include "network/network.hpp"              // network::init()（网络子系统）
#include "runtime/thread_pool.hpp"          // runtime::get_pool().init()（线程池）

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

#include "UI/Window/adapter/opengl_window_adapter.h"
#include "UI/Window/backend/rhi/rhi_ui_context.h"
#include "UI/Window/core/font_manager.h"
#include "UI/Window/theme.h"              // ui::theme_manager（T3 修复：显式初始化主题）
#include "UI/Window/window_context.h"
#include "UI/Window/window_manager.h"

#include "app_config.h"
#include "package_manager.h"   // 包启动器：--list 扫描 exe 旁 package/（T1）+
                               // --run 拉起包并管理子进程生命周期（T2，方案 §6）
#include "ros_log.h"
#include "net/data_bridge.h"      // T5 数据链路闭环（订阅 → UI 快照回填）
#include "net/data_source.h"      // T5 数据源标记（MOCK / REAL 一键切换）
#include "net/topic_msgs.h"       // T5 话题载荷类型（C4 双轨）
#include "view/scene_view.h"     // T4 中央 3D 视图（orbit 相机 + 九类图层 + 取点）
#include "ui/five_zone_ui.h"      // T3 五区布局装配（数据来自 src/ui/mock_data.h）

#include <SDL2/SDL.h>                       // SDL2：仅窗口/事件依赖（C2）

// 截图（--shot）：把 3D+UI 同帧的后缓冲直接读回写 PNG，不依赖桌面合成，
// 避免被前台全屏应用遮挡导致截屏取证失效。
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include <cstring>
#include <vector>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
#endif

namespace {

using json = nlohmann::json;
using namespace robot_control;

/// 事件类型名（覆盖日志与 UI 覆盖层显示）
const char* event_name(ui::ui_event_type t) {
    switch (t) {
        case ui::ui_event_type::mouse_button_down: return "mouse_button_down";
        case ui::ui_event_type::mouse_button_up:   return "mouse_button_up";
        case ui::ui_event_type::mouse_motion:      return "mouse_motion";
        case ui::ui_event_type::mouse_wheel:       return "mouse_wheel";
        case ui::ui_event_type::mouse_enter:       return "mouse_enter";
        case ui::ui_event_type::mouse_leave:       return "mouse_leave";
        case ui::ui_event_type::key_down:          return "key_down";
        case ui::ui_event_type::key_up:            return "key_up";
        case ui::ui_event_type::text_input:        return "text_input";
        case ui::ui_event_type::focus_gain:        return "focus_gain";
        case ui::ui_event_type::focus_loss:        return "focus_loss";
        case ui::ui_event_type::window_resize:     return "window_resize";
        case ui::ui_event_type::window_close:      return "window_close";
        case ui::ui_event_type::custom:            return "custom";
        case ui::ui_event_type::none:              return "none";
    }
    return "?";
}

/// 输入/链路状态（事件冒烟与覆盖层显示共用）
struct smoke_state {
    int mouse_x = -1;
    int mouse_y = -1;
    long clicks = 0;
    long motion_events = 0;
    std::string last_event = "none";
    long rx_heartbeat = 0;
    long peer_seen = 0;
    std::string last_peer = "-";
};

/// SDL_PushEvent 推入的三类事件（windowID 取真实 SDL 窗口 ID）
void push_smoke_motion(uint32_t window_id, int x, int y) {
    SDL_Event e{};
    e.type = SDL_MOUSEMOTION;
    e.motion.windowID = window_id;
    e.motion.x = x;
    e.motion.y = y;
    e.motion.xrel = 1;
    e.motion.yrel = 1;
    SDL_PushEvent(&e);
}

void push_smoke_down(uint32_t window_id, int x, int y, uint8_t button) {
    SDL_Event down{};
    down.type = SDL_MOUSEBUTTONDOWN;
    down.button.windowID = window_id;
    down.button.button = button;
    down.button.clicks = 1;
    down.button.x = x;
    down.button.y = y;
    SDL_PushEvent(&down);
}

void push_smoke_up(uint32_t window_id, int x, int y, uint8_t button) {
    SDL_Event up{};
    up.type = SDL_MOUSEBUTTONUP;
    up.button.windowID = window_id;
    up.button.button = button;
    up.button.clicks = 1;
    up.button.x = x;
    up.button.y = y;
    SDL_PushEvent(&up);
}

void push_smoke_wheel(uint32_t window_id, int delta) {
    SDL_Event e{};
    e.type = SDL_MOUSEWHEEL;
    e.wheel.windowID = window_id;
    e.wheel.y = delta;                     // >0 = 向上滚（拉近）
    e.wheel.direction = SDL_MOUSEWHEEL_NORMAL;
    SDL_PushEvent(&e);
}

void push_smoke_click(uint32_t window_id, int x, int y) {
    push_smoke_down(window_id, x, y, SDL_BUTTON_LEFT);
    push_smoke_up(window_id, x, y, SDL_BUTTON_LEFT);
}

void push_smoke_close(uint32_t window_id) {
    SDL_Event e{};
    e.type = SDL_WINDOWEVENT;
    e.window.windowID = window_id;
    e.window.event = SDL_WINDOWEVENT_CLOSE;
    SDL_PushEvent(&e);
}

/// 把当前 GL 后缓冲（3D + UI 覆盖层已画完、尚未 swap）读回写 PNG
bool grab_backbuffer_png(const std::string& path, int w, int h) {
    if (w <= 0 || h <= 0) return false;
    // UI present 之后可能残留离屏 FBO 绑定，强制回到默认帧缓冲的后缓冲再读，
    // 否则读到的是离屏目标（实测全白）。
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glReadBuffer(GL_BACK);
    std::vector<unsigned char> px(static_cast<size_t>(w) * h * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());

    // GL 行序自下而上，翻转成 PNG 的自上而下；并把 alpha 强制为不透明 ——
    // 默认帧缓冲的 alpha 位常为 0，原样写出会让 PNG 叠加层全透明（观感全白）。
    std::vector<unsigned char> flipped(px.size());
    const size_t row = static_cast<size_t>(w) * 4;
    for (int y = 0; y < h; ++y) {
        std::memcpy(flipped.data() + static_cast<size_t>(y) * row,
                    px.data() + static_cast<size_t>(h - 1 - y) * row, row);
    }
    for (size_t i = 3; i < flipped.size(); i += 4) {
        flipped[i] = 255;
    }
    const int ok = stbi_write_png(path.c_str(), w, h, 4, flipped.data(),
                                  static_cast<int>(row));
    return ok != 0;
}

} // namespace

// 签名必须为 (int, char**)：SDL.h 会把 main 宏改写为 extern "C" 的 SDL_main，
// 参数匹配才得到 C linkage 符号供 SDL2main.lib 解析（同 大庚剑阵 先例）。
int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif

    // ---- 命令行：--smoke [帧数]（自动事件冒烟，默认 300 帧 ≈ 5s）
    //      --shot <png路径> / --shot-frame <帧号>（3D+UI 同帧截图取证）----
    long smoke_frames = -1;      // <0 = 不自动退出（等真实关窗）
    std::string shot_path;
    long shot_frame = 390;       // 默认落在 T4 取点/图层步骤之后（smoke 420 收尾）
    // 修复轮 2 探针（T4 ④/⑤ 取证，均为示例侧 ①，不影响默认 smoke 序列）：
    bool resize_test = false;    // --resize-test：帧 405/412 真实改窗口尺寸，取证五区重排
    bool dropdown_test = false;  // --dropdown-test：帧 387 点开下拉弹层，取证弹层可读性
    // T5 新增（数据链路闭环取证）：
    bool force_mock = false;     // --mock：一键切回 mock 数据（§4.9 留的开关）
    long stats_every = 60;       // --stats-every <帧>：每 N 帧打一次 RX/分片统计（0=关闭）
    bool inject_home = false;    // --inject-home：无交互时自动下发一次返航点（自动化验收）
    bool list_packages = false;  // --list：扫描 exe 旁 package/ 打印有效包名后即退出（T1）
    std::string run_pkg;         // --run <包名>：定位并拉起包，全部成功才继续进 GUI（T2）
    bool run_arg_bad = false;    // --run 缺包名参数
    // 2 期 T3 新增：--ready-ms <毫秒> 每包启动后存活探测窗口（默认 1500，0=跳过）
    long ready_ms = 1500;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i] ? argv[i] : "";
        if (a == "--smoke") {
            smoke_frames = 420;
            if (i + 1 < argc && argv[i + 1]) {
                const std::string nxt = argv[i + 1];
                if (!nxt.empty() && nxt[0] >= '0' && nxt[0] <= '9') {
                    smoke_frames = std::strtol(nxt.c_str(), nullptr, 10);
                    ++i;
                }
            }
        } else if (a == "--shot" && i + 1 < argc && argv[i + 1]) {
            shot_path = argv[++i];
        } else if (a == "--shot-frame" && i + 1 < argc && argv[i + 1]) {
            shot_frame = std::strtol(argv[++i], nullptr, 10);
        } else if (a == "--resize-test") {
            resize_test = true;
        } else if (a == "--dropdown-test") {
            dropdown_test = true;
        } else if (a == "--mock") {
            force_mock = true;
        } else if (a == "--stats-every" && i + 1 < argc && argv[i + 1]) {
            stats_every = std::strtol(argv[++i], nullptr, 10);
        } else if (a == "--inject-home") {
            inject_home = true;
        } else if (a == "--list") {
            list_packages = true;
        } else if (a == "--run") {
            if (i + 1 < argc && argv[i + 1]) {
                run_pkg = argv[++i];
            } else {
                run_arg_bad = true;
            }
        } else if (a == "--ready-ms" && i + 1 < argc && argv[i + 1]) {
            // 2 期 T3：每包启动后存活探测窗口毫秒数；0 = 跳过存活探测
            ready_ms = std::strtol(argv[++i], nullptr, 10);
            if (ready_ms < 0) ready_ms = 0;
        }
    }
    // 截图默认帧落在 T4 取点/图层步骤之后（390 < 420 收尾），便于一图取证

    // ---- T1（包启动器方案 §6 T1）：--list 扫描 exe 旁 package/ ----
    // 逐目录解析+结构校验 request.json（src/package_manager.h），打印有效包名
    // （每行一个）后即退出 —— 不建窗、不 network::init、不连组播；
    // package/ 不存在 → 空输出、退出 0。
    if (list_packages) {
        const std::vector<std::string> pkgs = robot_control::list_package_names();
        for (const auto& name : pkgs) {
            log_line(name);
        }
        return 0;
    }

    log_info("Robot Control 主程序 T5 启动（rocore）");
#ifdef _WIN32
    log_info(std::string("argv0=") + (argv[0] ? argv[0] : ""));
#endif

    // ---- T2（包启动器方案 §6 T2）：--run <包名> ----
    // 定位/校验（D8）→ packages[] 链式展开（D4 子先父后、环即中止）→ models
    // 存在性（D8 仅告警）→ 逐包启动（D6：exe 直启 / python venv+装依赖+启 entry）
    // → 全部成功才继续进 GUI；任一步失败：回收已启动子进程 + 非零退出 + 不建窗。
    // launcher 是 RAII：后续任何 return（network::init 失败、建窗失败…）以及正常
    // 收尾，都会经析构/shutdown 回收全部子进程（D5）。
    robot_control::package_launcher launcher;
    if (run_arg_bad) {
        log_info("--run 缺少包名参数（可用 --list 查看有效包名）");
        return 1;
    }
    if (!run_pkg.empty()) {
        // 2 期 T3：--ready-ms 传入 launcher（默认 1500ms；0 = 跳过存活探测）
        launcher.set_ready_timeout(ready_ms);
        if (!launcher.start(run_pkg)) {
            log_info("--run 启动失败 → rocore 退出（不建窗、不进 GUI）");
            return 1;   // start() 内部已回收已启动的子进程
        }
    }

    // ================================================================
    // 1. 配置：exe 旁 config/robot_control.json（缺失 → 默认，不报错）
    // ================================================================
    const app_config cfg = load_config();
    // 数据源：--mock 命令行优先于 config 的 sim.use_mock
    const bool use_mock = force_mock || cfg.use_mock;
    data_source::set_real(false);
    log_info("配置: " + cfg.note);
    log_info("组播: " + cfg.multicast_group + ":" + std::to_string(cfg.multicast_port) +
             "  fixed_frame=" + cfg.fixed_frame +
             "  ui_refresh_hz=" + std::to_string(cfg.ui_refresh_hz) +
             "  log_level=" + cfg.log_level);
    log_info("数据源: " + std::string(use_mock ? "MOCK (--mock / sim.use_mock, §4.9)"
                                               : "REAL 订阅 (§4.4 双轨)") +
             "  | " + data_source::note());

    // ================================================================
    // 2. message::node 跨进程组播节点（C3）
    // ================================================================
    // 网络子系统必须先初始化：TCP_Server 的 accept 线程要提交线程池任务，
    // 只做 network::init() 不够（线程池是 runtime 的），否则刷
    // "Thread pool not initialized"，收发与关闭都不可靠。
    runtime::get_pool().init();
    if (!network::init()) {
        log_info("network::init() 失败，跨进程组播不可用");
        return 1;
    }
    auto node = message::node::node_handle::create("robot_control_ui", "127.0.0.1", 0);
    node->enable_multicast_discovery(cfg.multicast_group, cfg.multicast_port);
    log_info("node=robot_control_ui 已启动，组播发现 " + cfg.multicast_group + ":" +
             std::to_string(cfg.multicast_port));

    // T5：组播载荷 transport（§4.4 二进制轨：scan/cloud/depth/map/costmap/path）
    const bool mcast_ok = node->enable_udp_mcast(cfg.multicast_group, cfg.multicast_port);
    std::shared_ptr<message::node::transport> mcast = node->get_mcast_transport();
    if (mcast_ok) {
        log_info("组播载荷 transport 已启用（§4.4 分片/重组），大数据话题走组播");
    } else {
        log_info("组播载荷 transport 启用失败 → 仅 JSON 话题可收（环境限制，记录在检查点）");
    }

    smoke_state state;

    // 订阅 sim_robot_node 的心跳（跨进程 RX）
    auto hb_sub = node->subscribe<json>(cfg.topic_heartbeat, [&](const json& msg) {
        ++state.rx_heartbeat;
        std::string who = "-";
        if (msg.is_object() && msg.contains("node") && msg["node"].is_string()) {
            who = msg["node"].get<std::string>();
        }
        log_rx(cfg.topic_heartbeat, who, msg.dump());
    });

    // 发布 UI 状态（sim_robot_node 侧 RX）
    auto ui_pub = node->advertise<json>(cfg.topic_ui_status, 10);
    // 退出通知（让 sim_robot_node 同步收尾，避免残留进程）
    auto shutdown_pub = node->advertise<json>(cfg.topic_shutdown, 4);
    // T5：返航点 / 快捷指令下发（§4.10 日志格式：[TX] topic=… payload=…）
    auto home_pub = node->advertise<json>(cfg.topic_home_point, 10);
    auto quick_pub = node->advertise<json>(cfg.topic_quick_cmd, 10);

    // ================================================================
    // 2b. T5 数据链路：订阅全部话题 → UI 快照（替换 T3/T4 mock）
    // ================================================================
    data_bridge bridge;
    if (!use_mock) {
        const int n_subs = bridge.attach(node, mcast, cfg);
        log_info("[bridge] 已建立 " + std::to_string(n_subs) +
                 " 个订阅（JSON 轨：odom/battery/tf/heartbeat/hello；"
                 "二进制轨：scan/pointcloud/depth/map/costmap/path）");
        if (n_subs == 0) {
            log_info("[bridge] 无订阅建立成功 → 保持 mock 取值（记录在检查点）");
        }
    } else {
        log_info("[bridge] --mock：不建立订阅，界面沿用 mock_data/view_data 取值");
    }

    // ================================================================
    // 3. 窗口：rhi 后端 gl 路径（C2）
    // ================================================================
    ui::window_manager& wm = ui::window_manager::get();

    // T3 修复：显式初始化主题表。window_manager::create_window 只在
    // custom_titlebar=true 时才懒初始化 theme_manager（本程序为 false 不走该分支），
    // 而 console_output 构造函数首次读取 theme_manager::palette()——
    // active() 在主题表为空时访问 m_themes[0]，触发 Debug 断言
    // "vector subscript out of range" → 0xC0000409（崩于 five_zone build 的
    // add_control_model<console_output>()）。先例：window_ui_demo/my-cloud/大庚剑阵
    // 均在建控件前显式 theme_manager::get().init()。
    if (ui::theme_manager::get().themes().empty()) {
        ui::theme_manager::get().init();
        log_info("theme_manager 已显式初始化（内置4主题，默认 Fluent Light）");
    }

    ui::ui_config wincfg;
    wincfg.title = "Robot Control - Main (T5)";
    wincfg.width = 1280;
    wincfg.height = 800;
    wincfg.render_backend = ui::ui_backend_type::opengl;
    wincfg.borderless = false;          // 原生边框 + 原生关闭按钮（事件冒烟目标）
    wincfg.custom_titlebar = false;     // 不用自绘标题栏
    wincfg.resizable = true;
    wincfg.vsync = true;
    wincfg.clear_color = ui::color::from_hex(0x0E141A);

    const ui::window_id wid = wm.create_window(wincfg);
    if (!wid.is_valid()) {
        log_info("窗口创建失败（render_backend=opengl 未注册或无可用图形会话）");
        return 1;
    }

    ui::window_context& wctx = wm.get_window(wid);
    auto* gl_adapter = dynamic_cast<ui::opengl_window_adapter*>(wctx.adapter());
    if (!gl_adapter || !gl_adapter->get_gl_context()) {
        log_info("窗口适配器不是 opengl_window_adapter，退出");
        wm.shutdown_all();
        return 1;
    }
    auto* ui_ctx = dynamic_cast<ui::rhi_ui_context*>(gl_adapter->get_ui_context());
    wctx.get_scene().on_enter();        // 必须！否则 scene 处于 inactive 不更新/渲染

    const uint32_t sdl_window_id = ui_ctx ? ui_ctx->get_native_window_id() : 0;
    log_info("窗口已创建: 1280x800 backend=rhi/opengl native_id=" +
             std::to_string(sdl_window_id));

    // ---- T3：五区布局装配（顶层控件全部挂 scene）----
    // T5：数据源由 data_source 决定（真实订阅 → REAL 标记；--mock → MOCK 标记）；
    //     装配代码零改动（§4.9 一键切换点）。
    robot_control::five_zone_ui five_zone;
    five_zone.build(wctx.get_scene());

    // ---- T4/T5：中央 3D 视图（engine 相机 + ui 渲染件）+ 取点工具状态机 ----
    robot_control::scene_view view;
    view.set_mock_layers(use_mock);   // T5：false = 图层由 data_bridge 每帧回填
    {
        // 2 期 T4（方案 D3）：模型跟随根包 —— --run 根包的 request.models[0]
        // 相对包目录解析绝对路径；未声明（或声明项文件不存在）回退 exe 旁
        // assets/robot.stl（回退时告警留证）。日志打印「模型来源」与最终路径。
        const std::filesystem::path exe_dir =
            file::get_executable_path().parent_path();
        const std::filesystem::path default_model =
            exe_dir / "assets" / "robot.stl";
        std::filesystem::path model_path = default_model;
        const char* source = "回退默认";
        const robot_control::root_package_info& root = launcher.root_package();
        if (!root.models.empty()) {
            const std::filesystem::path declared =
                root.dir / root.models[0];
            std::error_code ec;
            if (std::filesystem::exists(declared, ec)) {
                model_path = declared;
                source = "根包声明";
                log_info("[model] 模型来源: 根包声明  根包=" + root.name +
                         "  models[0]=" + root.models[0]);
            } else {
                log_info("[model] WARN 根包声明的模型不存在，回退默认 assets/robot.stl: " +
                         root.models[0] + "（根包 " + root.name + "）");
            }
        }
        log_info("[model] 模型来源: " + std::string(source) +
                 "  路径: " + model_path.string());
        view.set_model_path(model_path.string());
        view.set_model_source(source);
    }
    ui::interaction::pick_tool_state picker;
    picker.set_tool(ui::interaction::pick_tool::move_camera);

    // 工具栏 → 取点工具状态机（工具在 ui，坐标换算在 engine —— main 负责接线，
    // 两侧互不反向依赖，见方案 §4.8）
    five_zone.set_tool_handler([&](ui::interaction::pick_tool t) {
        picker.set_tool(t);
        picker.cancel();
        log_info(std::string("[tool] view tool -> ") +
                 ui::interaction::pick_tool_name(t));
    });
    // Displays 树 View Layers 行 → 图层开关
    five_zone.set_layer_handler([&](int idx, bool on) {
        if (idx >= 0 && idx < static_cast<int>(ui::render::view_layer::count)) {
            view.layers().set(static_cast<ui::render::view_layer>(idx), on);
            log_info(std::string("[layer] ") +
                     ui::render::layer_state::name(
                         static_cast<ui::render::view_layer>(idx)) +
                     (on ? " enabled" : " disabled"));
        }
    });

    // 取点回调：engine 纯数学换算 → 打印实际坐标 + 数值误差 → 回写状态栏
    picker.set_on_pick([&](const ui::interaction::pick_result& r) {
        const robot_control::view_pick p = view.pick(r.px, r.py);
        const char* tname = ui::interaction::pick_tool_name(r.tool);
        if (!p.hit) {
            log_info(std::string("[pick] tool=") + tname + " no plane hit");
            five_zone.log(std::string("[pick] tool=") + tname + " no plane hit");
            return;
        }
        char buf[320];
        std::snprintf(buf, sizeof(buf),
                      "[pick] tool=%s frame=map px=(%d,%d) x=%.5f y=%.5f "
                      "err=%.3e m (limit 1e-3) t=%.3f",
                      tname, r.px, r.py, p.x, p.y, p.plane_error, p.ray_t);
        // five_zone.log() 内部已做 log_info + 终端页回写，这里不再单独 log_info
        five_zone.log(buf);
        if (p.plane_error > 1e-3f) {
            log_info("[pick] WARN plane_error exceeds 1e-3 m");
        }
        if (r.tool == ui::interaction::pick_tool::home_point) {
            five_zone.show_home_point(p.x, p.y);
            // T5：返航点按 §4.10 格式下发到节点（主程序 [TX] / 节点 [RX] 双侧取证）
            const json hom = {{"node", "robot_control_ui"},
                              {"frame", cfg.fixed_frame},
                              {"x", p.x},
                              {"y", p.y},
                              {"z", 0.0},
                              {"w", 1.0},
                              {"source", "pick_tool_set_home"}};
            home_pub.publish(hom);
            log_tx(cfg.topic_home_point, hom.dump());
            five_zone.log("[tx] home_point sent: " + hom.dump());
        } else {
            five_zone.show_pick(p.x, p.y);
        }
    });

    // ---- T5：快捷指令 / Go Home → 组播下发 quick_cmd（§4.10 日志格式）----
    long quick_seq = 0;
    auto send_quick_cmd = [&](const std::string& action) {
        const json cmd = {{"node", "robot_control_ui"},
                          {"seq", ++quick_seq},
                          {"action", action},
                          {"arg", ""}};
        quick_pub.publish(cmd);
        log_tx(cfg.topic_quick_cmd, cmd.dump());
        five_zone.log("[tx] quick_cmd " + action + " -> " + cmd.dump());
    };
    five_zone.set_quick_cmd_handler([&](const std::string& action) {
        send_quick_cmd(action);
    });
    five_zone.set_go_home_handler([&]() {
        send_quick_cmd("go_home");
    });

    // 相机拖拽状态（工具 = Move Camera 时左键旋转，右键平移，滚轮缩放）
    bool orbiting = false;
    bool panning = false;

    // 修复轮 2 · ③ 相机取证：每次相机交互打一行 yaw/distance/target 状态
    // （须在事件监听注册前声明，监听 lambda 以 [&] 捕获）
    auto cam_state = [&view](const char* tag) {
        const auto& c = view.camera();
        char b[320];
        std::snprintf(b, sizeof(b),
                      "[camera] %s yaw=%.4f pitch=%.4f distance=%.4f "
                      "target=(%.4f,%.4f,%.4f)",
                      tag, c.yaw, c.pitch, c.distance,
                      c.target.x, c.target.y, c.target.z);
        return std::string(b);
    };
    int zoom_px = 0, zoom_py = 0;   // ③ zoom-toward-cursor 取证光标像素点

    // ---- 事件冒烟（方案 §5 风险 2）：RHI context 的 process_events 是空实现，
    //      事件必须外部推入 —— 这里注册到 rhi_ui_context 的处理器，
    //      由 window_manager 全局监听器把泵出来的事件 dispatch_event 外推进来。----
    if (ui_ctx) {
        ui_ctx->add_event_listener(ui::ui_event_type::mouse_motion,
            [&](const ui::ui_event& e) {
                int nx = state.mouse_x;
                int ny = state.mouse_y;
                if (const auto* m = e.mouse()) {
                    nx = m->x;
                    ny = m->y;
                }
                const int dx = nx - state.mouse_x;
                const int dy = ny - state.mouse_y;
                state.mouse_x = nx;
                state.mouse_y = ny;
                ++state.motion_events;
                state.last_event = event_name(e.type);
                // T4 相机操控：视口内按住左键旋转（orbit）、右键平移（pan）
                if (orbiting && (dx != 0 || dy != 0)) {
                    view.camera().orbit(static_cast<float>(dx),
                                        static_cast<float>(dy));
                }
                if (panning && (dx != 0 || dy != 0)) {
                    view.camera().pan(static_cast<float>(dx),
                                      static_cast<float>(dy),
                                      view.view_w(), view.view_h());
                }
                return false;
            });
        ui_ctx->add_event_listener(ui::ui_event_type::mouse_button_down,
            [&](const ui::ui_event& e) {
                ++state.clicks;
                int button = 0;
                if (const auto* m = e.mouse()) {
                    state.mouse_x = m->x;
                    state.mouse_y = m->y;
                    button = m->button;
                }
                state.last_event = event_name(e.type);
                // T4：视口内按键分流 —— 取点工具交给工具状态机，
                //     Move Camera 交给 orbit / 右键 pan
                if (view.contains(state.mouse_x, state.mouse_y)) {
                    if (!picker.on_mouse_down(state.mouse_x, state.mouse_y, button)) {
                        if (button == 1 &&
                            picker.tool() == ui::interaction::pick_tool::move_camera) {
                            orbiting = true;
                        } else if (button == 3) {
                            panning = true;
                        }
                    }
                }
                log_info("鼠标点击已响应: button=" + std::to_string(button) +
                         " at (" + std::to_string(state.mouse_x) + "," +
                         std::to_string(state.mouse_y) + ") clicks=" +
                         std::to_string(state.clicks));
                return false;
            });
        ui_ctx->add_event_listener(ui::ui_event_type::mouse_button_up,
            [&](const ui::ui_event& e) {
                int button = 0;
                int x = state.mouse_x;
                int y = state.mouse_y;
                if (const auto* m = e.mouse()) {
                    button = m->button;
                    x = m->x;
                    y = m->y;
                }
                state.mouse_x = x;
                state.mouse_y = y;
                state.last_event = event_name(e.type);
                if (button == 1) orbiting = false;
                if (button == 3) panning = false;
                // 取点：抬起时仍在视口内 → 产出一次 pick 回调
                picker.on_mouse_up(x, y, button);
                return false;
            });
        ui_ctx->add_event_listener(ui::ui_event_type::mouse_wheel,
            [&](const ui::ui_event& e) {
                int steps = 0;
                if (const auto* m = e.mouse()) steps = m->wheel_y;
                state.last_event = event_name(e.type);
                if (steps != 0 && view.contains(state.mouse_x, state.mouse_y)) {
                    // 修复轮 2 · ③：滚轮朝向光标缩放（zoom toward cursor），
                    // 光标下的世界点缩放前后不动，旋转中心跟随所看区域
                    view.zoom_at(state.mouse_x, state.mouse_y, steps);
                    const std::string ztag =
                        "zoom_toward cursor (px=" + std::to_string(state.mouse_x) +
                        "," + std::to_string(state.mouse_y) +
                        ", steps=" + std::to_string(steps) + ")";
                    log_info(cam_state(ztag.c_str()));
                }
                return false;
            });
        ui_ctx->add_event_listener(ui::ui_event_type::window_close,
            [&](const ui::ui_event&) {
                state.last_event = "window_close";
                log_info("收到 window_close 事件（关闭按钮链路生效）");
                return false;
            });
    }

    wm.add_global_event_listener([&](ui::window_id, const ui::ui_event& e) -> bool {
        // 外推点：把泵出来的事件交给 RHI UI 上下文（其自身 process_events 为空）
        if (ui_ctx) {
            ui_ctx->dispatch_event(e);
        }
        state.last_event = event_name(e.type);
        if (e.type == ui::ui_event_type::key_down) {
            if (const auto* k = e.key()) {
                // 兼容两种键码口径：SDL SDLK_ESCAPE(27) 与 ui_key_code 枚举值
                if (k->key_code == 27 ||
                    static_cast<ui::ui_key_code>(k->key_code) == ui::ui_key_code::escape) {
                    log_info("ESC 按下，请求退出");
                    wm.shutdown_all();
                }
            }
        }
        return false;   // 不拦截，继续走常规路由（场景/控件仍能收到事件）
    });

    // ================================================================
    // 4. 主循环
    // ================================================================
    bool running = true;
    long frame_index = 0;
    uint32_t smoke_step = 0;
    // 页签 verify 推迟到下一步打日志：本步 click_at 只是 SDL_PushEvent 入队，
    // 要到下一次 wm.process_events() 才分派，同帧读到的是分派前旧值
    // （曾打印 "verify left_page=0 (expect 1)" 的假阴性）。
    // T4 追加 4..12：相机旋转 / 三类取点 / 图层开关
    int pending_verify = 0;
    bool view_logged = false;

    auto last_tick = std::chrono::steady_clock::now();
    auto last_hb  = last_tick - std::chrono::seconds(1);
    auto last_ui  = last_hb;
    auto last_peer = last_hb;
    const auto t0 = last_tick;
    long hb_seq = 0;

    while (running) {
        wm.process_events();                       // 外部事件泵（RHI 侧为空实现）
        if (wm.window_count() == 0) break;         // 关闭按钮/ESC 已销毁窗口

        const auto now = std::chrono::steady_clock::now();
        const float dt = std::chrono::duration<float>(now - last_tick).count();
        last_tick = now;
        const float elapsed =
            std::chrono::duration<float>(now - t0).count();
        (void)elapsed;   // T4 起 3D 段由 scene_view 绘制，T1 spike 的时间轴不再使用

        wm.update(dt);

        // ---- 3D + UI 同帧混排（C2 帧流程）----
        const int w = wctx.adapter() ? wctx.adapter()->get_width() : 0;
        const int h = wctx.adapter() ? wctx.adapter()->get_height() : 0;

        five_zone.layout(w, h);              // 五区按当前窗口尺寸重排（每帧 set_bounds）

        // ---- T5：数据链路回填（订阅线程写快照 → 本帧拷进 UI/图层数据）----
        // 必须在 layout 之后、draw 之前：本帧 3D 用的就是最新一帧话题数据。
        if (bridge.attached()) {
            if (bridge.pump(view.data())) {
                five_zone.refresh_from_data();   // 状态条/状态栏跟最新订阅值
            }
        }

        // ---- T4：中央视口与取点视口跟随五区布局 ----
        {
            const ui::rect vr = five_zone.center_view_rect();
            view.set_view_rect(vr.x, vr.y, vr.width, vr.height, h);
            picker.set_viewport(vr.x, vr.y, vr.width, vr.height);
        }

        gl_adapter->begin_frame();                 // make_current + 清屏 + UI begin
        gl_adapter->begin_3d_scene();              // 开深度测试
        view.draw();                               // 中央 3D：九类图层（可开关）
        gl_adapter->end_3d_scene();                // 关深度测试
        // 视图就绪后打一次装配证据（模型格式/来源/三角形数 / 图层数 / 资产错误）
        if (!view_logged && view.ready()) {
            view_logged = true;
            log_info("[view] ready layers=9 robot_triangles=" +
                     std::to_string(view.robot_triangle_count()) +
                     " model_format=" + view.model_format_name() +
                     " model_source=" + view.model_source() +
                     " model_error=" + (view.model_error().empty()
                                          ? std::string("none")
                                          : view.model_error()) +
                     " | " + robot_control::view_data::source_note());
        }
        // 视口还原到全窗口：view.draw() 把 glViewport 裁到了中央区，不还原的话
        // UI 覆盖层会被画进中央视口（整套 UI 缩放偏移，T4 实测坑）
        glViewport(0, 0, w, h);

        gl_adapter->render_ui_overlay();           // 关深度 + 开混合 + begin_batch
        {
            auto* renderer = ui_ctx ? ui_ctx->get_renderer() : nullptr;
            if (renderer) {
                // 鼠标位置标记（移动/点击的可视化响应）
                if (state.mouse_x >= 0 && state.mouse_y >= 0) {
                    renderer->draw_circle(ui::point(state.mouse_x, state.mouse_y), 7,
                                          ui::color::from_rgba(255, 190, 40, 230));
                }
            }
            // T3：五区 UI 全部由 scene 控件渲染（替代 T1 的手绘占位）
            wctx.get_scene().render(ui_ctx ? ui_ctx->get_renderer() : nullptr);
        }
        gl_adapter->finish_ui_overlay();           // UI end_frame + present

        // ---- 3D+UI 同帧截图：必须在 swap 之前读**后缓冲**（swap 后读到的是
        //      另一面缓冲，实测全白）----
        if (!shot_path.empty() && frame_index + 1 == shot_frame) {
            const bool ok = grab_backbuffer_png(shot_path, w, h);
            log_info(std::string("混排截图已写入: ") + shot_path +
                     (ok ? " (ok)" : " (failed)"));
        }

        gl_adapter->render_ui();                   // present + swap_buffers 上屏

        ++frame_index;

        // ---- 组播心跳 / UI 状态发布（1 Hz）----
        if (now - last_hb >= std::chrono::seconds(1)) {
            last_hb = now;
            const json msg = {{"node", "robot_control_ui"},
                              {"seq", ++hb_seq},
                              {"frame", frame_index},
                              {"t", std::chrono::duration_cast<std::chrono::milliseconds>(
                                        now.time_since_epoch()).count()}};
            ui_pub.publish(msg);
            log_tx(cfg.topic_ui_status, msg.dump());
        }
        if (now - last_ui >= std::chrono::seconds(2)) {
            last_ui = now;
            // 心跳计数写回一条状态（演示 topic 日志互通）
            const json msg = {{"node", "robot_control_ui"},
                              {"rx_heartbeat", state.rx_heartbeat},
                              {"fps", ui_ctx ? ui_ctx->get_fps() : 0.0f}};
            ui_pub.publish(msg);
            log_tx(cfg.topic_ui_status, msg.dump());
        }

        // ---- T5：数据链路 / 分片统计取证（每 stats_every 帧一行）----
        if (stats_every > 0 && bridge.attached() &&
            (frame_index % stats_every) == 0 && frame_index > 0) {
            const auto c = bridge.counters();
            char fb[160];
            std::snprintf(fb, sizeof(fb), "[fps] frame=%ld fps=%.1f (target >= 30)",
                          frame_index, ui_ctx ? ui_ctx->get_fps() : 0.0f);
            log_info(fb);
            log_info("[bridge] " + c.format());
            log_info("[bridge] " + bridge.fragment_stats_text());
        }

        // ---- T5：自动化验收用 —— 无人工点击时自动下发一次返航点 ----
        if (inject_home && bridge.attached() && frame_index == 120) {
            const json hom = {{"node", "robot_control_ui"},
                              {"frame", cfg.fixed_frame},
                              {"x", -1.25000},
                              {"y", 2.75000},
                              {"z", 0.0},
                              {"w", 1.0},
                              {"source", "auto_inject_for_acceptance"}};
            home_pub.publish(hom);
            log_tx(cfg.topic_home_point, hom.dump());
            five_zone.show_home_point(-1.25, 2.75);
            five_zone.log("[tx] home_point (auto) sent: " + hom.dump());
        }
        if (inject_home && bridge.attached() && frame_index == 160) {
            send_quick_cmd("go_home");
        }
        if (inject_home && bridge.attached() && frame_index == 200) {
            send_quick_cmd("pause");
        }
        if (inject_home && bridge.attached() && frame_index == 240) {
            send_quick_cmd("resume");
        }
        if (now - last_peer >= std::chrono::seconds(1)) {
            last_peer = now;
            const auto peers = node->discover_peers(0);   // 0ms = 非阻塞轮询
            if (!peers.empty()) {
                ++state.peer_seen;
                state.last_peer = peers.front().name + "@" + peers.front().host + ":" +
                                  std::to_string(peers.front().port);
                std::string all;
                for (const auto& p : peers) {
                    all += (all.empty() ? "" : ", ") + p.name;
                    all += "[subs:";
                    for (const auto& t : p.subs) all += t + ",";
                    all += "]";
                }
                log_info("组播发现 peer(" + std::to_string(peers.size()) + "): " + all);
            }
        }

        // ---- 自动化事件冒烟：推进真实事件泵（与人工点击同一链路）----
        // T3 序列：左右页签切换 → 快捷指令按钮 → 终端页 → 回 rviz 页 →
        //          Displays 树行内控件改值 + 展开箭头 → 工具栏按钮 → 截图 → 关窗
        if (smoke_frames >= 0) {
            ++smoke_step;
            // 上一步推入的点击已在本帧 process_events() 分派完 → 此刻读到的是新状态
            if (pending_verify == 1) {
                log_info("[smoke] verify left_page=" +
                         std::to_string(five_zone.left_page()) + " (expect 1)");
            } else if (pending_verify == 2) {
                log_info("[smoke] verify right_page=" +
                         std::to_string(five_zone.right_page()) + " (expect 2)");
            } else if (pending_verify == 3) {
                log_info("[smoke] verify right_page=" +
                         std::to_string(five_zone.right_page()) +
                         " console_lines=" +
                         std::to_string(five_zone.console_line_count()) +
                         " (expect 3)");
            } else if (pending_verify == 4) {
                // 相机拖拽（Move Camera + 视口内左键拖）→ yaw/distance 应变化
                log_info("[smoke] verify camera yaw=" +
                         std::to_string(view.camera().yaw) + " distance=" +
                         std::to_string(view.camera().distance) +
                         " (orbit drag applied)");
            } else if (pending_verify == 5) {
                log_info("[smoke] verify zoom distance=" +
                         std::to_string(view.camera().distance) +
                         " (wheel applied)");
            } else if (pending_verify == 6) {
                log_info("[smoke] verify tool=" +
                         std::string(ui::interaction::pick_tool_name(
                             picker.tool())) + " (expect 2D Pose Estimate)");
            } else if (pending_verify == 7) {
                log_info("[smoke] verify pose pick_count=" +
                         std::to_string(picker.pick_count()) + " (expect >= 1)");
            } else if (pending_verify == 8) {
                log_info("[smoke] verify tool=" +
                         std::string(ui::interaction::pick_tool_name(
                             picker.tool())) + " (expect 2D Nav Goal)");
            } else if (pending_verify == 9) {
                log_info("[smoke] verify nav pick_count=" +
                         std::to_string(picker.pick_count()) + " (expect >= 2)");
            } else if (pending_verify == 10) {
                log_info("[smoke] verify tool=" +
                         std::string(ui::interaction::pick_tool_name(
                             picker.tool())) + " (expect Set Home)");
            } else if (pending_verify == 11) {
                log_info("[smoke] verify home pick_count=" +
                         std::to_string(picker.pick_count()) + " (expect >= 3)");
            } else if (pending_verify == 12) {
                log_info("[smoke] verify layer costmap=" +
                         std::string(view.layers().is(ui::render::view_layer::costmap)
                                         ? "on" : "off") + " (expect off)");
            } else if (pending_verify == 13) {
                log_info("[smoke] verify layer costmap=" +
                         std::string(view.layers().is(ui::render::view_layer::costmap)
                                         ? "on" : "off") + " (expect on)");
            } else if (pending_verify == 14) {
                // 修复轮 2 · ③ 取证：右键平移后的相机状态（target 应随拖拽变化）
                log_info(cam_state("after pan drag(+60,+40)"));
            } else if (pending_verify == 15) {
                // 修复轮 2 · ③ 取证：同一光标点缩放前后落在世界何处（zoom toward cursor）
                const robot_control::view_pick pa = view.pick(zoom_px, zoom_py);
                char zb[256];
                std::snprintf(zb, sizeof(zb),
                              "[zoomprobe] after  pick px=(%d,%d) hit=%d x=%.5f y=%.5f err=%.3e",
                              zoom_px, zoom_py, pa.hit ? 1 : 0, pa.x, pa.y, pa.plane_error);
                log_info(zb);
                log_info(cam_state("after wheel +2 at cursor"));
            } else if (pending_verify == 16 || pending_verify == 17) {
                // 修复轮 2 · ⑤ 取证：窗口尺寸变化后的三条尺寸通路 + 五区几何
                {
                    char rb[320];
                    std::snprintf(rb, sizeof(rb),
                                  "[resize] adapter=%dx%d ui_ctx=%dx%d scene=%dx%d "
                                  "center_view=(%d,%d,%d,%d)",
                                  w, h,
                                  ui_ctx ? ui_ctx->get_width() : -1,
                                  ui_ctx ? ui_ctx->get_height() : -1,
                                  wctx.get_scene().width(), wctx.get_scene().height(),
                                  five_zone.center_view_rect().x,
                                  five_zone.center_view_rect().y,
                                  five_zone.center_view_rect().width,
                                  five_zone.center_view_rect().height);
                    log_info(rb);
                }
                log_info(five_zone.debug_layout());
            }
            pending_verify = 0;
            auto click_at = [&](const ui::rect& r, const char* what) {
                if (r.width <= 0) return;
                push_smoke_click(sdl_window_id, r.x + r.width / 2,
                                 r.y + r.height / 2);
                log_info(std::string("[smoke] click ") + what + " at (" +
                         std::to_string(r.x + r.width / 2) + "," +
                         std::to_string(r.y + r.height / 2) + ")");
            };
            auto motion_to = [&](const ui::rect& r) {
                if (r.width <= 0) return;
                push_smoke_motion(sdl_window_id, r.x + r.width / 2,
                                  r.y + r.height / 2);
            };
            // 视口内按比例取点点击（取点工具激活时产出一次 pick）
            auto click_view = [&](const char* what, float fx, float fy) {
                const ui::rect vr = five_zone.center_view_rect();
                if (vr.width <= 0 || vr.height <= 0) return;
                const int px = vr.x + static_cast<int>(vr.width * fx);
                const int py = vr.y + static_cast<int>(vr.height * fy);
                push_smoke_click(sdl_window_id, px, py);
                log_info(std::string("[smoke] ") + what + " at (" +
                         std::to_string(px) + "," + std::to_string(py) + ")");
            };

            if (smoke_step == 40) {
                push_smoke_motion(sdl_window_id, 640, 400);
                log_info("[smoke] 推入 SDL_MOUSEMOTION (640,400)");
            } else if (smoke_step == 60) {
                motion_to(five_zone.left_tab_rect(0));
                click_at(five_zone.left_tab_rect(0), "left tab 基本");
            } else if (smoke_step == 80) {
                motion_to(five_zone.left_tab_rect(1));
                click_at(five_zone.left_tab_rect(1), "left tab rviz");
                pending_verify = 1;   // 下一步（事件分派后）打 verify 日志
            } else if (smoke_step == 100) {
                motion_to(five_zone.right_tab_rect(2));
                click_at(five_zone.right_tab_rect(2), "right tab 快捷指令");
                pending_verify = 2;   // 下一步（事件分派后）打 verify 日志
            } else if (smoke_step == 120) {
                motion_to(five_zone.quick_cmd_rect(0));
                click_at(five_zone.quick_cmd_rect(0), "quick cmd 回充电点");
            } else if (smoke_step == 140) {
                motion_to(five_zone.right_tab_rect(3));
                click_at(five_zone.right_tab_rect(3), "right tab 终端");
                pending_verify = 3;   // 下一步（事件分派后）打 verify 日志
            } else if (smoke_step == 160) {
                motion_to(five_zone.right_tab_rect(1));
                click_at(five_zone.right_tab_rect(1), "right tab rviz");
            } else if (smoke_step == 180) {
                // Displays 树：点 Default Light 行的 checkbox（值改写回调）
                const int idx = five_zone.grid_row_index("Default Light");
                int px = 0, py = 0;
                if (idx >= 0 && five_zone.grid_value_point(idx, px, py)) {
                    push_smoke_click(sdl_window_id, px, py);
                    log_info("[smoke] click grid checkbox Default Light at (" +
                             std::to_string(px) + "," + std::to_string(py) +
                             ") row_idx=" + std::to_string(idx));
                }
            } else if (smoke_step == 200) {
                // Displays 树：点 Map 分组行的展开箭头（展开/折叠回调）
                const int idx = five_zone.grid_row_index("Map");
                int px = 0, py = 0;
                if (idx >= 0 && five_zone.grid_arrow_point(idx, px, py)) {
                    push_smoke_click(sdl_window_id, px, py);
                    log_info("[smoke] click grid arrow Map at (" +
                             std::to_string(px) + "," + std::to_string(py) +
                             ") row_idx=" + std::to_string(idx));
                }
            } else if (smoke_step == 220) {
                motion_to(five_zone.tool_rect(3));
                click_at(five_zone.tool_rect(3), "tool 2D Nav Goal");
            } else if (smoke_step == 240) {
                motion_to(five_zone.tool_rect(4));
                click_at(five_zone.tool_rect(4), "tool Set Home");
            } else if (smoke_step == 255) {
                // 回到 rviz 页 + 展开态，保证截图是「五区 + Displays 树」全貌
                const int idx = five_zone.grid_row_index("Map");
                int px = 0, py = 0;
                if (idx >= 0 && five_zone.grid_arrow_point(idx, px, py)) {
                    push_smoke_click(sdl_window_id, px, py);   // 再点一次恢复展开
                    log_info("[smoke] click grid arrow Map (restore) at (" +
                             std::to_string(px) + "," + std::to_string(py) + ")");
                }
            // ===================== T4 新增步骤（原 11 步保持不变）=====================
            } else if (smoke_step == 260) {
                motion_to(five_zone.tool_rect(0));
                click_at(five_zone.tool_rect(0), "tool Move Camera");
            } else if (smoke_step == 265) {
                // 视口内左键拖拽 → orbit（相机 yaw 应变化）
                const ui::rect vr = five_zone.center_view_rect();
                if (vr.width > 0) {
                    const int cx = vr.x + vr.width / 2;
                    const int cy = vr.y + vr.height / 2;
                    push_smoke_motion(sdl_window_id, cx, cy);
                    push_smoke_down(sdl_window_id, cx, cy, SDL_BUTTON_LEFT);
                    push_smoke_motion(sdl_window_id, cx + 80, cy + 30);
                    push_smoke_up(sdl_window_id, cx + 80, cy + 30, SDL_BUTTON_LEFT);
                    log_info("[smoke] drag in view (" + std::to_string(cx) + "," +
                             std::to_string(cy) + ") -> (" +
                             std::to_string(cx + 80) + "," +
                             std::to_string(cy + 30) + ")");
                    pending_verify = 4;
                }
            } else if (smoke_step == 270) {
                // 视口内滚轮 → 缩放
                push_smoke_motion(sdl_window_id,
                                  five_zone.center_view_rect().x +
                                      five_zone.center_view_rect().width / 2,
                                  five_zone.center_view_rect().y +
                                      five_zone.center_view_rect().height / 2);
                push_smoke_wheel(sdl_window_id, 2);
                log_info("[smoke] wheel +2 over view");
                pending_verify = 5;
            } else if (smoke_step == 280) {
                motion_to(five_zone.tool_rect(2));
                click_at(five_zone.tool_rect(2), "tool 2D Pose Estimate");
                pending_verify = 6;
            } else if (smoke_step == 290) {
                click_view("pick 2D Pose Estimate", 0.40f, 0.55f);
                pending_verify = 7;
            } else if (smoke_step == 300) {
                motion_to(five_zone.tool_rect(3));
                click_at(five_zone.tool_rect(3), "tool 2D Nav Goal");
                pending_verify = 8;
            } else if (smoke_step == 310) {
                click_view("pick 2D Nav Goal", 0.62f, 0.40f);
                pending_verify = 9;
            } else if (smoke_step == 320) {
                motion_to(five_zone.tool_rect(4));
                click_at(five_zone.tool_rect(4), "tool Set Home (pick)");
                pending_verify = 10;
            } else if (smoke_step == 330) {
                click_view("pick Set Home", 0.50f, 0.70f);
                pending_verify = 11;
            } else if (smoke_step == 345) {
                // Displays 树 View Layers：关掉 Costmap 图层
                int px = 0, py = 0;
                if (five_zone.grid_row_point("Costmap", true, px, py)) {
                    push_smoke_click(sdl_window_id, px, py);
                    log_info("[smoke] click layer checkbox Costmap at (" +
                             std::to_string(px) + "," + std::to_string(py) + ")");
                    pending_verify = 12;
                }
            } else if (smoke_step == 365) {
                // 再点一次打开 Costmap（截图帧 390 需要全图层在场取证）
                int px = 0, py = 0;
                if (five_zone.grid_row_point("Costmap", true, px, py)) {
                    push_smoke_click(sdl_window_id, px, py);
                    log_info("[smoke] click layer checkbox Costmap (restore) at (" +
                             std::to_string(px) + "," + std::to_string(py) + ")");
                    pending_verify = 13;
                }
            // ===================== 修复轮 2 新增取证步（帧 385+，不改动既有 11+6 步）=====================
            } else if (smoke_step == 385) {
                // ④ 取证：鼠标移到 Fixed Frame 下拉单元上（悬浮态），默认截图帧 390 取证
                int px = 0, py = 0;
                if (five_zone.grid_row_point("Fixed Frame", true, px, py)) {
                    push_smoke_motion(sdl_window_id, px, py);
                    log_info("[smoke] hover dropdown cell Fixed Frame at (" +
                             std::to_string(px) + "," + std::to_string(py) + ")");
                }
            } else if (smoke_step == 387 && dropdown_test) {
                // ④ 取证（--dropdown-test）：点开 Fixed Frame 下拉弹层，帧 390 截图取弹层
                int px = 0, py = 0;
                if (five_zone.grid_row_point("Fixed Frame", true, px, py)) {
                    push_smoke_click(sdl_window_id, px, py);
                    log_info("[smoke] open dropdown popup Fixed Frame at (" +
                             std::to_string(px) + "," + std::to_string(py) + ")");
                }
            } else if (smoke_step == 390) {
                // ⑤/追加工具栏取证：打印五区布局几何（grid bounds / content / 面板 / 中央视口）
                log_info(five_zone.debug_layout());
            } else if (smoke_step == 395) {
                // ③ 取证：视口内右键拖拽 (+60,+40) → pan（before 状态在此打，after 见 verify 14）
                const ui::rect vr = five_zone.center_view_rect();
                if (vr.width > 0) {
                    const int sx = vr.x + vr.width * 3 / 4;
                    const int sy = vr.y + vr.height / 3;
                    push_smoke_motion(sdl_window_id, sx, sy);
                    push_smoke_down(sdl_window_id, sx, sy, SDL_BUTTON_RIGHT);
                    push_smoke_motion(sdl_window_id, sx + 60, sy + 40);
                    push_smoke_up(sdl_window_id, sx + 60, sy + 40, SDL_BUTTON_RIGHT);
                    log_info(cam_state("before pan drag(+60,+40)"));
                    log_info("[smoke] right-drag in view (" + std::to_string(sx) + "," +
                             std::to_string(sy) + ") -> (" + std::to_string(sx + 60) +
                             "," + std::to_string(sy + 40) + ")");
                    pending_verify = 14;
                }
            } else if (smoke_step == 400) {
                // ③ 取证：偏离中心的光标处滚轮 +2（zoom toward cursor；before pick 在此打）
                const ui::rect vr = five_zone.center_view_rect();
                if (vr.width > 0) {
                    zoom_px = vr.x + vr.width * 3 / 10;
                    zoom_py = vr.y + vr.height * 11 / 20;
                    push_smoke_motion(sdl_window_id, zoom_px, zoom_py);
                    const robot_control::view_pick pb = view.pick(zoom_px, zoom_py);
                    char zb[256];
                    std::snprintf(zb, sizeof(zb),
                                  "[zoomprobe] before pick px=(%d,%d) hit=%d x=%.5f "
                                  "y=%.5f err=%.3e",
                                  zoom_px, zoom_py, pb.hit ? 1 : 0, pb.x, pb.y,
                                  pb.plane_error);
                    log_info(zb);
                    log_info(cam_state("before wheel +2 at cursor"));
                    push_smoke_wheel(sdl_window_id, 2);
                    log_info("[smoke] wheel +2 at cursor (" + std::to_string(zoom_px) +
                             "," + std::to_string(zoom_py) + ")");
                    pending_verify = 15;
                }
            } else if (smoke_step == 405 && resize_test) {
                // ⑤ 取证：真实改窗口尺寸 1280x800 -> 1600x900（放大）
                if (SDL_Window* wnd = SDL_GetWindowFromID(sdl_window_id)) {
                    SDL_SetWindowSize(wnd, 1600, 900);
                    log_info("[smoke] SDL_SetWindowSize -> 1600x900");
                }
                pending_verify = 16;
            } else if (smoke_step == 412 && resize_test) {
                // ⑤ 取证：再改 1000x640（缩小），帧 418 截图取最终重排态
                if (SDL_Window* wnd = SDL_GetWindowFromID(sdl_window_id)) {
                    SDL_SetWindowSize(wnd, 1000, 640);
                    log_info("[smoke] SDL_SetWindowSize -> 1000x640");
                }
                pending_verify = 17;
            } else if (smoke_step == 416 && resize_test) {
                // ⑤ 取证：缩小后的视口内取点 —— 验证取点视口（picker viewport）
                // 与中央 3D 视口一同跟随窗口尺寸（换算基于新 center_view_rect）
                click_view("pick after resize", 0.50f, 0.60f);
            }
            if (frame_index >= smoke_frames) {
                log_info("[smoke] 帧数达到 " + std::to_string(smoke_frames) +
                         "，推入 SDL_WINDOWEVENT_CLOSE 收尾");
                push_smoke_close(sdl_window_id);
                smoke_frames = -1;   // 只推一次，等 window_count 归零退出
            }
        }
    }

    // ================================================================
    // 5. 收尾：释放 GL 对象 → 关窗口 → 通知对端 → 关节点
    // ================================================================
    if (wm.window_count() > 0) {
        if (gl_adapter->get_gl_context()) gl_adapter->get_gl_context()->make_current();
        view.destroy();
    } else {
        view.abandon();     // 窗口已关 → GL 上下文已毁，只丢句柄不碰 GL
    }

    {
        const json msg = {{"node", "robot_control_ui"},
                          {"reason", "window_closed"},
                          {"frames", frame_index}};
        shutdown_pub.publish(msg);
        log_tx(cfg.topic_shutdown, msg.dump());
    }

    wm.shutdown_all();
    log_info("窗口已全部关闭");

    // T5：先反注册数据桥订阅（避免关闭过程中回调踩已析构对象）
    // 注意：was_real 必须在 detach() **之前**取 —— detach 会把 attached_ 置 false，
    // 之后再读就永远是 MOCK（实测踩过，日志出现假的 data_source=MOCK）。
    const bool was_real = bridge.attached();
    log_info("[bridge] 最终统计: " + bridge.counters().format());
    log_info("[bridge] " + bridge.fragment_stats_text());
    bridge.detach();

    log_info("开始注销订阅...");
    hb_sub.unsubscribe();
    log_info("订阅已注销，关闭 node...");
    node->shutdown();
    log_info("node 已关闭，socket 正常释放");
    log_info("rocore 正常退出，frames=" + std::to_string(frame_index) +
             " rx_heartbeat=" + std::to_string(state.rx_heartbeat) +
             " data_source=" + std::string(was_real ? "REAL(4.4)" : "MOCK(4.9)"));
    // T2（D5）：回收 --run 拉起的全部子进程 —— Job Object 关闭即收割
    // （KILL_ON_JOB_CLOSE），job 失效者由退出路径显式 TerminateProcess 兜底
    launcher.shutdown();
    return 0;
}
