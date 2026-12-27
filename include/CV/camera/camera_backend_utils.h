// camera_backend_utils.h
// 相机后端打开提速 + 实测帧率验收 + 兜底回退——stereo_camera.cpp 同源逻辑的权威实现。
//
// 本头是 src/CV/camera/stereo_camera.cpp 内联实现（三轮真机回归验证）的共享权威版本：
// stereo 因与拼接分辨率协商深度耦合，暂保留编译单元内的本地副本，两处行为须保持一致。
// 推广对象为无分辨率协商需求的相机后端（RgbCamera 等）：打开 → （DSHOW）请求 MJPG →
// 探测帧验证 → 实测帧率验收 → 候选循环 + 兜底回退。
//
// 真机教训（浓缩，详见 stereo_camera.cpp 对应注释）：
// 1. MSMF 提速：进程内首次打开前必须 _putenv("OPENCV_VIDEOIO_MSMF_ENABLE_HW_TRANSFORMS=0")，
//    变量名必须含 HW_（写错则提速失效，旧代码误写 TRANSFORMATIONS 导致 21s 慢路径从未消除）；
// 2. DSHOW 打开快（数百 ms）但高分辨率/高帧率流常掉档，CAP_ANY（MSMF）保帧率——
//    打开速度与帧率不可兼得时帧率优先，故必须实测帧率验收而非只看 isOpened；
// 3. set(CAP_PROP_FOURCC) 必须是流上最后一次 set（RgbCamera 不 set 分辨率/帧率，故无
//    stereo 的"FOURCC 后重协商"分支）；set 失败无害，由帧率验收把关；
// 4. get(CAP_PROP_*) 读回值不可信：set 失败后 get 返回的恰是刚请求的值——必须实际
//    read 一帧验证出图；流死掉时 OpenCV 内部构造 Mat 会抛 cv::Exception 断言，
//    不 catch 会 std::terminate 崩进程；
// 5. CAP_PROP_FPS 标称值不可信（标 30 实跑 17），用连续读帧 steady_clock 实测。
#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 命名空间）
// ==============================================================================


#include <chrono>
#include <cstdlib>   // _putenv：关闭 OpenCV MSMF MFT 转换链（提速打开）
#include <memory>
#include <string>
#include <vector>

#include <opencv2/videoio.hpp>  // VideoWriter::fourcc：DSHOW 的 MJPG 像素格式请求

#include "message/print.hpp"

