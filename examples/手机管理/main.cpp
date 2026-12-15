/**
 * @file main.cpp
 * @brief 手机管理（phone）—— adb 设备管理主程序：设备列表 / 屏幕流实时显示 / 帮助
 *
 * 交付位置：examples/手机管理（原 tests/communication/adb/adb_demo.cpp 的能力迁入）
 *
 * 命令（详见 --help）：
 * - --list：adb devices -l 快照，按列打印 serial / state / model / transport；
 * - --show <serial> [codec] [--分辨率 <尺寸>]：建会话 → 启动屏幕流 → 逐帧解码显示；
 *   codec 可选 auto|h264|h265|png（默认 auto）；
 * - --help：命令格式 / 参数 / 示例 / 查找顺序；无参数调用等价 --help（exit 0）。
 *
 * 显示尺寸（--分辨率，只影响显示，不改变采集）：
 * - --分辨率 720p / --分辨率 1080p：常规分辨率，横竖由帧朝向自适应；
 * - --分辨率 <宽>:<高>：显式显示尺寸，帧等比缩放进该框，不拉伸变形。
 *   程序截图后先缩放到该尺寸再显示，窗口尺寸跟随缩放结果。
 *
 * 依赖可执行文件查找顺序（adb / ffmpeg 统一）：
 * 显式参数（--adb / --ffmpeg）> 程序位置（file 模块提供）/bin/<名称>/<exe>
 * > 程序位置/res/bin/<名称>/<exe>（兼容旧布局）> 环境变量 > PATH。
 *
 * 采集尺寸与显示比例（自适应横竖屏）：
 * - 采集尺寸取设备当前显示几何（dumpsys window displays 的 cur=WxH）的同朝向等比缩小版
 *   （长边 ≤1280），避免 screenrecord 把异朝向内容缩放并信箱化；
 * - 后台线程轮询显示几何，旋转/尺寸变化即重启屏幕流换采集尺寸，窗口按帧真实比例缩放；
 * - 探针在网络设备下走多源回退（见 phone_pipe.hpp 的 display_watcher 注释）。
 *
 * 退出码：0 成功；1 运行失败（依赖不可用 / 设备失败 / 无采集能力 / 解码失败）；2 用法或显示能力错误。
 */

#include "phone_pipe.hpp"

#include "communication/adb/adb_client.hpp"
#include "communication/adb/adb_config.hpp"
#include "communication/adb/adb_error.hpp"
#include "communication/adb/adb_session.hpp"
#include "communication/adb/screen_stream.hpp"
#include "message/print.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#if defined(MYLIB_PHONE_WITH_OPENCV)
#include <opencv2/highgui.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#endif

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

using namespace std::chrono_literals;

