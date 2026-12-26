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
//   rhi_ui_context::process_events() 是空实现，事件必须由外部推入：
//   window_manager::process_events() 泵 SDL 事件 → 全局监听器 →
//   rhi_ui_context::dispatch_event() 外推给注册的处理器。
//
// ── 跨进程（硬约束 C3）───────────────────────────────────────────────────────
//   message::node + enable_multicast_discovery(组播地址/端口，来自 config/，
//   缺失用默认 239.255.42.97:14550)；订阅 sim_robot_node 心跳、发布 UI 状态，
//   日志用方案 §4.10 统一格式。
//
// ── 自动化冒烟（--smoke [帧数]）─────────────────────────────────────────────
//   用 SDL_PushEvent 把 鼠标移动/点击/窗口关闭 事件推进真实事件泵，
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
#include <map>
#include <string>
#include <thread>
#include <vector>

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
#include "net/node_registry.h"    // T5 静态包清单 + 运行时发现节点汇集
#include "view/image_view_renderer.h"  // T5 深度/RGB 单视图 RHI 纹理显示
#include "net/data_source.h"      // T5 数据源标记（MOCK / REAL 一键切换）
#include "net/topic_msgs.h"       // T5 话题载荷类型（C4 双轨）
#include "view/scene_view.h"     // T4 中央 3D 视图（orbit 相机 + 九类图层 + 取点）
#include "view/camera_input.h"   // T3 相机输入模式（左键 pan / 滚轮 zoom / Ctrl+左键 orbit）
#include "ui/five_zone_ui.h"      // T3 五区布局装配（数据来自 src/ui/mock_data.h）
#include <UI/Window/control/model/popup.h>  // T5 库弹窗控件（格式不匹配报错）

#include <SDL2/SDL.h>                       // SDL2：仅窗口/事件依赖（C2）

// 截图（--shot）：把 3D+UI 同帧的后缓冲直接读回写 PNG，不依赖桌面合成，
// 避免被前台全屏应用遮挡导致截屏取证失效。
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include <cstdlib>
#include <cstring>
#include <exception>
#include <vector>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
  #include <io.h>            // _fileno/_setmode（--help 转发的二进制透传）
  #include <fcntl.h>         // _O_BINARY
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

void push_smoke_key(uint32_t window_id, int key, bool down) {
    SDL_Event e{};
    e.type = down ? SDL_KEYDOWN : SDL_KEYUP;
    e.key.windowID = window_id;
    e.key.state = down ? SDL_PRESSED : SDL_RELEASED;
    e.key.keysym.sym = key;
    e.key.keysym.mod = down ? KMOD_CTRL : 0;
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

/// T5 修复轮冒烟判据：在未 swap 的后缓冲中央 3D 视口内统计与清屏色
/// (25,25,25) 显著不同的像素数。三视图切换回 3D 后若 scissor/深度状态泄漏，
/// 3D 网格/轴/地图/机器人被裁或被旧深度拒绝，该计数跌至 UI 覆盖层背景级。
int measure_3d_view_lit_pixels(int w, int h, const ui::rect& vr) {
    if (w <= 0 || h <= 0 || vr.width <= 4 || vr.height <= 4) return -1;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glReadBuffer(GL_BACK);
    std::vector<unsigned char> px(static_cast<size_t>(w) * h * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    const int x0 = (std::max)(0, vr.x + 4);
    const int x1 = (std::min)(w, vr.x + vr.width - 4);
    const int y0 = (std::max)(0, h - (vr.y + vr.height) + 4);
    const int y1 = (std::min)(h, h - vr.y - 4);
    auto diff = [](unsigned char c, int base) { return c > base ? int(c) - base : base - int(c); };
    int lit = 0;
    for (int gy = y0; gy < y1; ++gy) {
        const size_t row = static_cast<size_t>(gy) * w * 4;
        for (int gx = x0; gx < x1; ++gx) {
            const size_t o = row + static_cast<size_t>(gx) * 4;
            if (diff(px[o], 25) + diff(px[o + 1], 25) + diff(px[o + 2], 25) > 45) ++lit;
        }
    }
    return lit;
}

} // namespace

// ==============================================================================
// 3 期 T1：--run 多包与 --cmd 解析辅助（main() 解析循环用）
// ==============================================================================

/// 把 --cmd 的命令值按空白（空格/Tab/回车）拆词，追加到 dst。
/// 拆词发生在解析期；启动侧（package_manager::launch_one）只做原样拼接。
static void split_cmd_words(const std::string& text,
                            std::vector<std::string>& dst) {
    std::string cur;
    for (const char c : text) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!cur.empty()) {
                dst.push_back(cur);
                cur.clear();
            }
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) dst.push_back(cur);
}

/// argv 字节是进程 ANSI 代码页（中文 Windows = GBK），仓库按 /utf-8 编译，
/// std::filesystem 的窄串按 UTF-8 解释 —— 归一后再拼路径，否则非 ASCII 包名
/// 在窄串→宽字符转换处触发 C 运行库错误处理（abort 弹框、非零退出但挂住）。
/// ASCII 输入两个转换都是恒等映射，原样返回。
static std::string argv_bytes_to_utf8(const std::string& s) {
#if defined(_WIN32)
    if (s.empty()) return s;
    const int wneed =
        MultiByteToWideChar(CP_ACP, 0, s.c_str(), static_cast<int>(s.size()),
                            nullptr, 0);
    if (wneed <= 0) return s;
    std::wstring w(static_cast<size_t>(wneed), L'\0');
    MultiByteToWideChar(CP_ACP, 0, s.c_str(), static_cast<int>(s.size()),
                        w.data(), wneed);
    const int nneed = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), wneed,
                                          nullptr, 0, nullptr, nullptr);
    if (nneed <= 0) return s;
    std::string out(static_cast<size_t>(nneed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), wneed, out.data(), nneed,
                        nullptr, nullptr);
    return out;
#else
    return s;
#endif
}

/// UTF-8 窄串 → std::filesystem::path（显式按 CP_UTF8 转宽字符再拼，避免
/// std::filesystem 把窄串按 ANSI 代码页解释导致非 ASCII 路径失败）。
static std::filesystem::path utf8_to_path(const std::string& s) {
#if defined(_WIN32)
    if (s.empty()) return std::filesystem::path();
    const int wneed =
        MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()),
                            nullptr, 0);
    if (wneed <= 0) return std::filesystem::path(s);
    std::wstring w(static_cast<size_t>(wneed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()),
                        w.data(), wneed);
    return std::filesystem::path(w);
#else
    return std::filesystem::path(s);
#endif
}

/// 读环境变量原文（未设置返回空串）。窄串环境变量同样来自进程 ANSI 代码页，
/// 交给 argv_bytes_to_utf8 归一后再与 UTF-8 日志文本比对（ASCII 为恒等映射）。
static std::string read_env_text(const char* name) {
    const char* value = std::getenv(name);
    return value ? std::string(value) : std::string();
}

// ==============================================================================
// 3 期 T2：--help 自身用法表与 --help <包> 转发（方案 §6 T2，D5/R4）
// ==============================================================================

