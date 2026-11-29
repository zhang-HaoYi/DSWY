/**
 * @file adb_demo.cpp
 * @brief adb 综合 demo：设备列表 / 屏幕流实时显示 / 帮助（测试辅助程序，不纳入 ctest）
 *
 * 命令（详见 --help）：
 * - `--list`：`adb devices -l` 快照，按列打印 serial / state / model / transport；
 * - `--showscreen <serial> [codec]`：`adb_client::create_session`（auto_connect + verify_device）
 *   → `session->screen()` 启动屏幕流 → 每帧解码显示；codec 可选 auto|h264|h265|png（默认 auto）；
 * - `--help`：命令格式 / 参数 / 示例 / 环境变量；无参数调用等价 --help（exit 0）。
 *
 * 解码（库本体不解码，与观看程序共用 `adb_decode_pipe.hpp`）：
 * - H.26x：NAL payload 写入 ffmpeg 子进程 stdin，stdout 按 W*H*3 切 rawvideo bgr24 → cv::Mat；
 * - PNG：`cv::imdecode` 解 envelope payload；
 * - 显示：`cv::imshow("adb_demo")` + `cv::waitKey(1)`，q/ESC 退出；
 *   构建时无 OpenCV 或无可用 GUI 时给出可操作错误并 exit 2（不静默降级）。
 *
 * 采集尺寸与显示比例（自适应横竖屏）：
 * - 采集尺寸取设备当前显示几何（`dumpsys window displays` 的 `cur=WxH`）的同朝向等比
 *   缩小版：竖屏 720x1280 / 横屏 1280x720（长边 1280），不再固定 720x1280——固定竖屏
 *   尺寸会让 screenrecord 把横屏内容缩放并信箱化（实测非黑像素只剩 30.71%，即用户看到
 *   的「9:16 + 大黑框 + 缩小 16:9」）；缩小版与旧默认同量级，软编帧率不会掉档；
 * - 后台线程按 1s 轮询显示几何，旋转/尺寸变化即 `stop()`+`start()` 重启屏幕流换采集尺寸，
 *   同时停掉旧 ffmpeg 管线、按新尺寸重新 start（rawvideo 切帧尺寸随管线重建），窗口按
 *   帧真实比例 resize（窗口层面等比缩放，画布里不补黑边）；统计跨重启累计。
 * - 取不到显示几何时退回 720x1280 并在启动日志告警（旋转自适应不可用）。
 *
 * 设备与 adb：
 * - adb 路径：`--adb` > MYLIB_ADB_PATH > PATH；
 * - serial 含 ':' 时由 `session_options::auto_connect` 在同一进程内 `adb connect`；
 * - 设备连不上 / 无采集能力：打印错误并 exit 1。
 *
 * 退出码：0 成功；1 运行失败（adb 不可用 / 设备失败 / 无采集能力 / 解码失败）；2 用法或显示能力错误。
 */

#include "adb_decode_pipe.hpp"
#include "communication/adb/adb_client.hpp"
#include "communication/adb/adb_config.hpp"
#include "communication/adb/adb_error.hpp"
#include "communication/adb/adb_session.hpp"
#include "communication/adb/screen_stream.hpp"

#if defined(MYLIB_VIEWER_WITH_OPENCV)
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
constexpr const char* k_window = "adb_demo";
constexpr int k_startup_timeout_sec = 30; ///< 首帧等待上限（超过判无采集能力）
constexpr int k_geometry_poll_ms = 900;   ///< 显示几何轮询目标周期（常驻 shell 内 dumpsys；≤1 s）
/// 两次几何重启的最小间隔：旋转过渡期偶发中间值时不抖动着反复重启
constexpr auto k_geometry_restart_gap = std::chrono::milliseconds(2500);

// -----------------------------------------------------------------------------
// 参数
// -----------------------------------------------------------------------------
enum class demo_command { none, help, list, showscreen };

struct demo_options {
    demo_command command = demo_command::none;
    std::string serial;
    std::string codec = "auto"; ///< auto|h264|h265|png
    std::string adb_path;
    int duration_sec = 0;       ///< 0 = 一直显示到 q/ESC
};