namespace {

constexpr int k_fallback_width = 720;   ///< 取不到设备显示几何时的兜底采集宽度
constexpr int k_fallback_height = 1280; ///< 取不到设备显示几何时的兜底采集高度
constexpr const char* k_window = "phone";
constexpr int k_startup_timeout_sec = 30; ///< 首帧等待上限（超过判无采集能力）
constexpr int k_geometry_poll_ms = 900;   ///< 显式几何轮询目标周期（常驻 shell 内 dumpsys）
/// 两次几何重启的最小间隔：旋转过渡期偶发中间值时不抖动着反复重启
constexpr auto k_geometry_restart_gap = std::chrono::milliseconds(2500);

// -----------------------------------------------------------------------------
// 参数
// -----------------------------------------------------------------------------
enum class phone_command { none, help, list, show };

struct phone_options {
    phone_command command = phone_command::none;
    std::string serial;
    std::string codec = "auto"; ///< auto|h264|h265|png
    std::string adb_path;       ///< 显式 adb 路径（覆盖查找顺序）
    std::string ffmpeg_path;    ///< 显式 ffmpeg 路径（覆盖查找顺序）
    phone::display_spec display;///< 显示尺寸（--分辨率）
    int duration_sec = 0;       ///< 0 = 一直显示到 q/ESC
};

void print_usage(std::ostream& os) {
    os <<
        "手机管理（phone）—— adb 设备管理：设备列表 / 屏幕流实时显示\n"
        "\n"
        "用法：\n"
        "  phone --list\n"
        "  phone --show <serial> [codec] [--show <分辨率>]\n"
        "  phone --showscreen <serial> [codec] [--show <分辨率>]\n"
        "  phone --help\n"
        "\n"
        "命令：\n"
        "  --list                          列出当前 adb 设备（serial / state / model / transport）\n"
        "  --showscreen <serial> [codec]   连接设备并实时显示屏幕流；\n"
        "                                  codec 可选 auto|h264|h265|png（默认 auto = h264→h265→png）\n"
        "  --show <serial> [codec]         --showscreen 的等价写法\n"
        "  --show <分辨率>                 显示尺寸链条：接到 --showscreen 之后，指定显示大小\n"
        "  -h, --help                      打印本帮助（无参数调用等价 --help）\n"
        "\n"
        "通用选项：\n"
        "  --adb <path>         显式 adb 可执行文件路径（覆盖下面的查找顺序）\n"
        "  --ffmpeg <path>      显式 ffmpeg 可执行文件路径（覆盖下面的查找顺序）\n"
        "  --duration-sec <n>   运行 n 秒后自动退出（默认 0 = 一直显示到 q/ESC）\n"
        "\n"
        "显示尺寸（--show <分辨率>，只影响显示，不改变设备侧采集尺寸）：\n"
        "  720p                 1280x720，竖屏帧自动切成 720x1280\n"
        "  1080p                1920x1080，竖屏帧自动切成 1080x1920\n"
        "  <宽>:<高>            显式显示尺寸（如 1000:600），帧等比缩放进该框，不拉伸变形\n"
        "  程序截图后缩放到该尺寸再显示；窗口尺寸跟随缩放结果。\n"
        "  链条示例：--showscreen emulator-5554 --show 1080p\n"
        "  别名：--分辨率 / --resolution / --show-size（与 --show <分辨率> 等价）\n"
        "\n"
        "依赖可执行文件查找顺序（adb 与 ffmpeg 一致）：\n"
        "  1) 显式参数 --adb / --ffmpeg（路径无效直接报错，不回退）\n"
        "  2) 程序位置/bin/<名称>/<exe>            （<名称> = ADB、FFMPEG）\n"
        "  3) 程序位置/res/bin/<名称>/<exe>        （兼容仓库既有 res/bin 布局）\n"
        "  4) 环境变量 MYLIB_ADB_PATH / MYLIB_FFMPEG_PATH\n"
        "  5) PATH\n"
        "  程序位置由 file 模块解析真实 exe 路径，与当前工作目录无关。\n"
        "\n"
        "采集尺寸与显示比例：\n"
        "  H.26x 路径的采集尺寸按设备当前显示几何自动选择：同朝向、同比例的等比缩小版\n"
        "  （竖屏 720x1280 / 横屏 1280x720 等）。设备旋转时自动重启屏幕流与解码管线，\n"
        "  窗口按帧真实比例等比缩放（窗口层面缩放，画布里不加黑边）。\n"
        "  PNG 模式走 screencap -p，不受上述采集尺寸约束：输出为设备原生分辨率。\n"
        "\n"
        "示例：\n"
        "  phone --list\n"
        "  phone --show emulator-5554\n"
        "  phone --showscreen 127.0.0.1:16480 h264 --show 1080p\n"
        "  phone --showscreen emulator-5554 --show 720p --duration-sec 10\n"
        "  phone --showscreen emulator-5554 --show 1000:600\n"
        "  phone --adb E:\\Environment\\cmd\\ADB\\adb.exe --list\n"
        "\n"
        "环境变量：\n"
        "  MYLIB_ADB_PATH       adb 可执行文件路径（未给 --adb 且在程序目录未命中时生效）\n"
        "  MYLIB_FFMPEG_PATH    ffmpeg 可执行文件路径（同上）\n"
        "  MYLIB_PHONE_FRAME_DUMP  非空时每种帧尺寸各存一帧 PNG 到该目录（诊断用）\n"
        "\n"
        "退出码：\n"
        "  0 成功；1 运行失败（依赖不可用 / 设备连不上 / 无采集能力 / 解码失败）；\n"
        "  2 用法错误或显示能力不可用（无 OpenCV / 无 GUI）\n";
}

/**
 * @brief 选项名匹配（兼容中文选项的两种 argv 编码）
 * @details Windows 下 argv 由 CRT 按系统 ANSI 代码页(GBK)给出，而源文件/控制台是 UTF-8。
 *          同一个 --分辨率 可能以 UTF-8 或 GBK 字节到达，两种都接受，避免「选项明明写了却
 *          报未知参数」。
 * @param given 实际 argv token
 * @param utf8_name 选项名的 UTF-8 文本
 * @param wide_name 选项名的宽字符文本（用于生成 ANSI 字节）
 */
bool option_is(const std::string& given, const char* utf8_name, const wchar_t* wide_name) {
    if (given == utf8_name) return true;
#if defined(_WIN32)
    const int len = ::WideCharToMultiByte(CP_ACP, 0, wide_name, -1, nullptr, 0, nullptr, nullptr);
    if (len > 1) {
        std::string acp(static_cast<std::size_t>(len - 1), '\0');
        if (::WideCharToMultiByte(CP_ACP, 0, wide_name, -1, acp.data(), len, nullptr, nullptr) > 1) {
            if (given == acp) return true;
        }
    }
#endif
    return false;
}

bool is_codec_name(const std::string& s) {
    return s == "auto" || s == "h264" || s == "h265" || s == "png";
}

bool parse_seconds(const char* text, int& out) {
    if (text == nullptr || *text == '\0') return false;
    char* end = nullptr;
    const long value = std::strtol(text, &end, 10);
    if (end == text || *end != '\0' || value < 0 || value > 86400) return false;
    out = static_cast<int>(value);
    return true;
}

/// @return true 解析成功；失败时 err 给出原因（调用方打印用法并 exit 2）
bool parse_args(int argc, char** argv, phone_options& opt, std::string& err) {
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto need_value = [&](std::string& out) {
            if (i + 1 >= argc) return false;
            out = argv[++i];
            return true;
        };
        if (a == "-h" || a == "--help") {
            opt.command = phone_command::help;
        } else if (a == "--list") {
            if (opt.command != phone_command::none && opt.command != phone_command::list) {
                err = "--list 与 --show 不能同时使用";
                return false;
            }
            opt.command = phone_command::list;
        } else if (a == "--show") {
            // --show 两种用法（按取值区分，互不冲突）：
            //   --show <serial> [codec]        —— 显示命令（等价 --showscreen）
            //   --show 720p|1080p|<X>:<Y>      —— 显示尺寸链条，作用于随后的 --showscreen
            if (i + 1 >= argc) {
                err = "--show 需要设备序列号或分辨率：--show <serial> | --show 720p";
                return false;
            }
            const std::string value = argv[i + 1];
            phone::display_spec maybe_spec;
            std::string spec_err;
            if (phone::parse_display_spec(value, maybe_spec, spec_err)) {
                ++i;
                opt.display = maybe_spec;
            } else {
                if (opt.command != phone_command::none && opt.command != phone_command::show) {
                    err = "--show 与 --list 不能同时使用";
                    return false;
                }
                ++i;
                opt.serial = value;
                opt.command = phone_command::show;
                // 可选 codec：紧跟 serial 且不以 '-' 开头的下一个参数
                if (i + 1 < argc && argv[i + 1][0] != '-') {
                    const std::string codec = argv[++i];
                    if (!is_codec_name(codec)) {
                        err = "未知 codec: " + codec + "（可选 auto|h264|h265|png）";
                        return false;
                    }
                    opt.codec = codec;
                }
            }
        } else if (a == "--showscreen") {
            // 原 adb_demo 命令名：--showscreen <serial> [codec]，可接 --show <分辨率>
            if (opt.command != phone_command::none && opt.command != phone_command::show) {
                err = "--showscreen 与 --list 不能同时使用";
                return false;
            }
            std::string serial;
            if (!need_value(serial) || serial.empty() || serial[0] == '-') {
                err = "--showscreen 需要设备序列号：--showscreen <serial> [codec]";
                return false;
            }
            opt.serial = serial;
            opt.command = phone_command::show;
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                const std::string codec = argv[++i];
                if (!is_codec_name(codec)) {
                    err = "未知 codec: " + codec + "（可选 auto|h264|h265|png）";
                    return false;
                }
                opt.codec = codec;
            }
        } else if (a == "--adb") {
            if (!need_value(opt.adb_path) || opt.adb_path.empty()) {
                err = "--adb 需要 adb 可执行文件路径";
                return false;
            }
        } else if (a == "--ffmpeg") {
            if (!need_value(opt.ffmpeg_path) || opt.ffmpeg_path.empty()) {
                err = "--ffmpeg 需要 ffmpeg 可执行文件路径";
                return false;
            }
        } else if (option_is(a, "--分辨率", L"--分辨率") || a == "--resolution" ||
                   a == "--show-size") {
            std::string value;
            if (!need_value(value) || value.empty()) {
                err = a + " 需要分辨率参数（720p | 1080p | <宽>:<高>）";
                return false;
            }
            if (!phone::parse_display_spec(value, opt.display, err)) {
                return false;
            }
        } else if (a == "--duration-sec") {
            std::string v;
            if (!need_value(v) || !parse_seconds(v.c_str(), opt.duration_sec)) {
                err = "--duration-sec 需要非负整数（秒，上限 86400）";
                return false;
            }
        } else {
            err = "未知参数: " + a;
            return false;
        }
    }
    return true;
}