/// rocore 自身用法全表（--help 不带包名时打印；退出码 0，
/// 不建窗、不进 GUI、零子进程启动）。覆盖全部既有 flag 与
/// 3 期 T1 的 --run 多包/--cmd 新语法及示例。
static void print_rocore_usage() {
    log_line("rocore（Robot Control 主程序）用法");
    log_line("用法: rocore.exe [--help [包名]] [--list] "
             "[--run <包1> [<包2> …] [--cmd <值>]] [选项]");
    log_line("");
    log_line("参数:");
    log_line("  --help                  打印本用法全表后退出（退出码 0；"
             "不建窗、不进 GUI、不启动任何子进程）");
    log_line("  --help <包名>           定位并校验包后，管道捕获该包 entry 自身"
             " --help 的输出原样回传，退出码随 entry");
    log_line("  --list                  扫描 exe 旁 package/，每行打印一个有效"
             "包名后退出");
    log_line("  --run <包1> [<包2> …]   拉起一个或多个根包（多包链式：逐根展开"
             " packages[]、跨根共享去重、首见启动一次）");
    log_line("  --cmd <值>              （--run 语境）把 <值> 按空白拆词追加为"
             "最近追加根包 entry 的参数（exe 与 python 同构）");
    log_line("                          依赖包的参数由其父包 request.json 的 "
             "packages 声明（对象形态 {name, args[]}），合并口径："
             "CLI --cmd 优先、request 声明次之，重复词不追加");
    log_line("  --ready-ms <毫秒>       每包启动后的进程存活短窗口"
             "（未指定时 exe 200ms / python 3000ms，0 = 跳过；显式指定对所有包通用）");
    log_line("  --reinstall-deps        强制重装依赖（跳过关键依赖实测导入）；"
             "默认按关键模块实测导入 + 版本约束判定跳过安装");
    log_line("  --log-dir <目录>        子进程 stdout/stderr 双写到独立控制台窗口与该"
             "目录下逐包独立日志文件（UTF-8）");
    log_line("                          默认落各包目录/log；不指定本开关也会落盘"
             "（depth/rgb 发送段崩溃取证）");
    log_line("  --smoke [帧数]          自动事件冒烟（默认 420 帧），"
             "到时自动关窗退出");
    log_line("  --shot <路径> / --shot-frame <帧号>  指定帧读后缓冲写 PNG 截图");
    log_line("  --mock                  一键切回 mock 数据（不建立订阅）");
    log_line("  --stats-every <帧>      每 N 帧打一行 RX 计数与分片统计"
             "（0 = 关闭）");
    log_line("  --inject-home           自动化验收：帧 120/160/200/240 "
             "自动下发 home_point 与快捷指令");
    log_line("  --resize-test / --dropdown-test      T4 取证探针"
             "（五区重排 / 下拉弹层）");
    log_line("");
    log_line("日志过滤（默认关闭，关闭时输出与未引入过滤前逐字节一致）:");
    log_line("  --log-filter <规则串>    只放行整行含任一规则的行"
             "（include 白名单；逗号分隔，可重复给出，多值取并集）");
    log_line("  --log-exclude <规则串>   丢弃整行含任一规则的行"
             "（exclude 黑名单；逗号分隔，可重复，多值取并集）");
    log_line("                          规则为整行子串匹配（整行已含 [HH:MM:SS.mmm] "
             "前缀与 [INF]/[TX]/[RX] 标签），非正则");
    log_line("                          判定顺序：先 exclude 命中即丢弃；"
             "再要求 include 非空时必须命中；include 为空则仅受 exclude 约束");
    log_line("                          环境变量 ROBOT_CONTROL_LOG_FILTER / "
             "ROBOT_CONTROL_LOG_EXCLUDE 同名同义，命令行给出的规则优先于环境变量");
    log_line("                          只给 --log-filter 或 --log-exclude 之一即启用；"
             "两者都未给出则过滤保持关闭");
    log_line("");
    log_line("优先级: --help > --list > --run（同传时 --help 胜出早退；"
             "--list 仍先于 --run 判定）");
    log_line("");
    log_line("示例:");
    log_line("  rocore.exe --help");
    log_line("  rocore.exe --help sim_robot_node");
    log_line("  rocore.exe --list");
    log_line("  rocore.exe --run sim_robot_node --smoke 100");
    log_line("  rocore.exe --run sim_robot_node --cmd \"--duration 5\" --smoke 600");
    log_line("  rocore.exe --run sim_robot_node --cmd \"--duration 4\" "
             "ext_node_demo --cmd \"--duration 12\" --smoke 900");
    log_line("  rocore.exe --run sim_robot_node --log-exclude \"env 探测\"");
    log_line("  rocore.exe --run sim_robot_node --log-filter \"[INF],[TX]\" "
             "--log-exclude \"[bridge]\"");
}

#if defined(_WIN32)
/// --help 转发超时（毫秒）：argparse/--help 应秒回，超时即杀掉 entry 防挂死
static constexpr DWORD kHelpTimeoutMs = 10000;
#endif