void print_usage(std::ostream& os) {
    os <<
        "adb_demo —— adb 综合 demo（设备列表 / 屏幕流实时显示）\n"
        "\n"
        "用法：\n"
        "  adb_demo --list\n"
        "  adb_demo --showscreen <serial> [codec]\n"
        "  adb_demo --help\n"
        "\n"
        "命令：\n"
        "  --list                          列出当前 adb 设备（serial / state / model / transport）\n"
        "  --showscreen <serial> [codec]   连接设备并实时显示屏幕流；\n"
        "                                  codec 可选 auto|h264|h265|png（默认 auto = h264→h265→png）\n"
        "  -h, --help                      打印本帮助（无参数调用等价 --help）\n"
        "\n"
        "通用选项：\n"
        "  --adb <path>         显式 adb 路径（覆盖 MYLIB_ADB_PATH > PATH）\n"
        "  --duration-sec <n>   运行 n 秒后自动退出（默认 0 = 一直显示到 q/ESC；smoke 建议 5–10）\n"
        "\n"
        "采集尺寸与显示比例：\n"
        "  H.26x 路径的采集尺寸按设备当前显示几何自动选择：同朝向、同比例的等比缩小版\n"
        "  （竖屏 720x1280 / 横屏 1280x720 等），不再固定竖屏尺寸；设备旋转时自动\n"
        "  重启屏幕流与解码管线，窗口按帧真实比例等比缩放（窗口层面缩放，画布里\n"
        "  不加黑边）。取不到显示几何时退回 720x1280。\n"
        "  PNG 模式走 `screencap -p`，不受上述采集尺寸约束：输出为设备原生分辨率\n"
        "  （模拟器 1080x1920），窗口仍按帧真实比例缩放。\n"
        "\n"
        "示例：\n"
        "  adb_demo --list\n"
        "  adb_demo --showscreen emulator-5554\n"
        "  adb_demo --showscreen 127.0.0.1:16480 h264\n"
        "  adb_demo --adb E:\\Environment\\cmd\\ADB\\adb.exe --list\n"
        "  adb_demo --showscreen 127.0.0.1:16480 auto --duration-sec 10\n"
        "\n"
        "环境变量：\n"
        "  MYLIB_ADB_PATH       adb 可执行文件路径（未给 --adb 时生效）\n"
        "  PATH                 未设置 MYLIB_ADB_PATH 时在其中查找 adb.exe\n"
        "  MYLIB_DEMO_FRAME_DUMP  非空时每种帧尺寸各存一帧 PNG 到该目录（诊断黑边用）\n"
        "\n"
        "退出码：\n"
        "  0 成功；1 运行失败（adb 不可用 / 设备连不上 / 无采集能力 / 解码失败）；\n"
        "  2 用法错误或显示能力不可用（无 OpenCV / 无 GUI）\n";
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
bool parse_args(int argc, char** argv, demo_options& opt, std::string& err) {
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto need_value = [&](std::string& out) {
            if (i + 1 >= argc) return false;
            out = argv[++i];
            return true;
        };
        if (a == "-h" || a == "--help") {
            opt.command = demo_command::help;
        } else if (a == "--list") {
            if (opt.command != demo_command::none && opt.command != demo_command::list) {
                err = "--list 与 --showscreen 不能同时使用";
                return false;
            }
            opt.command = demo_command::list;
        } else if (a == "--showscreen") {
            if (opt.command != demo_command::none && opt.command != demo_command::showscreen) {
                err = "--showscreen 与 --list 不能同时使用";
                return false;
            }
            std::string serial;
            if (!need_value(serial) || serial.empty() || serial[0] == '-') {
                err = "--showscreen 需要设备序列号：--showscreen <serial> [codec]";
                return false;
            }
            opt.serial = serial;
            opt.command = demo_command::showscreen;
            // 可选 codec：紧跟 serial 且不以 '-' 开头的下一个参数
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
int run_list(const demo_options& opt) {
    auto devices = comm::adb::adb_client::list_devices(opt.adb_path);
    if (!devices.ok()) {
        std::cerr << "[demo] 设备列表失败: " << devices.error_string() << "\n"
                  << "       请检查 adb（--adb 或 MYLIB_ADB_PATH > PATH）与 adb server 状态。\n";
        return 1;
    }
    const auto& list = devices.value();
    if (list.empty()) {
        std::cout << "未发现设备\n"
                  << "  提示：先 adb connect host:port；adb 路径用 --adb <path> 或 MYLIB_ADB_PATH 指定。\n";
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
    std::cout << std::left
              << std::setw(static_cast<int>(w_serial) + pad) << "serial"
              << std::setw(static_cast<int>(w_state) + pad) << "state"
              << std::setw(static_cast<int>(w_model) + pad) << "model"
              << "transport\n";
    for (const auto& d : list) {
        std::cout << std::left
                  << std::setw(static_cast<int>(w_serial) + pad) << d.serial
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
// --showscreen
// -----------------------------------------------------------------------------
#if defined(MYLIB_VIEWER_WITH_OPENCV)
/// 叠加统计行（就地修改；字号随帧宽缩放，避免 1080p/4K 帧上字太小）
void draw_overlay(cv::Mat& img, const comm::adb::stream_stats& st, std::uint64_t decoded,
                  double elapsed_s) {
    const double fps = decoded / std::max(0.001, elapsed_s);
    const std::string overlay =
        std::string("codec=") + comm::adb::codec_name(st.current_codec) +
        " seq=" + std::to_string(st.seq_last) +
        " fps=" + std::to_string(static_cast<int>(fps)) +
        " restarts=" + std::to_string(st.restarts) +
        " drops=" + std::to_string(st.drops) +
        " bytes=" + std::to_string(st.bytes);
    const double font_scale = std::max(0.5, std::min(1.8, img.cols / 1280.0 * 0.6));
    cv::putText(img, overlay, {8, static_cast<int>(std::lround(24 * font_scale / 0.6))},
                cv::FONT_HERSHEY_SIMPLEX, font_scale, {0, 255, 0},
                std::max(1, static_cast<int>(std::lround(2 * font_scale / 0.6))));
}

/// 按帧真实宽高比调整显示窗口（窗口层面等比缩放，画面本身不补黑边）
/// @return 本次是否实际调整了窗口（比例不变则不重复 resize）
bool fit_window_to_frame(int frame_w, int frame_h, int& window_w, int& window_h) {
    if (frame_w <= 0 || frame_h <= 0) return false;
    const adb_decode::frame_box budget = adb_decode::screen_budget();
    const adb_decode::frame_box want =
        adb_decode::fit_frame_box(frame_w, frame_h, budget.width, budget.height);
    if (want.width == window_w && want.height == window_h) return false;
    try {
        cv::resizeWindow(k_window, want.width, want.height);
    } catch (const cv::Exception& e) {
        std::cout << "[demo] 调整窗口失败: " << e.what() << "\n";
        return false;
    }
    window_w = want.width;
    window_h = want.height;
    const double aspect = static_cast<double>(frame_w) / frame_h;
    std::cout << "[demo] 窗口按帧比例调整: 帧 " << frame_w << "x" << frame_h << "（比例 "
              << std::fixed << std::setprecision(3) << aspect << "）-> 窗口 " << window_w << "x"
              << window_h << "（屏幕预算 " << budget.width << "x" << budget.height << "）\n"
              << std::defaultfloat;
    return true;
}

/// 诊断：每种帧尺寸各存一帧 PNG（MYLIB_DEMO_FRAME_DUMP=<目录>），用于量非黑像素比例
void dump_frame_once(const cv::Mat& img, const std::string& dir, std::vector<std::string>& saved) {
    if (dir.empty() || img.empty()) return;
    const std::string name = "frame_" + std::to_string(img.cols) + "x" +
                             std::to_string(img.rows) + ".png";
    for (const auto& existing : saved) {
        if (existing == name) return;
    }
    const char tail = dir.back();
    const std::string path = dir + ((tail == '/' || tail == '\\') ? "" : "/") + name;
    if (cv::imwrite(path, img)) {
        saved.push_back(name);
        std::cout << "[demo] 保存帧 PNG: " << path << "\n";
    } else {
        // 常见原因：路径含非 ASCII 字符（cv::imwrite 走 ANSI 路径）；换纯 ASCII 目录即可
        std::cout << "[demo] 保存帧失败（非 ASCII 路径？）: " << path << "\n";
    }
}
#endif

int run_showscreen(const demo_options& opt) {
#if !defined(MYLIB_VIEWER_WITH_OPENCV)
    std::cerr << "[demo] 本构建未找到 OpenCV：--showscreen 无法解码/显示。\n"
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
    auto adb_resolved = comm::adb::resolve_adb_path(opt.adb_path);
    if (!adb_resolved.ok()) {
        std::cerr << "[demo] adb 不可用: " << adb_resolved.error_string() << "\n"
                  << "       用 --adb <path> 或环境变量 MYLIB_ADB_PATH 指定 adb 可执行文件路径。\n";
        return 1;
    }
    const std::string adb_path = adb_resolved.value();
    if (auto serial_ok = comm::adb::validate_serial(opt.serial); !serial_ok.ok()) {
        std::cerr << "[demo] 序列号非法: " << opt.serial << "（" << serial_ok.error_string() << "）\n";
        return 1;
    }

    // --- 显示能力（先探测，失败就不碰设备） --------------------------------
    // WINDOW_NORMAL：窗口尺寸由帧真实宽高比决定（见 fit_window_to_frame），
    // 不用 WINDOW_AUTOSIZE——那样窗口会被顶到帧的原始像素尺寸，大帧会超出屏幕。
    try {
        cv::namedWindow(k_window, cv::WINDOW_NORMAL);
    } catch (const cv::Exception& e) {
        std::cerr << "[demo] 无可用显示环境（cv::namedWindow 失败）：" << e.what() << "\n"
                  << "       --showscreen 需要可交互桌面；无桌面请改用 --list 验证设备。\n";
        return 2;
    }

    // --- ffmpeg（H.26x 解码；PNG 不需要） ----------------------------------
    const bool need_ffmpeg = std::any_of(preference.begin(), preference.end(),
                                         [](comm::adb::codec c) { return c != comm::adb::codec::png; });
    std::string ffmpeg_path;
    if (need_ffmpeg) {
        ffmpeg_path = adb_decode::resolve_ffmpeg();
        if (ffmpeg_path.empty()) {
            if (preference.size() > 1) {
                preference = {comm::adb::codec::png};
                std::cout << "[demo] 未找到 ffmpeg（res/bin/FFMPEG/ffmpeg.exe 或 PATH），"
                             "H.26x 解码不可用，仅用 PNG 兜底\n";
            } else {
                std::cerr << "[demo] 未找到 ffmpeg：H.26x 解码需要 ffmpeg。\n"
                          << "       请把 ffmpeg.exe 放到 res/bin/FFMPEG/ 或加入 PATH，或改用 --showscreen <serial> png。\n";
                return 1;
            }
        } else {
            std::cout << "[demo] ffmpeg=" << ffmpeg_path << "\n";
        }
    }

    std::cout << "[demo] adb=" << adb_path << " serial=" << opt.serial << " codec=" << opt.codec
              << " duration=" << opt.duration_sec << "s\n";

    // --- 会话 + 设备校验 ----------------------------------------------------
    comm::adb::session_options sopt;
    sopt.adb_path = adb_path;
    sopt.auto_connect = true;   // serial 含 ':' 且离线时先 adb connect（仅重试一次）
    sopt.verify_device = true;  // bind 时用 get-state 确认设备可用
    comm::adb::adb_client client(sopt);

    auto created = client.create_session(opt.serial);
    if (!created.ok()) {
        std::cerr << "[demo] 创建会话失败: " << created.error_string() << "\n";
        return 1;
    }
    auto session = created.value();
    if (auto bound = session->bind(); !bound.ok()) {
        std::cerr << "[demo] 设备连接失败: " << bound.error_string() << "\n";
        return 1;
    }
    if (!session->is_ready()) {
        std::cerr << "[demo] 设备未就绪（state=" << comm::adb::session_state_name(session->state())
                  << "）：" << session->last_error() << "\n";
        return 1;
    }

    auto screen_res = session->screen();
    if (!screen_res.ok()) {
        std::cerr << "[demo] 获取屏幕流对象失败: " << screen_res.error_string() << "\n";
        return 1;
    }
    auto screen = screen_res.value();

    // --- 采集尺寸：跟随设备当前显示几何（横竖屏） ---------------------------
    // screenrecord --size 在进程生命周期内固定，设备旋转后系统会把内容缩放后信箱化
    // 塞进旧尺寸（横屏内容塞进竖屏尺寸 = 用户看到的「9:16 + 大黑框 + 缩小 16:9」）。
    // 采集尺寸取设备当前显示几何的同比例等比缩小版：竖屏 720x1280 / 横屏 1280x720，
    // 比例与朝向都跟设备一致 → 不会信箱化；缩到长边 1280 与旧默认同量级，保住软编帧率。
    const adb_decode::display_geometry initial_geometry =
        adb_decode::query_display_geometry(adb_path, opt.serial);
    adb_decode::display_geometry display_geom = initial_geometry;
    int capture_w = k_fallback_width;
    int capture_h = k_fallback_height;
    if (initial_geometry.valid()) {
        const adb_decode::frame_box capture = adb_decode::capture_size_for_display(initial_geometry);
        capture_w = capture.width;
        capture_h = capture.height;
        std::cout << "[demo] 设备显示几何 " << initial_geometry.to_string() << "，采集尺寸 "
                  << capture_w << "x" << capture_h << "（同朝向等比缩小，避免信箱化）\n";
    } else {
        std::cout << "[demo] 未取得设备显示几何（dumpsys window displays），按兜底 " << capture_w
                  << "x" << capture_h << " 采集；旋转自适应不可用\n";
    }

    // --- 启动屏幕流 ---------------------------------------------------------
    comm::adb::stream_config scfg;
    scfg.codec_preference = preference;
    scfg.width = capture_w;
    scfg.height = capture_h;
    if (auto started = screen->start(scfg); !started.ok()) {
        std::cerr << "[demo] 屏幕流启动失败: " << started.error_string() << "\n";
        return 1;
    }

    // 后台轮询显示几何：设备旋转/显示尺寸变化 → 重启屏幕流换采集尺寸
    adb_decode::display_watcher geometry_watcher;
    geometry_watcher.start(adb_path, opt.serial, k_geometry_poll_ms);

    // --- 主循环 -------------------------------------------------------------
    const auto wall_start = std::chrono::steady_clock::now();
    const bool has_deadline = opt.duration_sec > 0;
    const auto deadline = wall_start + std::chrono::seconds(opt.duration_sec);
    auto last_geometry_restart = wall_start - k_geometry_restart_gap;

    adb_decode::h26x_pipeline h26x("demo");
    bool h26x_started = false;
    bool decoder_dead = false;
    int decoder_w = 0;              ///< 当前 ffmpeg 管线宽度（rawvideo 按此尺寸切帧）
    int decoder_h = 0;              ///< 当前 ffmpeg 管线高度
    int window_w = 0;               ///< 当前显示窗口像素尺寸
    int window_h = 0;
    bool first_frame = false;      ///< 启动期是否已收到首帧（启动超时/失败判定用，几何重启后不重置）
    bool first_frame_log = false;  ///< 「首帧」日志是否已打印（几何重启后重置，便于观察重启首帧 restart=1）
    bool user_quit = false;
    bool failed = false;
    std::uint64_t decoded = 0;
    std::uint64_t png_frames = 0;
    std::uint64_t size_restarts = 0;
    comm::adb::stream_stats accumulated{}; ///< 重启前的分段统计（start() 会清零 stats）
    std::vector<std::pair<std::string, std::uint64_t>> frame_sizes; ///< 各尺寸解码帧数
    const std::string dump_dir = adb_decode::env_or_empty("MYLIB_DEMO_FRAME_DUMP");
    std::vector<std::string> dumped_frames;
    int last_key = -1;
    std::string last_error;

    auto now = [] { return std::chrono::steady_clock::now(); };
    auto elapsed_sec = [&] {
        return std::chrono::duration<double>(now() - wall_start).count();
    };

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

    /// 旋转自适应：按新几何重启屏幕流（旧进程 stop() 收尾），解码管线在首帧时按新尺寸重建
    auto restart_for_geometry = [&](const adb_decode::display_geometry& geometry) -> bool {
        if (!geometry.valid()) return false;
        const adb_decode::frame_box capture = adb_decode::capture_size_for_display(geometry);
        std::cout << "[demo] 显示几何变化 " << display_geom.to_string() << " -> "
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
            std::cerr << "[demo] " << last_error << "\n";
            failed = true;
            return false;
        }
        scfg = next;
        display_geom = geometry;
        capture_w = capture.width;
        capture_h = capture.height;
        first_frame_log = false; // 新采集的首帧重新打日志：应体现 restart=1
        ++size_restarts;
        std::cout << "[demo] 屏幕流已按 " << capture_w << "x" << capture_h << " 重启（几何重启累计 "
                  << size_restarts << " 次）\n";
        return true;
    };

    while (!has_deadline || now() < deadline) {
        // 0) 旋转自适应：几何变化即换采集尺寸（限最小间隔，避免过渡期抖动重启）
        {
            const adb_decode::display_geometry geometry = geometry_watcher.latest();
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
                std::cout << "[demo] 首帧 codec=" << comm::adb::codec_name(codec)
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
                    tally_frame_size(img.cols, img.rows);
                    fit_window_to_frame(img.cols, img.rows, window_w, window_h);
                    const auto st = combined_stats();
                    draw_overlay(img, st, decoded, elapsed_sec());
                    dump_frame_once(img, dump_dir, dumped_frames);
                    cv::imshow(k_window, img);
                    last_key = cv::waitKey(1);
                }
            } else {
                if (!h26x_started && !decoder_dead) {
                    // 解码管线的 rawvideo 尺寸固定，必须与当前采集尺寸一致（旋转后重建）
                    decoder_w = capture_w;
                    decoder_h = capture_h;
                    std::cout << "[demo] 启动 ffmpeg 解码管线: " << comm::adb::codec_name(codec) << " "
                              << decoder_w << "x" << decoder_h << " bgr24\n";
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
                    std::cerr << "[demo] 解码管线失效: " << last_error << "\n";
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
                tally_frame_size(decoder_w, decoder_h);
                fit_window_to_frame(decoder_w, decoder_h, window_w, window_h);
                const auto st = combined_stats();
                draw_overlay(img, st, decoded, elapsed_sec());
                dump_frame_once(img, dump_dir, dumped_frames);
                cv::imshow(k_window, img);
                last_key = cv::waitKey(1);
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
    std::cout << "=== adb_demo summary ===\n"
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
              << "window=" << window_w << "x" << window_h << "\n"
              << "drops=" << total.drops << "\n"
              << "bytes=" << total.bytes << "\n"
              << "geometry_polls=" << geometry_watcher.polls() << "\n"
              << "geometry_hits=" << geometry_watcher.hits() << "\n"
              << "geometry_shell_starts=" << geometry_watcher.shell_starts() << "\n"
              << "geometry_shell_restarts=" << geometry_watcher.shell_restarts() << "\n"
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
    if (decoder_dead) std::cout << "decoder=off（ffmpeg 管线失效）\n";
    std::cout.flush();
    return failed ? 1 : 0;
#endif
}

} // namespace

int main(int argc, char** argv) {
    adb_decode::enable_utf8_console(); // 控制台 UTF-8：避免 GBK 代码页把中文输出显示成乱码
    std::cout.setf(std::ios::unitbuf); // 每行立刷：异常退出时也不丢摘要

    demo_options opt;
    std::string err;
    if (!parse_args(argc, argv, opt, err)) {
        std::cerr << "[demo] " << err << "\n\n";
        print_usage(std::cerr);
        return 2;
    }
    if (opt.command == demo_command::none || opt.command == demo_command::help) {
        print_usage(std::cout);
        return 0;
    }
    if (opt.command == demo_command::list) {
        return run_list(opt);
    }
    return run_showscreen(opt);
}