// -----------------------------------------------------------------------------
// --list
// -----------------------------------------------------------------------------
int run_list(const phone_options& opt) {
    // 走统一查找顺序：显式 > 程序目录 bin/ADB > res/bin/ADB > MYLIB_ADB_PATH > PATH
    const phone::tool_lookup adb =
        phone::find_tool(opt.adb_path, "ADB", {"adb.exe", "adb"}, "MYLIB_ADB_PATH");
    if (!adb.ok()) {
        std::cerr << "[phone] adb 不可用: " << adb.error << "\n"
                  << "       可用 --adb <path> 指定，或放到「程序目录/bin/ADB/」。\n";
        return 1;
    }
    print(MES::_inf, "[phone] adb=" + adb.path + "（来源: " + adb.origin + "）");

    auto devices = comm::adb::adb_client::list_devices(adb.path);
    if (!devices.ok()) {
        std::cerr << "[phone] 设备列表失败: " << devices.error_string() << "\n"
                  << "       请检查 adb server 状态与外设连接。\n";
        return 1;
    }
    const auto& list = devices.value();
    if (list.empty()) {
        std::cout << "未发现设备\n"
                  << "  提示：先 adb connect host:port，或用 --adb <path> 指定 adb。\n";
        return 0;
    }

    auto text = [](const std::string& s) { return s.empty() ? std::string("-") : s; };
    std::size_t w_serial = std::string("serial").size();
    std::size_t w_state = std::string("state").size();
    std::size_t w_model = std::string("model").size();
    std::size_t w_transport = std::string("transport").size();
    for (const auto& d : list) {
        w_serial = std::max(w_serial, d.serial.size());
        w_state = std::max(w_state, d.state.size());
        w_model = std::max(w_model, text(d.model).size());
        w_transport = std::max(w_transport, text(d.transport_id).size());
    }
    const int pad = 2;
    std::cout << std::left << std::setw(static_cast<int>(w_serial) + pad) << "serial"
              << std::setw(static_cast<int>(w_state) + pad) << "state"
              << std::setw(static_cast<int>(w_model) + pad) << "model"
              << "transport\n";
    for (const auto& d : list) {
        std::cout << std::left << std::setw(static_cast<int>(w_serial) + pad) << d.serial
                  << std::setw(static_cast<int>(w_state) + pad) << d.state
                  << std::setw(static_cast<int>(w_model) + pad) << text(d.model)
                  << text(d.transport_id) << "\n";
    }
    std::size_t online = 0;
    for (const auto& d : list) {
        if (d.online()) ++online;
    }
    std::cout << "共 " << list.size() << " 台设备（在线 " << online << " 台）\n";
    return 0;
}

// -----------------------------------------------------------------------------
// --show
// -----------------------------------------------------------------------------
#if defined(MYLIB_PHONE_WITH_OPENCV)
/// 叠加统计行（就地修改；字号随帧宽缩放，避免 1080p/4K 帧上字太小）
void draw_overlay(cv::Mat& img, const comm::adb::stream_stats& st, std::uint64_t decoded,
                  double elapsed_s) {
    const double fps = decoded / std::max(0.001, elapsed_s);
    const std::string overlay =
        std::string("codec=") + comm::adb::codec_name(st.current_codec) +
        " seq=" + std::to_string(st.seq_last) +
        " fps=" + std::to_string(static_cast<int>(fps)) +
        " restarts=" + std::to_string(st.restarts) +
        " drops=" + std::to_string(st.drops) + " bytes=" + std::to_string(st.bytes);
    const double font_scale = std::max(0.5, std::min(1.8, img.cols / 1280.0 * 0.6));
    cv::putText(img, overlay, {8, static_cast<int>(std::lround(24 * font_scale / 0.6))},
                cv::FONT_HERSHEY_SIMPLEX, font_scale, {0, 255, 0},
                std::max(1, static_cast<int>(std::lround(2 * font_scale / 0.6))));
}