/// 3 期 T2：--help <包名> 转发 —— 定位/校验包后以匿名管道捕获 entry 进程
/// 自身 --help 的 stdout/stderr，原样回传 rocore stdout，返回值透传 entry
/// 退出码。方案 R4/D5：这是 1 期 D6「不接管管道」原则的唯一例外，仅本路径
/// 捕获子进程输出；entry --help 失败（非 0）或超时 → rocore 非零退出并报错。
/// 包名非法/包不存在/包无效/entry 缺失 → 报错退出 1（不进 GUI、无残留进程）。
static int forward_package_help(const std::string& pkg_name) {
#if defined(_WIN32)
    // ① 包名校验（D8 口径，复用 package_manager 的 is_valid_pkg_name）
    if (!robot_control::is_valid_pkg_name(pkg_name)) {
        log_info("--help 包名非法（非空、不含路径分隔符与 ..）: " + pkg_name);
        return 1;
    }
    // ② 定位 + D2 校验（复用 package_manager 的包目录扫描与 request 解析）
    const std::filesystem::path pkg_dir = robot_control::package_dir_of(
        robot_control::package_root_dir(), pkg_name);
    std::error_code ec;
    if (!std::filesystem::is_directory(pkg_dir, ec)) {
        log_info("--help 包不存在: " + pkg_name + "（可用 --list 查看有效包名）");
        return 1;
    }
    robot_control::package_request req;
    if (!robot_control::load_package(pkg_dir, req)) {
        log_info("--help 包无效（request.json 缺失或未通过 D2 校验）: " + pkg_name);
        return 1;
    }
    // ③ entry 解析与预检（与 launch_one 同口径：相对包目录解析绝对路径）
    std::filesystem::path entry_abs =
        std::filesystem::absolute(req.dir / req.entry, ec);
    if (ec) entry_abs = req.dir / req.entry;
    if (!std::filesystem::is_regular_file(entry_abs)) {
        log_info("--help entry 文件不存在: " +
                 robot_control::u8_to_narrow(entry_abs.u8string()));
        return 1;
    }

    // ④ 组装 entry --help 命令行（exe 直启；python 优先 D3 venv 解释器，
    //    缺失回退 PATH 的 python。help 路径不创建/不重建 venv、不跑探测、
    //    不装依赖 —— argparse 的 --help 只需解释器与标准库）
    std::wstring cmdline;
    std::string cmd_utf8;
    if (req.type == "exe") {
        const std::string entry_utf8 =
            robot_control::u8_to_narrow(entry_abs.u8string());
        cmdline = L"\"" + entry_abs.wstring() + L"\" --help";
        cmd_utf8 = "\"" + entry_utf8 + "\" --help";
    } else {
        std::filesystem::path py = robot_control::package_root_dir() / ".venv" /
                                   ("python-" + req.python) / "Scripts" /
                                   "python.exe";
        std::error_code py_ec;
        if (!std::filesystem::is_regular_file(py, py_ec)) {
            py = std::filesystem::path(L"python");   // PATH 回退
        }
        const std::string py_utf8 = robot_control::u8_to_narrow(py.u8string());
        const std::string entry_utf8 =
            robot_control::u8_to_narrow(entry_abs.u8string());
        cmdline = L"\"" + py.wstring() + L"\" -u \"" + entry_abs.wstring() +
                  L"\" --help";
        cmd_utf8 = "\"" + py_utf8 + "\" -u \"" + entry_utf8 + "\" --help";
    }
    log_info("--help 转发 [" + req.name + "]: " + cmd_utf8 + "  cwd=" +
             robot_control::u8_to_narrow(req.dir.u8string()));

    // ⑤ 匿名管道捕获 stdout+stderr（R4 例外：仅本路径接管输出）
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;              // 子进程继承写端
    HANDLE h_read = nullptr;
    HANDLE h_write = nullptr;
    if (!CreatePipe(&h_read, &h_write, &sa, 0)) {
        log_info("--help 创建管道失败，GetLastError=" +
                 std::to_string(GetLastError()));
        return 1;
    }
    SetHandleInformation(h_read, HANDLE_FLAG_INHERIT, 0);   // 读端不给子进程

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    if (si.hStdInput == INVALID_HANDLE_VALUE) si.hStdInput = nullptr;
    si.hStdOutput = h_write;               // stdout 与 stderr 合流进同一管道
    si.hStdError = h_write;
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> buf(cmdline.begin(), cmdline.end());
    buf.push_back(L'\0');

    // python 子进程：临时置 PYTHONUTF8=1（同 launch_one 口径，保证子进程
    // 输出与 rocore 的 UTF-8 stdout 同流），跑完原样还原（含原本不存在）。
    const bool py_child = (req.type == "python");
    std::wstring py_prev;
    if (py_child) {
        const DWORD need = GetEnvironmentVariableW(L"PYTHONUTF8", nullptr, 0);
        if (need > 0) {
            std::vector<wchar_t> tmp(need, L'\0');
            const DWORD got =
                GetEnvironmentVariableW(L"PYTHONUTF8", tmp.data(), need);
            if (got > 0 && got < need) py_prev.assign(tmp.data(), got);
        }
    }
    const bool py_set = py_child && py_prev != L"1";
    if (py_set) SetEnvironmentVariableW(L"PYTHONUTF8", L"1");
    // CREATE_NO_WINDOW：不弹新窗口；输出全走管道（cwd = 包目录，同 launch_one）
    const BOOL created = CreateProcessW(nullptr, buf.data(), nullptr, nullptr,
                                        TRUE, CREATE_NO_WINDOW, nullptr,
                                        req.dir.wstring().c_str(), &si, &pi);
    if (py_set) {
        SetEnvironmentVariableW(L"PYTHONUTF8",
                                py_prev.empty() ? nullptr : py_prev.c_str());
    }
    CloseHandle(h_write);   // 父进程关掉写端副本，剩余写端只在子进程侧
    if (!created) {
        log_info("--help 启动 entry 失败，GetLastError=" +
                 std::to_string(GetLastError()));
        CloseHandle(h_read);
        return 1;
    }

    // ⑥ 循环排空管道并等待退出：只读已到达的数据、永不阻塞在 ReadFile ——
    //    即便子孙进程仍握着写端也不会挂死；超时即 TerminateProcess。
    std::string captured;
    char chunk[4096];
    auto drain = [&] {
        for (;;) {
            DWORD avail = 0;
            if (!PeekNamedPipe(h_read, nullptr, 0, nullptr, &avail, nullptr) ||
                avail == 0) {
                break;
            }
            const DWORD want = avail < sizeof(chunk)
                                   ? avail
                                   : static_cast<DWORD>(sizeof(chunk));
            DWORD got = 0;
            if (!ReadFile(h_read, chunk, want, &got, nullptr) || got == 0) break;
            captured.append(chunk, got);
        }
    };
    bool timed_out = false;
    const auto t0 = std::chrono::steady_clock::now();
    for (;;) {
        drain();
        const DWORD rc = WaitForSingleObject(pi.hProcess, 20);
        if (rc == WAIT_OBJECT_0) {
            drain();   // 退出后读尽残余数据
            break;
        }
        if (rc != WAIT_TIMEOUT) {
            log_info("--help 等待 entry 失败，wait_rc=" + std::to_string(rc) +
                     "，GetLastError=" + std::to_string(GetLastError()));
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 3000);
            drain();
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            CloseHandle(h_read);
            return 1;
        }
        const auto elapsed_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - t0)
                .count();
        if (elapsed_ms >= kHelpTimeoutMs) {
            timed_out = true;
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 3000);
            drain();
            break;
        }
    }
    DWORD exit_code = 0;
    if (GetExitCodeProcess(pi.hProcess, &exit_code) == 0) exit_code = 1;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(h_read);

    // ⑦ 原样回传（不加头尾、不改字节）后按 entry 退出码语义收尾。
    //    捕获字节已含子进程 CRT 文本模式翻译出的 \r\n，若再经本进程文本模式
    //    写出会被二次翻译成 \r\r\n（破坏原样透传）——临时切 _O_BINARY 写出、
    //    写完立即恢复文本模式，rocore 自身日志行的控制台回车换行不受影响。
    if (!captured.empty()) {
        const int fd_out = _fileno(stdout);
        const int prev_mode = _setmode(fd_out, _O_BINARY);
        std::fwrite(captured.data(), 1, captured.size(), stdout);
        std::fflush(stdout);
        if (prev_mode != -1) _setmode(fd_out, prev_mode);
    }
    if (timed_out) {
        log_info("--help 转发超时（" + std::to_string(kHelpTimeoutMs) +
                 "ms 已终止 entry）: " + req.name);
        return 1;
    }
    if (exit_code != 0) {
        log_info("--help 转发失败：entry 退出码 " + std::to_string(exit_code) +
                 "（包 " + req.name + "）");
    }
    return static_cast<int>(exit_code);
#else
    (void)pkg_name;
    log_info("--help 转发仅实现于 Windows（非 Windows 占位）");
    return 1;
#endif
}

// 签名必须为 (int, char**)：SDL.h 会把 main 宏改写为 extern "C" 的 SDL_main，
// 参数匹配才得到 C linkage 符号供 SDL2main.lib 解析（同 大庚剑阵 先例）。
int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    // 2026-12-26 T1/T2：控制台中继模式早退 —— 持有 CREATE_NEW_CONSOLE 分配的
    // 独立控制台，拉起真实包 entry 并双写其 stdout/stderr 到控制台与日志文件。
    // 在任何 GUI/网络/子进程初始化之前分派，避免污染主程序路径。
    if (argc >= 3 && std::string(argv[1]) == "--child-console-relay") {
        return robot_control::run_console_relay(std::string(argv[2]));
    }
    // T5 取证护栏：未捕获异常或 CRT 无效参数时落日志并有序退出，避免 __fastfail
    // 0xC0000409 静默终止（与方案 C8「异常全程可取证」同口径）
    _set_invalid_parameter_handler([](const wchar_t*, const wchar_t*,
                                      const wchar_t*, unsigned line, uintptr_t) {
        char b[160];
        std::snprintf(b, sizeof(b), "[fatal] CRT invalid parameter line=%u", line);
        log_info(b);
        std::_Exit(3);
    });