namespace CV {
namespace camera_backend {

// ========== 帧率验收参数（与 stereo_camera.cpp 常量保持一致） ==========

// 实测帧率须 >= k_fps_accept_ratio × 请求帧率，该后端才算可用——DSHOW 打开快但对
// 高分辨率流常落在低帧率模式，须用实测帧率把关而非只看能否打开
inline constexpr double k_fps_accept_ratio = 0.8;
// 验收共读 k_fps_probe_frames 帧：前 k_fps_warmup_frames 帧为曝光/自动参数预热丢弃
inline constexpr int k_fps_probe_frames = 6;
inline constexpr int k_fps_warmup_frames = 2;

// ========== 通用辅助 ==========

// MSMF 提速：关闭 OpenCV MSMF 的硬件变换（MFT）转换链。OpenCV 4.12 默认启用
// （cap_msmf.cpp getDefaultSourceConfig 中 MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS
// 默认 true），是 MSMF 打开极慢（真机实测 21 秒）与流重协商 initStream 失败的常见
// 根源；关闭后直接取设备原生帧。
// 有效性核查（OpenCV 4.12 源码 cap_msmf.cpp:956）：该参数是 getDefaultSourceConfig
// 的函数局部 const，每次 MSMF 打开时经 getConfigurationParameterBool → getenv 实时
// 读取（system.cpp:2272，无缓存）——故进程内 _putenv 有效，无需进程外设置，但必须
// 在任何 VideoCapture 创建之前调用（幂等）。
// 真机教训：旧代码误写变量名 OPENCV_VIDEOIO_MSMF_ENABLE_TRANSFORMATIONS（不存在），
// 提速从未生效——正确变量名含 HW_ 前缀，勿再写错。
inline void ensure_msmf_fast_open() {
    static bool done = false;
    if (done) return;
    done = true;
#ifdef _WIN32
    _putenv("OPENCV_VIDEOIO_MSMF_ENABLE_HW_TRANSFORMS=0");
#else
    // 非 Windows 无 MSMF 后端，空实现（平台隔离风格与 DSHOW 分支一致）
#endif
}

// FOURCC 数值 → 4 字符可读串（低字节在前，OpenCV 打包顺序）；
// 出局诊断日志用（如确认 DSHOW 的 MJPG 请求是否生效）
inline std::string fourcc_to_str(int f) {
    char s[5] = {
        static_cast<char>(f & 0xFF),
        static_cast<char>((f >> 8) & 0xFF),
        static_cast<char>((f >> 16) & 0xFF),
        static_cast<char>((f >> 24) & 0xFF),
        '\0'
    };
    return std::string(s);
}

// steady_clock 计时辅助：返回自 start 起经过的毫秒数（各阶段耗时日志用）
inline long long elapsed_ms(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();
}

// 后端候选序列：Windows 下 DSHOW 打开快（数百 ms）优先，CAP_ANY（MSMF）兜底保帧率；
// 非 Windows 仅 CAP_ANY。与 stereo_camera.cpp 序列一致。
inline std::vector<int> backend_candidates() {
#ifdef _WIN32
    return {cv::CAP_DSHOW, cv::CAP_ANY};
#else
    return {cv::CAP_ANY};
#endif
}

// 单候选尝试结果：opened=协商打开成功；has_frame=探测帧出图成功；
// fps_ok=通过帧率验收（enforce_fps=false 时实测但不据此出局，恒 true）；
// measured_fps=实测帧率（出图成功后有效）
struct open_probe_result {
    bool opened = false;
    bool has_frame = false;
    bool fps_ok = false;
    double measured_fps = 0.0;
};

// 单个后端候选的完整尝试：打开 →（DSHOW）请求 MJPG → 探测帧验证 → 帧率实测。
// 出局时不在此 reset cap，留待下一候选重开覆盖，或由调用方在最终失败路径清理。
// enforce_fps=false 仅供兜底重开使用：照常实测帧率但不据此出局（设备可用优先）。
inline open_probe_result try_open_candidate(std::unique_ptr<cv::VideoCapture>& cap,
                                            int device_id, int backend_id,
                                            double request_fps, bool enforce_fps,
                                            const char* tag) {
    open_probe_result res;

    // 打开设备（上一候选的 cap 在此被覆盖释放，无残留）
    const auto open_start = std::chrono::steady_clock::now();
    cap = std::make_unique<cv::VideoCapture>(device_id, backend_id);
    if (!cap->isOpened()) {
        print(MES::_war, "{} 后端 id={} 打开设备 {} 失败，回退下一候选",
              tag, backend_id, device_id);
        return res;  // opened=false
    }
    res.opened = true;
    print(MES::_inf, "{} 设备 {} 打开成功: 后端 {} 耗时 {} ms",
          tag, device_id, cap->getBackendName(), elapsed_ms(open_start));

#ifdef _WIN32
    if (backend_id == cv::CAP_DSHOW) {
        // MJPG 请求是本函数对流的唯一 set（RgbCamera 无分辨率协商需求，绝不 set
        // 分辨率/帧率，避免流重协商）。stereo 真机教训：FOURCC 必须是流上最后一次
        // set，否则分辨率 set 会把像素格式重置回设备默认 YUY2（超带宽掉到个位数 fps）。
        // set 失败无害：格式是否生效由下方日志与帧率实测把关。
        cap->set(cv::CAP_PROP_FOURCC, cv::VideoWriter::fourcc('M', 'J', 'P', 'G'));
        print(MES::_inf, "{} DSHOW MJPG 请求后实际 FOURCC: {}",
              tag, fourcc_to_str(static_cast<int>(cap->get(cv::CAP_PROP_FOURCC))));
    }
#endif

    // 探测帧：get(CAP_PROP_*) 读回值不可信（set 失败后 get 返回的恰是刚请求的值），
    // 必须靠实际读帧验证真出图。读失败/异常 → 该候选出局。
    const auto probe_start = std::chrono::steady_clock::now();
    cv::Mat probe;
    try {
        if (!cap->read(probe) || probe.empty()) {
            print(MES::_war, "{} 后端 {} 无有效帧，回退下一候选", tag, cap->getBackendName());
            return res;  // opened=true, has_frame=false
        }
    } catch (const cv::Exception& e) {
        // 流死掉时 OpenCV 内部 retrieveFrame 构造 Mat 会抛断言异常（真机：
        // Assertion failed (_step >= minstep) in cv::Mat::Mat），必须接住转成
        // 候选出局，否则直接 terminate 整个进程
        print(MES::_war, "{} 后端 {} 读帧异常: {:.120}，回退下一候选",
              tag, cap->getBackendName(), e.what());
        return res;
    }
    res.has_frame = true;
    print(MES::_inf, "{} 探测帧读取成功: {}x{} 耗时 {} ms",
          tag, probe.cols, probe.rows, elapsed_ms(probe_start));

    // 帧率实测验收：不读 CAP_PROP_FPS——标称值常不可信（标 30 实跑 17），改为连续
    // 读帧用 steady_clock 实测。前 2 帧为曝光/自动参数预热丢弃；t1=第 2 帧读完、
    // t5=第 6 帧读完，其间恰 4 次 read = 4 个帧间隔，实测 fps = 4 / (t5 - t1)。
    // 验收帧仅用于计时、读后即弃（正式采集由基类循环开始后进行）。
    std::chrono::steady_clock::time_point t1{}, t5{};
    bool frames_ok = true;
    for (int i = 0; i < k_fps_probe_frames; ++i) {
        cv::Mat warm;
        try {
            if (!cap->read(warm) || warm.empty()) {
                frames_ok = false;
                break;
            }
        } catch (const cv::Exception& e) {
            // 同探测帧：流死掉时 OpenCV 内部构造 Mat 抛断言异常，接住转出局，
            // 避免 terminate 整个进程
            print(MES::_war, "{} 后端 {} 帧率验收读帧异常: {:.120}，回退下一候选",
                  tag, cap->getBackendName(), e.what());
            return res;  // has_frame=true, fps_ok=false
        }
        if (i == k_fps_warmup_frames - 1) t1 = std::chrono::steady_clock::now();
        if (i == k_fps_probe_frames - 1) t5 = std::chrono::steady_clock::now();
    }
    if (!frames_ok) {
        print(MES::_war, "{} 后端 {} 帧率验收期间采集失败（FOURCC {}），回退下一候选",
              tag, cap->getBackendName(),
              fourcc_to_str(static_cast<int>(cap->get(cv::CAP_PROP_FOURCC))));
        return res;
    }
    const double span_s = std::chrono::duration<double>(t5 - t1).count();
    res.measured_fps = (span_s > 1e-6)
        ? static_cast<double>(k_fps_probe_frames - k_fps_warmup_frames) / span_s
        : 0.0;
    if (enforce_fps && res.measured_fps < k_fps_accept_ratio * request_fps) {
        // FOURCC 诊断：确认 MJPG 请求是否被设备/后端接受（DSHOW 出局时重点排查项）
        print(MES::_war, "{} 后端 {} 实测帧率 {:.1f} < 验收阈值 {:.1f}（FOURCC {}），回退下一候选",
              tag, cap->getBackendName(), res.measured_fps,
              k_fps_accept_ratio * request_fps,
              fourcc_to_str(static_cast<int>(cap->get(cv::CAP_PROP_FOURCC))));
        return res;  // has_frame=true, fps_ok=false
    }
    res.fps_ok = true;
    return res;
}

// 候选循环 + 兜底：第一个通过帧率验收的后端胜出；出图成功但帧率不过的记为兜底，
// 全部不过时用 enforce_fps=false 重开兜底（设备可用优先）；全失败 → err + reset + false。
// 成功返回时 cap 保证 isOpened，out_measured_fps 为胜出/兜底后端的实测帧率。
inline bool open_with_backend_fallback(std::unique_ptr<cv::VideoCapture>& cap,
                                       int device_id, double request_fps,
                                       const char* tag, double& out_measured_fps) {
    // MSMF 提速：必须在任何 VideoCapture 创建之前设置（进程内首次生效，幂等）
    ensure_msmf_fast_open();

    int chosen_backend = -1;          // 胜出/兜底后端（-1 = 无任何候选成功出图）
    double chosen_fps = 0.0;          // 胜出/兜底候选的实测帧率
    bool cap_matches_chosen = false;  // cap 是否仍指向 chosen_backend（未被后续失败候选覆盖）
    bool fps_accepted = false;
    for (int backend_id : backend_candidates()) {
        cap_matches_chosen = false;  // 本轮将重开设备，旧 cap 必被覆盖
        const open_probe_result r =
            try_open_candidate(cap, device_id, backend_id, request_fps, true, tag);
        if (r.fps_ok) {
            chosen_backend = backend_id;
            chosen_fps = r.measured_fps;
            cap_matches_chosen = true;
            fps_accepted = true;
            break;
        }
        if (r.has_frame) {
            // 出图成功但帧率验收未过：记为兜底候选，继续尝试下一候选
            chosen_backend = backend_id;
            chosen_fps = r.measured_fps;
            cap_matches_chosen = true;
        }
    }

    if (!fps_accepted) {
        if (chosen_backend == -1) {
            // 所有候选连出图都未通过（含打不开/无帧），无兜底可用
            print(MES::_err, "{} 无法打开设备 {}（所有候选后端均失败：请确认设备 id 有效、未被其他程序占用）",
                  tag, device_id);
            cap.reset();
            return false;
        }
        if (!cap_matches_chosen) {
            // 兜底候选的 cap 已被后续失败候选覆盖：重开兜底后端走完整流程
            //（enforce_fps=false：不再据帧率出局，设备可用性优先）
            const open_probe_result retry =
                try_open_candidate(cap, device_id, chosen_backend, request_fps, false, tag);
            if (!retry.has_frame || !retry.fps_ok) {
                print(MES::_err, "{} 设备 {} 兜底后端重开失败，初始化中止", tag, device_id);
                cap.reset();
                return false;
            }
            chosen_fps = retry.measured_fps;
        }
        print(MES::_war, "{} 设备 {} 所有后端实测帧率均低于验收阈值 {:.1f}，回退兜底后端（实测 {:.1f}）",
              tag, device_id, k_fps_accept_ratio * request_fps, chosen_fps);
    }

    out_measured_fps = chosen_fps;
    return cap && cap->isOpened();
}

} // namespace camera_backend
} // namespace CV