/**
 * @brief 按「显示尺寸」算出帧缩放后的像素尺寸与窗口尺寸（两者恒等）
 * @details 修复「首帧模糊 + 关窗重开后窗口变大一圈」：
 *          - 旧实现把帧等比缩到屏幕 85% 预算后再交给 imshow，OpenCV 又把它二次缩放塞进
 *            窗口 ⇒ 一次多余的插值（模糊）＋ 每次窗口尺寸都在预算内重新取整（逐次漂移）；
 *          - 现在缩放只由本函数决定一次，窗口像素尺寸 == 缩放后帧尺寸，
 *            imshow 时 WINDOW_NORMAL 按 1:1 呈现，不再有第二次插值；
 *          - 未指定 --show 时同样按屏幕预算只缩一次，窗口取同一结果，仍不会漂移。
 * @param frame_w/frame_h 解码帧尺寸
 * @param spec 显示尺寸（未指定时按屏幕预算）
 * @param out_w/out_h 输出：缩放后的帧像素尺寸（同时是窗口客户区尺寸）
 */
void compute_display_size(int frame_w, int frame_h, const phone::display_spec& spec, int& out_w,
                          int& out_h) {
    if (frame_w <= 0 || frame_h <= 0) {
        out_w = 0;
        out_h = 0;
        return;
    }
    if (spec.set) {
        const phone::frame_box box = spec.box_for_frame(frame_w, frame_h);
        // 等比缩放进目标框（允许放大：--show 的语义就是显示大小），比例不同时留边由画布补
        const double scale = std::min(static_cast<double>(box.width) / frame_w,
                                      static_cast<double>(box.height) / frame_h);
        out_w = std::max(1, static_cast<int>(std::lround(frame_w * scale)));
        out_h = std::max(1, static_cast<int>(std::lround(frame_h * scale)));
        return;
    }
    const phone::frame_box budget = phone::screen_budget();
    const phone::frame_box fitted =
        phone::fit_frame_box(frame_w, frame_h, budget.width, budget.height);
    out_w = fitted.width;
    out_h = fitted.height;
}

/// 窗口像素尺寸变化时同步 resize（窗口尺寸 == 缩放后帧尺寸，保证 1:1 不二次插值）
/// @return 本次是否实际调整了窗口
bool sync_window_size(int want_w, int want_h, int& window_w, int& window_h) {
    if (want_w <= 0 || want_h <= 0) return false;
    if (want_w == window_w && want_h == window_h) return false;
    try {
        cv::resizeWindow(k_window, want_w, want_h);
    } catch (const cv::Exception& e) {
        std::cout << "[phone] 调整窗口失败: " << e.what() << "\n";
        return false;
    }
    window_w = want_w;
    window_h = want_h;
    std::cout << "[phone] 显示尺寸 " << window_w << "x" << window_h
              << "（窗口与画面 1:1，无二次缩放）\n";
    return true;
}

/**
 * @brief 把一帧缩放成显示尺寸（允许放大；比例不同时居中补黑）
 * @details 缩放只发生在这里一次：返回图像的像素尺寸 == 之后窗口的像素尺寸，
 *          imshow 不会再插值。用户关掉窗口后（imshow 会自行重建窗口），
 *          由调用方重新 namedWindow + resizeWindow 恢复同一尺寸，因此不会「再大一圈」。
 */
cv::Mat compose_for_display(const cv::Mat& frame, const phone::display_spec& spec, int out_w,
                            int out_h) {
    if (frame.empty() || out_w <= 0 || out_h <= 0) return frame;
    cv::Mat scaled;
    if (out_w != frame.cols || out_h != frame.rows) {
        cv::resize(frame, scaled, cv::Size(out_w, out_h), 0, 0, cv::INTER_LINEAR);
    } else {
        scaled = frame;
    }
    if (!spec.set) return scaled;
    const phone::frame_box box = spec.box_for_frame(out_w, out_h);
    if (box.width == out_w && box.height == out_h) return scaled;
    // 预设尺寸下比例不完全一致：居中补黑，不拉伸变形
    cv::Mat canvas(box.height, box.width, scaled.type(), cv::Scalar(0, 0, 0));
    const int x = (box.width - scaled.cols) / 2;
    const int y = (box.height - scaled.rows) / 2;
    scaled.copyTo(canvas(cv::Rect(x, y, scaled.cols, scaled.rows)));
    return canvas;
}

/// 窗口是否已被用户关闭（imshow 会在下次调用时偷偷重建窗口，尺寸/属性都重置）
bool window_closed() {
    try {
        const double visible = cv::getWindowProperty(k_window, cv::WND_PROP_VISIBLE);
        return visible < 0.5;
    } catch (const cv::Exception&) {
        return true;
    }
}

/// 重建窗口并恢复目标尺寸（关窗后重新打开时必须走一遍，否则尺寸/缩放状态会漂移）
void recreate_window(int want_w, int want_h, int& window_w, int& window_h) {
    try {
        cv::destroyWindow(k_window);
    } catch (const cv::Exception&) {
        // 窗口本来就不存在：忽略
    }
    try {
        cv::namedWindow(k_window, cv::WINDOW_NORMAL);
        if (want_w > 0 && want_h > 0) {
            cv::resizeWindow(k_window, want_w, want_h);
        }
    } catch (const cv::Exception& e) {
        std::cout << "[phone] 重建显示窗口失败: " << e.what() << "\n";
    }
    window_w = want_w;
    window_h = want_h;
    std::cout << "[phone] 显示窗口已重建 " << want_w << "x" << want_h << "\n";
}