#endif
    std::set_terminate([] {
        try {
            if (auto e = std::current_exception()) std::rethrow_exception(e);
        } catch (const std::exception& ex) {
            log_info(std::string("[fatal] uncaught exception: ") + ex.what());
        } catch (...) {
            log_info("[fatal] uncaught unknown exception");
        }
        std::_Exit(2);
    });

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
    bool t5_smoke = false;       // --t5-smoke：追加视图切换/节点绑定/格式不匹配弹窗冒烟步
    bool t5_3d_visible_ok = true; // T5 修复轮：3D→RGB→深度→3D 后的 3D 可见性断言
    bool list_packages = false;  // --list：扫描 exe 旁 package/ 打印有效包名后即退出（T1）
    // 3 期 T1：--run <包1> [包2 …] [--cmd <值>] 多根链式启动 —— run_pkgs 按 CLI
    // 出现顺序保存根包名（重复项由 start() 去重并记 WARN）；root_args 按包名保存
    // --cmd 拆词结果，只绑显式根包（依赖包查不到表项 → 无 CLI 附加参数）。
    // 4 期 T2：依赖包参数走 request.json packages 对象形态的 args 声明，由
    // package_manager::extra_args_for 合并（CLI --cmd 优先、request 声明次之，
    // CLI 已给出的词不重复不覆盖）—— 解析期此处无需改动。
    std::vector<std::string> run_pkgs;
    std::map<std::string, std::vector<std::string>> root_args;
    std::string run_last_root;   // 最近追加的根包名（--cmd 的绑定目标）
    bool run_has_root = false;   // 是否已有根包（--cmd 前置校验）
    bool run_arg_bad = false;    // --run 缺包名 / --cmd 缺前置根包 / --cmd 缺值
    // 3 期 T2：--help 双形态（方案 §6 T2）—— 不带包名 = 自身用法全表；
    // 带包名 = 定位包后管道转发 entry 自身 --help 输出。优先级高于 --list/--run。
    bool help_requested = false;
    std::string help_pkg;        // --help 后随包名（空 = 自身用法表）
    // 2 期 T3 新增：--ready-ms <毫秒> 每包启动后进程存活短窗口；
    // 2026-12-25 T2：-1 = 未显式指定（exe 默认 200ms / python 默认 3000ms），
    // 0 = 跳过，显式非负值对所有包通用。
    long ready_ms = -1;
    // 4 期 T8：--reinstall-deps 无值 flag（强制重装依赖，跳过安装跳过优化）
    bool reinstall_deps = false;
    // 4 期 T9 / 2026-12-26 T1/T2：--log-dir <目录>（可选）—— 子进程
    // stdout/stderr 双写到独立控制台窗口与该目录下逐包独立日志文件；
    // 默认空 = 落各包目录/log，独立控制台窗口始终创建。
    std::string child_log_dir;
    bool log_dir_arg_bad = false;    // --log-dir 缺值
    // T4 新增：日志过滤（方案 C5，默认关闭）—— --log-filter / --log-exclude 可重复
    // 给出、亦可逗号分隔，多值取并集；环境变量同名同义，命令行优先。
    // 规则串按 ANSI→UTF-8 归一，与日志文本（源码 UTF-8）同编码比对。
    std::vector<std::string> cli_log_filter;
    std::vector<std::string> cli_log_exclude;
    bool log_filter_given = false;    // 命令行是否给过 --log-filter
    bool log_exclude_given = false;   // 命令行是否给过 --log-exclude
    bool log_arg_bad = false;         // --log-filter/--log-exclude 缺规则值
    // --cmd 消费：取下一个 token 整体作为命令值（以 -- 开头也照取），按空白拆词后
    // 追加到最近追加的根包；缺值或其前无根包 → run_arg_bad（报错非零退出）。
    auto take_cmd_value = [&](int& idx) {
        if (idx + 1 >= argc || !argv[idx + 1]) {
            run_arg_bad = true;   // --cmd 缺值
            return;
        }
        const std::string val = argv[++idx];
        if (!run_has_root) {
            run_arg_bad = true;   // --cmd 前无根包
            return;
        }
        split_cmd_words(argv_bytes_to_utf8(val), root_args[run_last_root]);
    };
    // --log-filter/--log-exclude 取值：取下一个 token 整体（以 -- 开头也照取，
    // 规则本身可能以 -- 或方括号开头），逗号拆分为多条规则追加到 dst。
    auto take_log_rules = [&](int& idx, std::vector<std::string>& dst) {
        if (idx + 1 >= argc || !argv[idx + 1]) {
            log_arg_bad = true;   // 缺规则值
            return;
        }
        const std::string val = argv[++idx];
        const std::vector<std::string> rules =
            split_log_rules(argv_bytes_to_utf8(val));
        dst.insert(dst.end(), rules.begin(), rules.end());
    };
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i] ? argv[i] : "";
        if (a == "--smoke") {
            smoke_frames = t5_smoke ? 620 : 420;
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
        } else if (a == "--t5-smoke") {
            t5_smoke = true;
            if (smoke_frames == 420) smoke_frames = 620;
        } else if (a == "--help") {
            // 3 期 T2：--help 双形态 —— 下一 token 不以 -- 开头即视为包名
            // （包名字节按 ANSI→UTF-8 归一，与 --run 包名/--cmd 值同口径）
            help_requested = true;
            if (i + 1 < argc && argv[i + 1]) {
                const std::string nxt = argv[i + 1];
                if (!nxt.empty() && nxt.rfind("--", 0) != 0) {
                    help_pkg = argv_bytes_to_utf8(argv[++i]);
                }
            }
        } else if (a == "--list") {
            list_packages = true;
        } else if (a == "--run") {
            // 3 期 T1：进入 run 子句 —— 第 1 个 token = 根包名（沿用单包现状；
            // 若恰为 --cmd 则判「--cmd 前无根包」报错），此后循环消费：
            //   --cmd <值>            取下一 token 整体为命令值并绑到最近根包
            //   非 -- 开头 token      追加为新根包
            //   其余 -- 开头 token    结束子句，交回主循环处理（--smoke/--list…）
            if (i + 1 >= argc || !argv[i + 1]) {
                run_arg_bad = true;                       // --run 缺包名参数
            } else if (std::string(argv[i + 1]) == "--cmd") {
                run_arg_bad = true;                       // --cmd 前无根包
            } else if (std::string(argv[i + 1]) == "--help") {
                // 3 期 T2：--run --help 视为帮助 flag 而非包名（--help 优先级
                // 高于 --run，消费后走早退打印用法；原先该位置会被当成包名
                // 判「包目录不存在」，两种写法均以 --help 胜出收口）
                help_requested = true;
                ++i;
            } else {
                run_pkgs.push_back(argv_bytes_to_utf8(argv[++i]));
                run_last_root = run_pkgs.back();
                run_has_root = true;
                while (i + 1 < argc && argv[i + 1]) {
                    const std::string t = argv[i + 1];
                    if (t == "--cmd") {
                        ++i;
                        take_cmd_value(i);
                    } else if (t.rfind("--", 0) == 0) {
                        break;   // 已知/未知全局 flag：结束 run 子句交回主循环
                    } else {
                        run_pkgs.push_back(argv_bytes_to_utf8(t));
                        run_last_root = run_pkgs.back();
                        ++i;
                    }
                }
            }
        } else if (a == "--cmd") {
            // run 子句之外的 --cmd（子句已结束或从未 --run）：口径同子句内
            take_cmd_value(i);
        } else if (a == "--ready-ms" && i + 1 < argc && argv[i + 1]) {
            // 2 期 T3：每包启动后进程存活短窗口毫秒数；0 = 跳过存活探测
            ready_ms = std::strtol(argv[++i], nullptr, 10);
            if (ready_ms < 0) ready_ms = 0;
        } else if (a == "--reinstall-deps") {
            // 4 期 T8：无值 flag，强制重装依赖（跳过安装跳过优化）
            reinstall_deps = true;
        } else if (a == "--log-dir") {
            // 4 期 T9：子进程日志目录（可选，缺值即报错）；路径按 ANSI→UTF-8
            // 归一，与日志/包目录同口径（非 ASCII 目录不会被窄串解释错）
            if (i + 1 < argc && argv[i + 1]) {
                child_log_dir = argv_bytes_to_utf8(argv[++i]);
            } else {
                log_dir_arg_bad = true;
            }
        } else if (a == "--log-filter") {
            // T4：日志过滤白名单（可重复 / 逗号分隔，多值取并集）
            log_filter_given = true;
            take_log_rules(i, cli_log_filter);
        } else if (a == "--log-exclude") {
            // T4：日志过滤黑名单（可重复 / 逗号分隔，多值取并集）
            log_exclude_given = true;
            take_log_rules(i, cli_log_exclude);
        }
    }
    // 截图默认帧落在 T4 取点/图层步骤之后（390 < 420 收尾），便于一图取证

    // ---- 3 期 T2（方案 §6 T2）：--help 自身用法表 / --help <包> 转发 ----
    // 优先级高于 --list 与 --run：同传时 --help 胜出早退 —— 不建窗、不进 GUI、
    // 零子进程启动（--help <包> 的管道捕获是 1 期 D6 不接管管道的唯一例外，
    // 方案 R4/D5，README §2.1.3 写明）。包名非法/不存在/无效 → 报错退出 1。
    if (help_requested) {
        if (help_pkg.empty()) {
            print_rocore_usage();
            return 0;
        }
        return forward_package_help(help_pkg);
    }

    // ---- T4（方案 C5）：日志过滤装配 —— 可选开关，默认关闭 ----
    // 取值优先级：命令行 --log-filter/--log-exclude > 环境变量
    // ROBOT_CONTROL_LOG_FILTER/ROBOT_CONTROL_LOG_EXCLUDE > 不启用。
    // 装在 --list 之前，使 --list/--run 全路径都受同一套规则约束；--help 早退在
    // 前面，用法表始终完整可见（帮助文本不被用户规则裁掉）。
    // 未启用时不调用 set_log_filter，也不打印任何新行 —— 输出与引入过滤前一致。
    if (log_arg_bad) {
        log_info("--log-filter/--log-exclude 缺少规则值（日志过滤未启用）");
        return 1;
    }
    robot_control::LogFilterConfig log_filter_cfg;
    log_filter_cfg.include_rules_ =
        log_filter_given
            ? cli_log_filter
            : robot_control::split_log_rules(
                  argv_bytes_to_utf8(read_env_text("ROBOT_CONTROL_LOG_FILTER")));
    log_filter_cfg.exclude_rules_ =
        log_exclude_given
            ? cli_log_exclude
            : robot_control::split_log_rules(
                  argv_bytes_to_utf8(read_env_text("ROBOT_CONTROL_LOG_EXCLUDE")));
    const bool log_filter_on = !log_filter_cfg.include_rules_.empty() ||
                               !log_filter_cfg.exclude_rules_.empty();
    if (log_filter_on) {
        // 状态行在安装规则之前打印：这一行本身不受过滤约束，任何规则组合下
        // 都能在输出里取到当前过滤口径（避免状态行被自己的规则吞掉）。
        log_info("日志过滤: 启用 来源=" +
                 std::string(log_filter_given || log_exclude_given
                                 ? "命令行"
                                 : "环境变量") +
                 "  include=[" +
                 robot_control::log_rules_text(log_filter_cfg.include_rules_) +
                 "]  exclude=[" +
                 robot_control::log_rules_text(log_filter_cfg.exclude_rules_) +
                 "]  （未命中 include 或命中 exclude 的行丢弃）");
        robot_control::set_log_filter(log_filter_cfg);
    }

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

    // ---- T2（包启动器方案 §6 T2）：--run <包名…> [--cmd <值>] ----
    // 定位/校验（D8）→ packages[] 链式展开（D4 子先父后、环即中止；3 期 T1 多根
    // 按 CLI 顺序逐根展开、共享 done 集跨根去重）→ models 存在性（D8 仅告警）
    // → 逐包启动（D6：exe 直启 / python venv+装依赖+启 entry；根包 --cmd 拆词
    // 结果追加 entry argv）→ 全部成功才继续进 GUI；任一步失败：回收已启动
    // 子进程 + 非零退出 + 不建窗。
    // launcher 是 RAII：后续任何 return（network::init 失败、建窗失败…）以及正常
    // 收尾，都会经析构/shutdown 回收全部子进程（D5）。
    robot_control::package_launcher launcher;
    if (run_arg_bad) {
        log_info(run_pkgs.empty()
                     ? "--run 缺少包名参数（可用 --list 查看有效包名）"
                     : "--cmd 参数错误（其前无根包或缺命令值），--run 中止"
                       "（可用 --list 查看有效包名）");
        return 1;
    }
    if (log_dir_arg_bad) {
        log_info("--log-dir 缺少目录参数（子进程日志未启用）");
        return 1;
    }
    if (!run_pkgs.empty() && !child_log_dir.empty()) {
        // 4 期 T9 / 2026-12-26 T1/T2：--log-dir 覆盖日志目录（空 = 落各包目录/log，
        // 独立控制台窗口在任何情况下都创建）
        launcher.set_child_log_dir(utf8_to_path(child_log_dir));
    }
    if (!run_pkgs.empty()) {
        // 2 期 T3 / 2026-12-25 T2：仅显式 --ready-ms 时覆盖 launcher 默认窗口
        // （未指定时 exe 200ms / python 3000ms，分别给 exe 快速启动与 python 冷启动）
        if (ready_ms >= 0) launcher.set_ready_timeout(ready_ms);
        // 4 期 T8：--reinstall-deps 传入 launcher（强制重装依赖）
        launcher.set_reinstall_deps(reinstall_deps);
        // 3 期 T1：--cmd 按包名建表传入 launcher（只含显式根包，依赖包不绑；
        // 依赖包 request 声明 args 由 launcher 展开结果读取合并，4 期 T2）
        launcher.set_root_args(root_args);
        if (!launcher.start(run_pkgs)) {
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
    // 组播出口/入组接口：配置 multicast.interface，默认回环（见 app_config.h）
    const std::string& mcast_iface = cfg.multicast_interface;
    log_info("配置: " + cfg.note);
    log_info("组播: " + cfg.multicast_group + ":" + std::to_string(cfg.multicast_port) +
             "  接口=" + mcast_iface +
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
    // 组播接口显式绑回环：本机多网卡时内核不保证选回环，组播会落到物理网卡
    // 进入局域网（TTL=1 只阻止跨路由转发，不阻止上局域网），挤占同局域网设备
    node->enable_multicast_discovery(cfg.multicast_group, cfg.multicast_port,
                                     mcast_iface);
    log_info("node=robot_control_ui 已启动，组播发现 " + cfg.multicast_group + ":" +
             std::to_string(cfg.multicast_port) + " 接口=" + mcast_iface);

    // T5：组播载荷 transport（§4.4 二进制轨：scan/cloud/depth/map/costmap/path）
    const bool mcast_ok = node->enable_udp_mcast(cfg.multicast_group, cfg.multicast_port,
                                                 mcast_iface);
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
    // 2b. T5 数据链路：固定 10 订阅（无 image/depth）+ 视图人工绑定动态订阅
    // ================================================================
    data_bridge bridge;
    // 格式不匹配时仅由主线程每帧 pump_popup_errors() 弹库已有的 popup_manager::show_info，
    // 传输线程绝不触碰非线程安全的弹窗单例（主循环显式 render/handle_event）
    bridge.set_format_error_callback([](const std::string& title,
                                        const std::string& message) {
        ui::control::popup_manager::instance().show_info(title, message);
    });
    if (t5_smoke) bridge.set_error_throttle_ms(0);   // 冒烟逐条取证，不被限频吞掉
    if (!use_mock) {
        const int n_subs = bridge.attach(node, mcast, cfg);
        log_info("[bridge] 已建立 " + std::to_string(n_subs) +
                 " 个固定订阅（无 image/depth；JSON 轨：odom/battery/tf/heartbeat/hello；"
                 "二进制轨：scan/pointcloud/map/costmap/path）");
        if (n_subs == 0) {
            log_info("[bridge] 无订阅建立成功 → 保持 mock 取值（记录在检查点）");
        }
    } else {
        log_info("[bridge] --mock：不建立订阅，界面沿用 mock_data/view_data 取值");
    }

    // 静态包清单 + 运行时发现节点汇集（默认不订阅任何 camera 话题）
    robot_control::node_registry::registry node_reg;
    node_reg.update_static(robot_control::list_package_names(), cfg);
    log_info("[nodes] 静态包清单 " + std::to_string(node_reg.count()) + " 个");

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

    // T5：中央区单视图状态与 RHI 图像显示件（深度/RGB 均走 rhi::device/command_buffer）
    robot_control::image_view::renderer image_view;
    view_format::view_kind current_view = view_format::view_kind::scene3d;
    std::uint64_t last_depth_seq = 0;
    std::uint64_t last_rgb_seq = 0;
    bool image_error_shown = false;
    {
        std::vector<std::string> names;
        for (const auto& n : node_reg.nodes()) names.push_back(n.name);
        five_zone.set_nodes(names);
        five_zone.set_topics(robot_control::node_registry::camera_topic_options(cfg));
    }
    five_zone.set_view_mode_handler([&](view_format::view_kind kind) {
        current_view = kind;
        image_error_shown = false;
        log_info(std::string("[view] switch single view -> ") +
                 view_format::view_kind_name(kind));
    });
    five_zone.set_bind_handler([&](view_format::view_kind kind,
                                   const std::string& node_name,
                                   const std::string& topic) {
        if (kind == view_format::view_kind::count) {
            bridge.unbind_view_stream(view_format::view_kind::depth);
            bridge.unbind_view_stream(view_format::view_kind::rgb);
            five_zone.set_binding_text("Bindings: none");
            log_info("[bind] all camera views unbound");
            return;
        }
        const std::string payload =
            robot_control::node_registry::payload_type_of_topic(topic, cfg);
        const std::string camera = node_reg.camera_of(node_name);
        const bool ok = bridge.bind_view_stream(
            kind, node_name, topic,
            payload.empty() ? std::string("unknown_type") : payload, camera);
        char b[256];
        std::snprintf(b, sizeof(b), "D:%s R:%s",
                      bridge.binding(view_format::view_kind::depth).bound ? "on" : "off",
                      bridge.binding(view_format::view_kind::rgb).bound ? "on" : "off");
        five_zone.set_binding_text(std::string("Bindings: ") + b);
        log_info(std::string("[bind] ") + (ok ? "OK " : "REJECT ") +
                 view_format::view_kind_name(kind) + " <- " + node_name + " " + topic);
    });

    // ---- T4/T5：中央 3D 视图（engine 相机 + ui 渲染件）+ 取点工具状态机 ----
    robot_control::scene_view view;
    view.set_mock_layers(use_mock);   // T5：false = 图层由 data_bridge 每帧回填
    // T3：相机输入控制器（默认工具 move_camera；每帧同步视口）
    robot_control::camera_input cam_input(view.camera());
    {
        const ui::rect vr = five_zone.center_view_rect();
        cam_input.set_viewport(vr.x, vr.y, vr.width, vr.height);
    }
    {
        // 2 期 T4（方案 D3）：模型跟随根包 —— --run 根包的 request.models[0]
        // 相对包目录解析绝对路径；未声明（或声明项文件不存在）回退 exe 旁
        // assets/robot.stl（回退时告警留证）。日志打印「模型来源」与最终路径。
        // 3 期 T1（方案 R7）：多根时 root_package 取首个 CLI 根包，models[0]
        // 随首根，与根包出现顺序一致。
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
        cam_input.set_enabled(t == ui::interaction::pick_tool::move_camera);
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

    // 修复轮 2 · ③ / T3 相机取证：每次相机交互打一行 yaw/pitch/distance/eyez/target
    // （须在事件监听注册前声明，监听 lambda 以 [&] 捕获）
    auto cam_state = [&view](const char* tag) {
        const auto& c = view.camera();
        char b[400];
        std::snprintf(b, sizeof(b),
                      "[camera] %s yaw=%.4f pitch=%.4f distance=%.4f "
                      "eyez=%.4f target=(%.4f,%.4f,%.4f)",
                      tag, c.yaw, c.pitch, c.distance, c.eye().z,
                      c.target.x, c.target.y, c.target.z);
        return std::string(b);
    };
    // T3 启动机位取证：yaw=0、pitch=-1.26、17° 俯角、eyez >= 0
    log_info(cam_state("initial pose"));
    int zoom_px = 0, zoom_py = 0;   // ③ zoom-toward-cursor 取证光标像素点

    // ---- 事件冒烟（方案 §5 风险 2）：RHI context 的 process_events 是空实现，
    //      事件必须外部推入 —— 这里注册到 rhi_ui_context 的处理器，
    //      由 window_manager 全局监听器把泵出来的事件 dispatch_event 外推进来。----
    if (ui_ctx) {
        // T3：Ctrl 按下/抬起与失焦，供 Ctrl+左键 orbit 判别
        ui_ctx->add_event_listener(ui::ui_event_type::key_down,
            [&](const ui::ui_event& e) {
                cam_input.on_event(e);
                return false;
            });
        ui_ctx->add_event_listener(ui::ui_event_type::key_up,
            [&](const ui::ui_event& e) {
                cam_input.on_event(e);
                return false;
            });
        ui_ctx->add_event_listener(ui::ui_event_type::focus_loss,
            [&](const ui::ui_event& e) {
                cam_input.on_event(e);
                return false;
            });
        ui_ctx->add_event_listener(ui::ui_event_type::mouse_motion,
            [&](const ui::ui_event& e) {
                int nx = state.mouse_x;
                int ny = state.mouse_y;
                if (const auto* m = e.mouse()) {
                    nx = m->x;
                    ny = m->y;
                }
                state.mouse_x = nx;
                state.mouse_y = ny;
                ++state.motion_events;
                state.last_event = event_name(e.type);
                // T3：左键拖动 pan / Ctrl+左键拖动 orbit / 右键无副作用
                cam_input.on_event(e);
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
                // T3：视口内按键分流 —— 取点工具交给工具状态机，
                //     Move Camera 交给左键 pan / Ctrl+左键 orbit；右键不参与
                if (view.contains(state.mouse_x, state.mouse_y)) {
                    if (!picker.on_mouse_down(state.mouse_x, state.mouse_y, button)) {
                        cam_input.set_enabled(
                            picker.tool() == ui::interaction::pick_tool::move_camera);
                        cam_input.on_event(e);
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
                cam_input.on_event(e);
                // 取点：抬起时仍在视口内 → 产出一次 pick 回调
                picker.on_mouse_up(x, y, button);
                return false;
            });
        ui_ctx->add_event_listener(ui::ui_event_type::mouse_wheel,
            [&](const ui::ui_event& e) {
                int steps = 0;
                if (const auto* m = e.mouse()) steps = m->wheel_y;
                state.last_event = event_name(e.type);
                if (steps != 0) {
                    // 用最近一次鼠标移动位置作为缩放锚点（SDL_GetMouseState 在无焦点/
                    // 合成事件下可能滞后），与修复轮 2 既有口径一致
                    const ui::ui_event localized =
                        ui::ui_event::mouse_wheel(state.mouse_x, state.mouse_y, 0, steps);
                    if (cam_input.on_event(localized)) {
                        // 修复轮 2 · ③：滚轮朝向光标缩放，地面约束下 eyez >= 0
                        const std::string ztag =
                            "zoom_toward cursor (px=" + std::to_string(state.mouse_x) +
                            "," + std::to_string(state.mouse_y) +
                            ", steps=" + std::to_string(steps) + ")";
                        log_info(cam_state(ztag.c_str()));
                    }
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
        // T5：弹窗优先消费事件（popup_manager 不自动挂场景，须显式 handle_event）
        ui::ui_event popup_event = e;
        if (ui::control::popup_manager::instance().handle_event(popup_event)) return true;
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
        ui::control::popup_manager::instance().set_window_size(w, h);

        // ---- T5：数据链路回填（订阅线程写快照 → 本帧拷进 UI/图层数据）----
        // 必须在 layout 之后、draw 之前：本帧 3D 用的就是最新一帧话题数据。
        if (bridge.attached()) {
            if (bridge.pump(view.data())) {
                five_zone.refresh_from_data();   // 状态条/状态栏跟最新订阅值
            }
        }
        // 传输线程入队的格式错误只在主线程消费，弹窗与 set_window_size/handle_event/render 同线程
        bridge.pump_popup_errors();

        // ---- T4：中央视口与取点视口跟随五区布局 ----
        {
            const ui::rect vr = five_zone.center_view_rect();
            view.set_view_rect(vr.x, vr.y, vr.width, vr.height, h);
            picker.set_viewport(vr.x, vr.y, vr.width, vr.height);
            cam_input.set_viewport(vr.x, vr.y, vr.width, vr.height);
        }

        gl_adapter->begin_frame();                 // make_current + 清屏 + UI begin
        gl_adapter->begin_3d_scene();              // 开深度测试
        // T5：中央区单视图切换（3D / Depth / RGB）；3D 视图不再平铺深度图
        if (current_view == view_format::view_kind::scene3d) {
            view.draw();                           // 中央 3D：九类图层（深度平铺已移除）
        } else if (image_view.init()) {
            const ui::rect vr = five_zone.center_view_rect();
            if (current_view == view_format::view_kind::depth) {
                const auto f = bridge.depth_frame();
                if (f.valid && f.seq != last_depth_seq) {
                    if (image_view.upload_depth(f)) last_depth_seq = f.seq;
                }
            } else {
                const auto f = bridge.rgb_frame();
                if (f.valid && f.seq != last_rgb_seq) {
                    if (image_view.upload_rgb(f)) last_rgb_seq = f.seq;
                }
            }
            image_view.draw(vr.x, vr.y, vr.width, vr.height, h);
        } else if (!image_error_shown) {
            image_error_shown = true;
            log_info("[view] RHI image renderer init failed: " + image_view.last_error());
            ui::control::popup_manager::instance().show_info(
                "View shader error", image_view.last_error());
        }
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
            // T5：库弹窗显式渲染（不自动加进场景）
            ui::control::popup_manager::instance().render(
                ui_ctx ? ui_ctx->get_renderer() : nullptr);
        }
        gl_adapter->finish_ui_overlay();           // UI end_frame + present

        // ---- 3D+UI 同帧截图：必须在 swap 之前读后缓冲（swap 后读到的是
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
            // T5：节点列表随运行时发现刷新（静态清单保留；不建立任何默认 camera 订阅）
            node_reg.update_discovered(peers, cfg);
            node_reg.update_master(robot_control::node_registry::registry::fetch_master_nodes(), cfg);
            std::vector<std::string> names;
            int n_static = 0, n_mcast = 0, n_master = 0;
            for (const auto& n : node_reg.nodes()) {
                names.push_back(n.name);
                if (n.source == "static") ++n_static;
                else if (n.source == "mcast") ++n_mcast;
                else if (n.source == "master") ++n_master;
            }
            const std::string detail = "static=" + std::to_string(n_static) +
                                       " mcast=" + std::to_string(n_mcast) +
                                       " master=" + std::to_string(n_master);
            five_zone.set_nodes(names, detail);
            log_info("[nodes] 已知节点 " + std::to_string(names.size()) +
                     " 个（静态 + 组播发现 + Master 在线）");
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
                // T3：Ctrl+左键拖拽 → orbit（yaw 变化，eye.z >= 0）
                log_info(cam_state("verify Ctrl+LMB orbit drag"));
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
                // T3 取证：左键平移后的相机状态（target 应随拖拽变化，eyez >= 0）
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
            } else if (pending_verify == 18) {
                log_info("[t5-smoke] verify left_page=" +
                         std::to_string(five_zone.left_page()) + " (expect 3 Nodes)");
            } else if (pending_verify == 19) {
                log_info("[t5-smoke] verify popup visible=" +
                         std::string(ui::control::popup_manager::instance().has_popup()
                                         ? "yes" : "no") + " (expect yes)");
            } else if (pending_verify == 20) {
                log_info("[t5-smoke] verify popup after ESC=" +
                         std::string(ui::control::popup_manager::instance().has_popup()
                                         ? "yes" : "no") + " (expect no, process alive)");
            } else if (pending_verify == 21) {
                log_info("[t5-smoke] verify dynamic_subscriptions=" +
                         std::to_string(bridge.dynamic_subscription_count()) +
                         " view=" + view_format::view_kind_name(current_view));
            } else if (pending_verify == 22) {
                log_info("[t5-smoke] verify dynamic_subscriptions after Unbind=" +
                         std::to_string(bridge.dynamic_subscription_count()) +
                         " (expect 0)");
            } else if (pending_verify == 23) {
                log_info("[t5-smoke] verify popup from transport thread=" +
                         std::string(ui::control::popup_manager::instance().has_popup()
                                         ? "yes" : "no") + " (expect yes)");
            } else if (pending_verify == 24) {
                log_info("[t5-smoke] verify popup after ESC (transport thread)=" +
                         std::string(ui::control::popup_manager::instance().has_popup()
                                         ? "yes" : "no") + " (expect no, process alive)");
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
                // T3：Ctrl+左键拖拽 → orbit（相机 yaw 应变化，eye.z >= 0）
                const ui::rect vr = five_zone.center_view_rect();
                if (vr.width > 0) {
                    const int cx = vr.x + vr.width / 2;
                    const int cy = vr.y + vr.height / 2;
                    push_smoke_motion(sdl_window_id, cx, cy);
                    push_smoke_key(sdl_window_id, SDLK_LCTRL, true);
                    push_smoke_down(sdl_window_id, cx, cy, SDL_BUTTON_LEFT);
                    push_smoke_motion(sdl_window_id, cx + 80, cy + 30);
                    push_smoke_up(sdl_window_id, cx + 80, cy + 30, SDL_BUTTON_LEFT);
                    push_smoke_key(sdl_window_id, SDLK_LCTRL, false);
                    log_info("[smoke] Ctrl+LMB drag in view (" +
                             std::to_string(cx) + "," + std::to_string(cy) +
                             ") -> (" + std::to_string(cx + 80) + "," +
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
            } else if (smoke_step == 393) {
                // T3：切回 Move Camera，保证后续左键拖拽走 pan 而非取点
                motion_to(five_zone.tool_rect(0));
                click_at(five_zone.tool_rect(0), "tool Move Camera (T3 pan)");
            } else if (smoke_step == 395) {
                // T3：视口内左键拖拽 (+60,+40) → pan（after 见 verify 14）
                const ui::rect vr = five_zone.center_view_rect();
                if (vr.width > 0) {
                    const int sx = vr.x + vr.width * 3 / 4;
                    const int sy = vr.y + vr.height / 3;
                    push_smoke_motion(sdl_window_id, sx, sy);
                    push_smoke_down(sdl_window_id, sx, sy, SDL_BUTTON_LEFT);
                    push_smoke_motion(sdl_window_id, sx + 60, sy + 40);
                    push_smoke_up(sdl_window_id, sx + 60, sy + 40, SDL_BUTTON_LEFT);
                    log_info("[smoke] LMB drag in view (" + std::to_string(sx) + "," +
                             std::to_string(sy) + ") -> (" + std::to_string(sx + 60) +
                             "," + std::to_string(sy + 40) + ")");
                    pending_verify = 14;
                }
            } else if (smoke_step == 397) {
                // T3 取证：右键拖拽对相机零副作用（留出后续绑定其他功能）
                const ui::rect vr = five_zone.center_view_rect();
                if (vr.width > 0) {
                    const int sx = vr.x + vr.width / 3;
                    const int sy = vr.y + vr.height / 4;
                    log_info(cam_state("before RMB drag"));
                    push_smoke_motion(sdl_window_id, sx, sy);
                    push_smoke_down(sdl_window_id, sx, sy, SDL_BUTTON_RIGHT);
                    push_smoke_motion(sdl_window_id, sx + 90, sy + 60);
                    push_smoke_up(sdl_window_id, sx + 90, sy + 60, SDL_BUTTON_RIGHT);
                }
            } else if (smoke_step == 398) {
                log_info(cam_state("after RMB drag (expect unchanged)"));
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
            // ===================== T5 单视图 / 动态绑定 / 格式弹窗冒烟 =====================
            } else if (t5_smoke && smoke_step == 425) {
                motion_to(five_zone.left_tab_rect(3));
                click_at(five_zone.left_tab_rect(3), "left tab Nodes");
                pending_verify = 18;
            } else if (t5_smoke && smoke_step == 440) {
                click_at(five_zone.node_cycle_rect(1), "node cycle next");
            } else if (t5_smoke && smoke_step == 450) {
                click_at(five_zone.bind_button_rect(0), "Bind Depth");
            } else if (t5_smoke && smoke_step == 460) {
                click_at(five_zone.view_mode_rect(1), "view mode Depth");
            } else if (t5_smoke && smoke_step == 470) {
                // 注入格式不匹配：Depth 视图绑定 image_msg 话题 → popup_manager::show_info
                const bool ok = bridge.bind_view_stream(
                    view_format::view_kind::depth, "injected_bad_node",
                    cfg.topic_image_stereo, "image_msg");
                log_info("[t5-smoke] mismatch bind returned " +
                         std::string(ok ? "true" : "false") + " (expect false)");
                pending_verify = 19;
            } else if (t5_smoke && smoke_step == 480) {
                // ESC 关闭 popup_manager::show_info（长消息折行后高度变化，不依赖固定按钮坐标）
                push_smoke_key(sdl_window_id, SDLK_ESCAPE, true);
                push_smoke_key(sdl_window_id, SDLK_ESCAPE, false);
                log_info("[t5-smoke] push ESC to close mismatch popup");
                // 弹窗关闭动画约 13 帧，留足 18 帧后再验证并继续点击
            } else if (t5_smoke && smoke_step == 498) {
                pending_verify = 20;
            } else if (t5_smoke && smoke_step == 505) {
                click_at(five_zone.view_mode_rect(2), "view mode RGB");
                bridge.bind_view_stream(view_format::view_kind::rgb,
                                        "stereo_camera_node_rgb",
                                        cfg.topic_image_stereo, "image_msg", "stereo");
                pending_verify = 21;
            } else if (t5_smoke && smoke_step == 515) {
                click_at(five_zone.bind_button_rect(2), "Unbind");
                pending_verify = 22;
            } else if (t5_smoke && smoke_step == 525) {
                // 真实传输线程触发路径：重新绑定 RGB，再从独立线程经组播发布坏帧，
                // 由 mcast recv 线程执行 on_view_image → 入队 → 主线程消费弹窗
                bridge.bind_view_stream(view_format::view_kind::rgb,
                                        "stereo_camera_node_rgb",
                                        cfg.topic_image_stereo, "image_msg", "stereo");
            } else if (t5_smoke && smoke_step == 527 && mcast_ok && mcast) {
                image_msg bad;
                bad.seq = 9901;
                bad.width = 4;
                bad.height = 3;
                bad.channels = 4;   // RGB 视图要求 3 通道 → 传输线程拒绝并报错
                bad.step = 16;
                bad.codec = 0;
                bad.data.assign(48, 77);
                const auto blob = message::node::payload_traits<image_msg>::to_bytes(bad);
                std::thread publisher([mcast, topic = cfg.topic_image_stereo, blob]() {
                    mcast->publish_binary(topic, blob);
                });
                publisher.join();
                log_info("[t5-smoke] transport-thread injected malformed image_msg on " +
                         cfg.topic_image_stereo + " (channels=4, expect 3)");
            } else if (t5_smoke && smoke_step == 536) {
                pending_verify = 23;
            } else if (t5_smoke && smoke_step == 538) {
                // ESC 关掉传输线程触发的弹窗（popup_manager 拦截，不触发主程序退出）
                push_smoke_key(sdl_window_id, SDLK_ESCAPE, true);
                push_smoke_key(sdl_window_id, SDLK_ESCAPE, false);
                log_info("[t5-smoke] push ESC to close transport-thread popup");
            } else if (t5_smoke && smoke_step == 556) {
                pending_verify = 24;
            } else if (t5_smoke && smoke_step == 558) {
                click_at(five_zone.view_mode_rect(0), "view mode 3D");
                bridge.unbind_view_stream(view_format::view_kind::rgb);
            } else if (t5_smoke && smoke_step == 560) {
                log_info("[t5-smoke] done: 3D depth raster values=" +
                         std::to_string(view.data().depth.values.size()) +
                         " (expect 0), view=" + view_format::view_kind_name(current_view));
            } else if (t5_smoke && smoke_step == 568) {
                // T5 修复轮 P0：不移动视角，依次 3D→RGB→深度→3D，验证 3D 可见性
                click_at(five_zone.view_mode_rect(2), "view mode RGB (P0 cycle)");
            } else if (t5_smoke && smoke_step == 578) {
                click_at(five_zone.view_mode_rect(1), "view mode Depth (P0 cycle)");
            } else if (t5_smoke && smoke_step == 588) {
                click_at(five_zone.view_mode_rect(0), "view mode 3D (P0 cycle)");
            } else if (t5_smoke && smoke_step == 600) {
                const int lit = measure_3d_view_lit_pixels(
                    w, h, five_zone.center_view_rect());
                constexpr int kMinLit = 200;
                t5_3d_visible_ok = (lit >= kMinLit);
                char vb[256];
                std::snprintf(vb, sizeof(vb),
                              "[t5-smoke] verify 3d_visible_after_rgb_depth_3d=%s lit=%d threshold=%d view=%s",
                              t5_3d_visible_ok ? "yes" : "no", lit, kMinLit,
                              view_format::view_kind_name(current_view));
                log_info(vb);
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
        image_view.destroy();
    } else {
        view.abandon();     // 窗口已关 → GL 上下文已毁，只丢句柄不碰 GL
        image_view.abandon();
    }

    {
        const json msg = {{"node", "robot_control_ui"},
                          {"reason", "window_closed"},
                          {"frames", frame_index}};
        shutdown_pub.publish(msg);
        log_tx(cfg.topic_shutdown, msg.dump());
    }

    try {
        wm.shutdown_all();
        log_info("窗口已全部关闭");
    } catch (const std::exception& e) {
        log_info(std::string("[shutdown] WARN wm.shutdown_all exception: ") + e.what());
    } catch (...) {
        log_info("[shutdown] WARN wm.shutdown_all unknown exception");
    }

    // T5：先反注册数据桥订阅（避免关闭过程中回调踩已析构对象）
    // 注意：was_real 必须在 detach() 之前取 —— detach 会把 attached_ 置 false，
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
    return t5_3d_visible_ok ? 0 : 2;
}