/// 诊断：每种帧尺寸各存一帧 PNG（MYLIB_PHONE_FRAME_DUMP=<目录>）
void dump_frame_once(const cv::Mat& img, const std::string& dir, std::vector<std::string>& saved) {
    if (dir.empty() || img.empty()) return;
    const std::string name =
        "frame_" + std::to_string(img.cols) + "x" + std::to_string(img.rows) + ".png";
    for (const auto& existing : saved) {
        if (existing == name) return;
    }
    const char tail = dir.back();
    const std::string path = dir + ((tail == '/' || tail == '\\') ? "" : "/") + name;
    if (cv::imwrite(path, img)) {
        saved.push_back(name);
        std::cout << "[phone] 保存帧 PNG: " << path << "\n";
    } else {
        // 每个尺寸只提示一次：失败通常是目录不存在/不可写（cv::imwrite 只吃 ANSI 路径）
        saved.push_back(name);
        std::cout << "[phone] 保存帧失败（目录不存在或不可写）: " << path << "\n";
    }
}
#endif

int run_show(const phone_options& opt) {
#if !defined(MYLIB_PHONE_WITH_OPENCV)
    std::cerr << "[phone] 本构建未找到 OpenCV：--show 无法解码/显示。\n"
              << "       请安装 OpenCV（如 vcpkg install opencv4）后重新配置构建，或改用 --list。\n";
    return 2;
#else
    // --- codec 映射 ---------------------------------------------------------
    std::vector<comm::adb::codec> preference;
    if (opt.codec == "h264") {
        preference = {comm::adb::codec::h264};
    } else if (opt.codec == "h265") {
        preference = {comm::adb::codec::h265};
    } else if (opt.codec == "png") {
        preference = {comm::adb::codec::png};
    } else { // auto：h264 优先（模拟器普遍无 h265），失败再退 h265 → PNG
        preference = {comm::adb::codec::h264, comm::adb::codec::h265, comm::adb::codec::png};
    }

    // --- adb / 序列号 -------------------------------------------------------
    const phone::tool_lookup adb =
        phone::find_tool(opt.adb_path, "ADB", {"adb.exe", "adb"}, "MYLIB_ADB_PATH");
    if (!adb.ok()) {
        std::cerr << "[phone] adb 不可用: " << adb.error << "\n"
                  << "       可用 --adb <path> 指定，或放到「程序目录/bin/ADB/」。\n";
        return 1;
    }
    const std::string adb_path = adb.path;
    if (auto serial_ok = comm::adb::validate_serial(opt.serial); !serial_ok.ok()) {
        std::cerr << "[phone] 序列号非法: " << opt.serial << "（" << serial_ok.error_string()
                  << "）\n";
        return 1;
    }

    // --- 显示能力（先探测，失败就不碰设备） --------------------------------
    // WINDOW_NORMAL：窗口尺寸由显示尺寸决定（见 compute_display_size/sync_window_size），
    // 不用 WINDOW_AUTOSIZE——那样窗口会被顶到图像原始像素尺寸。
    try {
        cv::namedWindow(k_window, cv::WINDOW_NORMAL);
    } catch (const cv::Exception& e) {
        std::cerr << "[phone] 无可用显示环境（cv::namedWindow 失败）：" << e.what() << "\n"
                  << "       --show 需要可交互桌面；无桌面请改用 --list 验证设备。\n";
        return 2;
    }

    // --- ffmpeg（H.26x 解码；PNG 不需要） ----------------------------------
    const bool need_ffmpeg =
        std::any_of(preference.begin(), preference.end(),
                    [](comm::adb::codec c) { return c != comm::adb::codec::png; });
    std::string ffmpeg_path;
    if (need_ffmpeg) {
        const phone::tool_lookup ffmpeg = phone::resolve_ffmpeg(opt.ffmpeg_path);
        if (!ffmpeg.ok()) {
            if (preference.size() > 1) {
                preference = {comm::adb::codec::png};
                std::cout << "[phone] 未找到 ffmpeg（程序目录 bin/FFMPEG、res/bin/FFMPEG、"
                             "MYLIB_FFMPEG_PATH、PATH 均未命中），H.26x 解码不可用，仅用 PNG 兜底\n";
            } else {
                std::cerr << "[phone] 未找到 ffmpeg：H.26x 解码需要 ffmpeg。\n"
                          << "       请把 ffmpeg.exe 放到「程序目录/bin/FFMPEG/」，或用 --ffmpeg "
                             "指定，或改用 --show <serial> png。\n";
                return 1;
            }
        } else {
            ffmpeg_path = ffmpeg.path;
            print(MES::_inf, "[phone] ffmpeg=" + ffmpeg_path + "（来源: " + ffmpeg.origin + "）");
        }
    }

    print(MES::_inf, "[phone] adb=" + adb_path + "（来源: " + adb.origin + "） serial=" +
                         opt.serial + " codec=" + opt.codec +
                         " duration=" + std::to_string(opt.duration_sec) + "s");
    print(MES::_inf, "[phone] 显示尺寸: " + opt.display.describe());

    // --- 会话 + 设备校验 ----------------------------------------------------
    comm::adb::session_options sopt;
    sopt.adb_path = adb_path;
    sopt.auto_connect = true;   // serial 含 ':' 且离线时先 adb connect（仅重试一次）
    sopt.verify_device = true;  // bind 时用 get-state 确认设备可用
    comm::adb::adb_client client(sopt);

    auto created = client.create_session(opt.serial);
    if (!created.ok()) {
        std::cerr << "[phone] 创建会话失败: " << created.error_string() << "\n";
        return 1;
    }
    auto session = created.value();
    if (auto bound = session->bind(); !bound.ok()) {
        std::cerr << "[phone] 设备连接失败: " << bound.error_string() << "\n";
        return 1;
    }
    if (!session->is_ready()) {
        std::cerr << "[phone] 设备未就绪（state=" << comm::adb::session_state_name(session->state())
                  << "）：" << session->last_error() << "\n";
        return 1;
    }

    auto screen_res = session->screen();
    if (!screen_res.ok()) {
        std::cerr << "[phone] 获取屏幕流对象失败: " << screen_res.error_string() << "\n";
        return 1;
    }
    auto screen = screen_res.value();

    // --- 采集尺寸：跟随设备当前显示几何（横竖屏） ---------------------------
    // screenrecord --size 在进程生命周期内固定，设备旋转后系统会把内容缩放后信箱化塞进
    // 旧尺寸。采集尺寸取设备当前显示几何的同比例等比缩小版，比例与朝向都跟设备一致。
    const phone::geometry_probe_result initial =
        phone::query_display_geometry(adb_path, opt.serial);
    phone::display_geometry display_geom = initial.geometry;
    int capture_w = k_fallback_width;
    int capture_h = k_fallback_height;
    if (initial.ok()) {
        const phone::display_geometry capture = phone::capture_size_for_display(initial.geometry);
        capture_w = capture.width;
        capture_h = capture.height;
        std::cout << "[phone] 设备显示几何 " << initial.geometry.to_string() << "（来源: "
                  << initial.source << "），采集尺寸 " << capture_w << "x" << capture_h
                  << "（同朝向等比缩小，避免信箱化）\n";
    } else {
        std::cout << "[phone] 未取得设备显示几何（" << initial.error << "），按兜底 " << capture_w
                  << "x" << capture_h << " 采集；旋转自适应不可用\n";
    }

    // --- 显示几何探针（必须在串流之前建好） ---------------------------------
    // 实测（网络真机 192.168.0.190:35553）：screenrecord 正在运行时，新建立的 adb 连接
    // 会被设备判成 "adb.e: device offline"，于是串流之后再起的探针永远连不上——
    // 这正是「网络连接下屏幕方向探针不可用」的真因（不是慢、也不是超时）。
    // 因此先把常驻 shell 建好并完成首次探针，再启动屏幕流。
    phone::display_watcher geometry_watcher;
    if (geometry_watcher.start(adb_path, opt.serial, k_geometry_poll_ms)) {
        const bool ready = geometry_watcher.wait_ready(phone::probe_ack_timeout_ms(opt.serial));
        if (!ready) {
            std::cout << "[phone] 显示几何探针会话未在预算内就绪（旋转自适应可能延迟生效）\n";
        } else if (const phone::display_geometry polled = geometry_watcher.latest(); polled.valid()) {
            // 启动期的一次性查询可能因淡出/抖动拿到无效几何，这里用探针结果补齐
            if (!display_geom.valid()) {
                display_geom = polled;
                const phone::display_geometry capture =
                    phone::capture_size_for_display(display_geom);
                capture_w = capture.width;
                capture_h = capture.height;
                std::cout << "[phone] 探针补齐显示几何 " << display_geom.to_string() << "（来源: "
                          << geometry_watcher.last_source() << "），采集尺寸 " << capture_w << "x"
                          << capture_h << "\n";
            }
        }
    }

    // --- 启动屏幕流 ---------------------------------------------------------
    comm::adb::stream_config scfg;
    scfg.codec_preference = preference;
    scfg.width = capture_w;
    scfg.height = capture_h;
    if (auto started = screen->start(scfg); !started.ok()) {
        std::cerr << "[phone] 屏幕流启动失败: " << started.error_string() << "\n";
        geometry_watcher.stop();
        return 1;
    }

    // --- 主循环 -------------------------------------------------------------
    const auto wall_start = std::chrono::steady_clock::now();
    const bool has_deadline = opt.duration_sec > 0;
    const auto deadline = wall_start + std::chrono::seconds(opt.duration_sec);
    auto last_geometry_restart = wall_start - k_geometry_restart_gap;

    phone::h26x_pipeline h26x("phone");
    bool h26x_started = false;
    bool decoder_dead = false;
    int decoder_w = 0; ///< 当前 ffmpeg 管线宽度（rawvideo 按此尺寸切帧）
    int decoder_h = 0; ///< 当前 ffmpeg 管线高度
    int window_w = 0;  ///< 当前显示窗口像素尺寸（== 缩放后帧尺寸，1:1 呈现）
    int window_h = 0;
    bool window_rebuilt_once = false; ///< 是否发生过「关窗后重建」（摘要诊断用）
    bool first_frame = false;     ///< 启动期是否已收到首帧
    bool first_frame_log = false; ///< 「首帧」日志是否已打印（几何重启后重置）
    bool user_quit = false;
    bool failed = false;
    std::uint64_t decoded = 0;
    std::uint64_t png_frames = 0;
    std::uint64_t size_restarts = 0;
    comm::adb::stream_stats accumulated{}; ///< 重启前的分段统计（start() 会清零 stats）
    std::vector<std::pair<std::string, std::uint64_t>> frame_sizes; ///< 各尺寸解码帧数
    const std::string dump_dir = phone::env_or_empty("MYLIB_PHONE_FRAME_DUMP");
    std::vector<std::string> dumped_frames;
    int last_key = -1;
    std::string last_error;

    auto now = [] { return std::chrono::steady_clock::now(); };
    auto elapsed_sec = [&] { return std::chrono::duration<double>(now() - wall_start).count(); };

    /// 跨几何重启累计的统计（start() 会把 stream_stats 清零，这里并入分段总量）
    auto combined_stats = [&] {
        comm::adb::stream_stats out = accumulated;
        const comm::adb::stream_stats current = screen->stats();
        out.frames += current.frames;
        out.bytes += current.bytes;
        out.restarts += current.restarts;
        out.drops += current.drops;
        out.resyncs += current.resyncs;
        out.seq_last = current.seq_last;
        out.current_codec = current.current_codec;
        out.state = current.state;
        out.last_error = current.last_error;
        return out;
    };

    /// 记录每个帧尺寸的解码帧数（诊断/验收用：证明尺寸确实跟着旋转切换）
    auto tally_frame_size = [&](int width, int height) {
        const std::string key = std::to_string(width) + "x" + std::to_string(height);
        for (auto& item : frame_sizes) {
            if (item.first == key) {
                ++item.second;
                return;
            }
        }
        frame_sizes.emplace_back(key, 1);
    };

    /// 解码出的一帧：算一次显示尺寸 → 缩放一次 → 窗口 1:1 呈现 → 叠加统计 → 显示
    /// @details 关键点（修模糊/窗口漂移）：缩放结果与窗口像素尺寸恒等，
    ///          imshow 不再做第二次插值；窗口被用户关掉后按同一尺寸重建，
    ///          不会因为 imshow 自建窗口 + 再次尺寸计算而「变大一圈」。
    auto present_frame = [&](const cv::Mat& raw_frame, int frame_w, int frame_h) {
        tally_frame_size(frame_w, frame_h);
        int out_w = 0;
        int out_h = 0;
        compute_display_size(frame_w, frame_h, opt.display, out_w, out_h);
        cv::Mat shown = compose_for_display(raw_frame, opt.display, out_w, out_h);

        if (window_closed()) {
            // 用户关掉了窗口（或窗口尚未建立）：按同一显示尺寸重建，避免尺寸漂移
            recreate_window(shown.cols, shown.rows, window_w, window_h);
            window_rebuilt_once = true;
        } else {
            sync_window_size(shown.cols, shown.rows, window_w, window_h);
        }

        const auto st = combined_stats();
        draw_overlay(shown, st, decoded, elapsed_sec());
        dump_frame_once(shown, dump_dir, dumped_frames);
        cv::imshow(k_window, shown);
        last_key = cv::waitKey(1);
    };

    /// 旋转自适应：按新几何重启屏幕流（旧进程 stop() 收尾），解码管线在首帧时按新尺寸重建
    auto restart_for_geometry = [&](const phone::display_geometry& geometry) -> bool {
        if (!geometry.valid()) return false;
        const phone::display_geometry capture = phone::capture_size_for_display(geometry);
        std::cout << "[phone] 显示几何变化 " << display_geom.to_string() << " -> "
                  << geometry.to_string() << "，重启屏幕流与解码管线（采集 " << capture.width << "x"
                  << capture.height << "）\n";
        const comm::adb::stream_stats segment = screen->stats();
        accumulated.frames += segment.frames;
        accumulated.bytes += segment.bytes;
        accumulated.restarts += segment.restarts;
        accumulated.drops += segment.drops;
        accumulated.resyncs += segment.resyncs;
        h26x.stop();
        h26x_started = false;
        decoder_dead = false;
        decoder_w = 0;
        decoder_h = 0;
        screen->stop();
        comm::adb::stream_config next = scfg;
        next.width = capture.width;
        next.height = capture.height;
        auto started = screen->start(next);
        if (!started.ok()) {
            last_error = "按显示几何重启屏幕流失败: " + started.error_string();
            std::cerr << "[phone] " << last_error << "\n";
            failed = true;
            return false;
        }
        scfg = next;
        display_geom = geometry;
        capture_w = capture.width;
        capture_h = capture.height;
        first_frame_log = false; // 新采集的首帧重新打日志：应体现 restart=1
        ++size_restarts;
        std::cout << "[phone] 屏幕流已按 " << capture_w << "x" << capture_h << " 重启（几何重启累计 "
                  << size_restarts << " 次）\n";
        return true;
    };

    while (!has_deadline || now() < deadline) {
        // 0) 旋转自适应：几何变化即换采集尺寸（限最小间隔，避免过渡期抖动重启）
        {
            const phone::display_geometry geometry = geometry_watcher.latest();
            if (geometry.valid() && geometry != display_geom &&
                now() - last_geometry_restart >= k_geometry_restart_gap) {
                if (!restart_for_geometry(geometry)) break;
                last_geometry_restart = now();
            }
        }

        auto frame_res = screen->next_frame(5);
        if (frame_res.ok()) {
            const auto& frame = frame_res.value();
            const auto codec = frame.envelope.codec_type();
            if (!first_frame_log) {
                first_frame_log = true;
                first_frame = true;
                std::cout << "[phone] 首帧 codec=" << comm::adb::codec_name(codec)
                          << " seq=" << frame.envelope.seq
                          << " restart=" << (frame.envelope.restart() ? 1 : 0)
                          << " keyframe=" << (frame.envelope.keyframe() ? 1 : 0)
                          << " payload=" << frame.payload.size() << "B\n";
            }

            if (codec == comm::adb::codec::png) {
                cv::Mat encoded(1, static_cast<int>(frame.payload.size()), CV_8UC1,
                                const_cast<char*>(frame.payload.data()));
                cv::Mat img = cv::imdecode(encoded, cv::IMREAD_COLOR);
                if (!img.empty()) {
                    ++decoded;
                    ++png_frames;
                    present_frame(img, img.cols, img.rows);
                }
            } else {
                if (!h26x_started && !decoder_dead) {
                    // 解码管线的 rawvideo 尺寸固定，必须与当前采集尺寸一致（旋转后重建）
                    decoder_w = capture_w;
                    decoder_h = capture_h;
                    std::cout << "[phone] 启动 ffmpeg 解码管线: " << comm::adb::codec_name(codec)
                              << " " << decoder_w << "x" << decoder_h << " bgr24\n";
                    h26x_started = h26x.start(ffmpeg_path, codec, decoder_w, decoder_h);
                    if (!h26x_started) {
                        decoder_dead = true;
                        decoder_w = 0;
                        decoder_h = 0;
                    }
                }
                if (h26x_started && h26x.alive()) {
                    h26x.feed(frame.payload);
                } else if (h26x_started && !decoder_dead) {
                    last_error = h26x.write_timeout()
                                     ? ("ffmpeg 写超时（连续 " +
                                        std::to_string(h26x.write_timeout_ms()) + "ms 无进展）")
                                     : ("ffmpeg 写入失败（GetLastError=" +
                                        std::to_string(h26x.write_error()) + "）");
                    const std::string tail = h26x.stderr_tail();
                    if (!tail.empty()) last_error += " stderr=" + tail;
                    std::cerr << "[phone] 解码管线失效: " << last_error << "\n";
                    decoder_dead = true;
                    h26x.stop();
                }
                if (decoder_dead) {
                    failed = true;
                    break;
                }
            }
        }

        // 排空 ffmpeg stdout（即使本轮没有新 envelope 也要收）
        if (h26x_started && !decoder_dead) {
            h26x.drain([&](const std::uint8_t* pixels) {
                ++decoded;
                cv::Mat img(decoder_h, decoder_w, CV_8UC3, const_cast<std::uint8_t*>(pixels));
                present_frame(img, decoder_w, decoder_h);
            });
        }

        if (last_key == 27 || last_key == 'q' || last_key == 'Q') {
            user_quit = true;
            break;
        }

        const auto st = combined_stats();
        if (st.state == comm::adb::stream_state::failed && !first_frame) {
            failed = true;
            last_error = st.last_error.empty() ? "屏幕流进入 failed" : st.last_error;
            break;
        }
        if (!first_frame && now() - wall_start > std::chrono::seconds(k_startup_timeout_sec)) {
            failed = true;
            last_error = st.last_error.empty()
                             ? ("启动 " + std::to_string(k_startup_timeout_sec) + "s 内未收到首帧")
                             : st.last_error;
            break;
        }
    }

    // --- 收尾 ---------------------------------------------------------------
    geometry_watcher.stop();
    h26x.stop();
    comm::adb::stream_stats total = combined_stats();
    screen->stop();
    {
        // 摘要口径与修复前一致：state/last_error 取 stop() 之后的快照（计数不受影响）
        const comm::adb::stream_stats final_snapshot = screen->stats();
        total.state = final_snapshot.state;
        total.last_error = final_snapshot.last_error;
    }
    session->close();
    try {
        cv::destroyWindow(k_window);
        cv::destroyAllWindows();
    } catch (const cv::Exception& e) {
        std::cout << "display_cleanup_error=" << e.what() << "\n";
    }

    const double total_s = elapsed_sec();
    const double fps = decoded / std::max(0.001, total_s);
    std::cout << "=== phone summary ===\n"
              << "serial=" << opt.serial << "\n"
              << "codec=" << comm::adb::codec_name(total.current_codec) << "\n"
              << "frames=" << total.frames << "\n"
              << "decoded=" << decoded
              << (png_frames > 0 ? (" (png=" + std::to_string(png_frames) + ")") : "") << "\n"
              << "fps=" << (fps > 0 ? std::to_string(fps) : "0") << "\n"
              << "restarts=" << total.restarts << "\n"
              << "size_restarts=" << size_restarts << "\n"
              << "display=" << (display_geom.valid() ? display_geom.to_string() : "unknown") << "\n"
              << "capture=" << capture_w << "x" << capture_h << "\n"
              << "show_size=" << opt.display.describe() << "\n"
              << "window=" << window_w << "x" << window_h << "\n"
              << "window_rebuilt=" << (window_rebuilt_once ? 1 : 0) << "\n"
              << "drops=" << total.drops << "\n"
              << "bytes=" << total.bytes << "\n"
              << "geometry_polls=" << geometry_watcher.polls() << "\n"
              << "geometry_hits=" << geometry_watcher.hits() << "\n"
              << "geometry_fallbacks=" << geometry_watcher.fallbacks() << "\n"
              << "geometry_command_errors=" << geometry_watcher.command_errors() << "\n"
              << "geometry_oneshot_hits=" << geometry_watcher.nonpersistent_hits() << "\n"
              << "geometry_shell_starts=" << geometry_watcher.shell_starts() << "\n"
              << "geometry_shell_restarts=" << geometry_watcher.shell_restarts() << "\n"
              << "geometry_source="
              << (geometry_watcher.last_source().empty() ? "-" : geometry_watcher.last_source())
              << "\n"
              << "frame_sizes=";
    if (frame_sizes.empty()) {
        std::cout << "-";
    } else {
        for (std::size_t i = 0; i < frame_sizes.size(); ++i) {
            std::cout << (i == 0 ? "" : ",") << frame_sizes[i].first << ":" << frame_sizes[i].second;
        }
    }
    std::cout << "\n"
              << "elapsed_sec=" << total_s << "\n"
              << "state=" << comm::adb::stream_state_name(total.state) << "\n"
              << "exit_reason=" << (user_quit ? "user" : (failed ? "failed" : "duration")) << "\n";
    if (!last_error.empty()) std::cout << "last_error=" << last_error << "\n";
    if (!geometry_watcher.last_error().empty()) {
        std::cout << "geometry_last_error=" << geometry_watcher.last_error() << "\n";
    }
    if (decoder_dead) std::cout << "decoder=off（ffmpeg 管线失效）\n";
    std::cout.flush();
    return failed ? 1 : 0;
#endif
}

} // namespace

int main(int argc, char** argv) {
    phone::enable_utf8_console();      // 控制台 UTF-8：避免 GBK 代码页把中文输出显示成乱码
    std::cout.setf(std::ios::unitbuf); // 每行立刷：异常退出时也不丢摘要

    phone_options opt;
    std::string err;
    if (!parse_args(argc, argv, opt, err)) {
        std::cerr << "[phone] " << err << "\n\n";
        print_usage(std::cerr);
        return 2;
    }
    if (opt.command == phone_command::none || opt.command == phone_command::help) {
        print_usage(std::cout);
        return 0;
    }
    if (opt.command == phone_command::list) {
        return run_list(opt);
    }
    return run_show(opt);
}
