// test_cv_camera_interpolation.cpp
// 实时相机插帧 demo（R6 异步显示流水线）：RgbCamera 采集 + 后台工作线程插帧
// + 主线程 HighGUI 显示。主循环不再被插帧耗时阻塞——原始帧窗口恢复实时刷新，
// 插帧窗口显示"最近完成的结果"而非阻塞等待（果冻感的直接解药）
// 交互式 GUI 程序，主要用于手动运行观察插帧效果（无摄像头时打印提示后退出，不算失败）
#include "CV/camera/rgb_camera.h"
#include "CV/gpu/gpu.h"
#include "message/print.hpp"
#include "thread/pool.hpp"
#include <opencv2/opencv.hpp>
#include "camera_probe.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// 插帧倍率：相邻两帧之间生成 k_interpolate_factor - 1 张中间帧，可直接修改观察效果
constexpr int k_interpolate_factor = 3;

// 光流金字塔层数（R6，仅本 demo 的 interpolation config 显式设置）：3 层金字塔
// 顶层为 160×120（640×480 输入时），全搜索块匹配运算量较两层（顶层 320×240）
// 降约 30 倍，是 DX12 合并插帧路径实时化的关键；库默认值 2 保持不动
constexpr int k_pyramid_levels = 3;

// 窗口名称常量
constexpr const char* k_window_raw = "原始帧";     // 窗口1：显示最新原始帧
constexpr const char* k_window_interp = "插帧 3x"; // 窗口2：显示最近完成的插帧结果

// ===== 异步插帧流水线的线程共享状态（demo 内自管生命周期） =====
// 线程安全要点：
// - cv::Mat 跨线程：cv::Mat 拷贝仅复制头并原子增减引用计数，跨线程传递 Mat
//   句柄本身安全；前提是无人并发写同一像素缓冲——本 demo 中相机采集线程写
//   自身缓存、主线程只读展示、工作线程只读输入帧且输出写独立 Mat，满足前提
// - 帧对投递/取走与结果发布/读取均在 mutex 临界区内；序号与停止标志用原子
//   变量免锁读取（生产端先写数据后递增序号，消费端见序号变化时数据必就绪）
struct interp_pipeline_state {
    std::mutex mtx;
    std::condition_variable cv;
    // 待处理帧对（主线程生产，工作线程消费；覆盖式投递——处理不完自动丢旧对，
    // 只处理最新一对，不排队）
    cv::Mat pending_prev;
    cv::Mat pending_curr;
    // 最新完成的插帧结果（工作线程生产，主线程消费显示；同样覆盖式更新）
    cv::Mat latest_result;
    // 原子序号/标志（无锁读取）
    std::atomic<unsigned long long> pair_seq{0}; // 已投递帧对序号（新帧信号）
    std::atomic<unsigned long long> done_seq{0}; // 已完成插帧结果序号
    std::atomic<bool> stop{false};               // 收尾停止标志
};

// 工作线程主函数：等新帧信号 → 取最新一对 prev/curr → 插帧 → 存最新结果。
// 注意 cv::imshow 必须主线程调用（HighGUI 限制），工作线程只做插帧不碰任何
// GUI；插帧在锁外执行（耗时操作不阻塞主线程投递与显示）
void interpolation_worker(interp_pipeline_state& state) {
    CV::interpolation::config interp_config;
    interp_config.pyramid_levels = k_pyramid_levels; // 3 层金字塔见常量旁注释
    unsigned long long consumed_seq = 0;             // 已取走的帧对序号

    while (!state.stop.load(std::memory_order_relaxed)) {
        cv::Mat prev;
        cv::Mat curr;
        {
            std::unique_lock<std::mutex> lock(state.mtx);
            // 等新帧对或停止信号（条件变量阻塞等待，不忙轮询空转）
            state.cv.wait(lock, [&] {
                return state.stop.load() ||
                       state.pair_seq.load(std::memory_order_acquire) != consumed_seq;
            });
            if (state.stop.load()) break;
            // 取走最新一对（旧对已被覆盖 = 处理不完丢帧）
            prev = state.pending_prev;
            curr = state.pending_curr;
            consumed_seq = state.pair_seq.load(std::memory_order_acquire);
        }

        // 插帧：得到 factor-1 张中间帧（GPU 失败自动 CPU 回退）
        std::vector<cv::Mat> middle_frames =
            CV::gpu::interpolate_frames(prev, curr, k_interpolate_factor, interp_config);
        if (middle_frames.empty()) continue;

        // 发布最新结果：取时间上最接近 curr 的中间帧（覆盖旧结果，无队列）
        {
            std::lock_guard<std::mutex> lock(state.mtx);
            state.latest_result = middle_frames.back();
        }
        state.done_seq.fetch_add(1, std::memory_order_release);
    }
}

int main(int argc, char** argv) {
    // 相机采集线程依赖线程池，先初始化
    thread::get_pool().init(4);

    // 1. 相机探测：无可用相机则打印提示后退出（环境可能无摄像头，不算失败）
    std::vector<int> available_ids = cv_demo::probe_available_cameras();
    if (available_ids.empty()) {
        print(MES::_inf, "<CV_CAM_INTERP> 无可用相机，demo 退出");
        thread::get_pool().shut_down();
        return 0;
    }

    // 2. 选择设备：默认用第一台，argv[1] 可选指定相机 id
    int device_id = available_ids.front();
    if (argc > 1) {
        device_id = std::atoi(argv[1]);
        print(MES::_inf, "<CV_CAM_INTERP> 使用命令行指定的相机 id: {}", device_id);
    }

    // 3. 初始化 GPU：失败时插帧接口内部自动走 CPU 回退
    if (CV::gpu::initialize()) {
        print(MES::_inf, "<CV_CAM_INTERP> 后端: {}", CV::gpu::get_backend_info());
    } else {
        print(MES::_war, "<CV_CAM_INTERP> GPU 初始化失败，插帧将走 CPU 回退");
    }

    // 4. 初始化并启动相机（内部采集线程缓存最新帧）
    CV::RgbCamera camera;
    if (!camera.init(device_id, 30, false) || !camera.start()) {
        print(MES::_err, "<CV_CAM_INTERP> 相机启动失败，demo 退出");
        CV::gpu::shutdown();
        thread::get_pool().shut_down();
        return 1;
    }

    // 5. 启动插帧工作线程（demo 内自管生命周期，收尾 stop + join）
    interp_pipeline_state pipeline;
    std::thread worker(interpolation_worker, std::ref(pipeline));

    // 6. 主循环（不再被插帧耗时阻塞）：取最新帧 → 投递插帧 → 双窗口显示。
    // cv::imshow/waitKey 必须主线程调用（HighGUI 限制），工作线程不碰 GUI
    cv::Mat prev;  // 上一帧（滚动维护，投递插帧用）
    cv::Mat curr;  // 当前帧
    cv::Mat display_interp;         // 最近完成的插帧结果快照（主线程侧句柄）
    unsigned long long done_seen = 0; // 主线程已展示的结果序号
    long long display_frames = 0;   // 采集显示帧计数（主循环）
    const auto loop_start = std::chrono::steady_clock::now();
    bool quit = false;
    while (!quit) {
        cv::Mat frame;
        if (!camera.get_color_image(frame) || frame.empty()) {
            if (cv::waitKey(1) == 27) quit = true; // 等帧间隙也响应 ESC
            continue;
        }
        if (curr.empty()) {
            curr = frame; // 首帧仅入缓存，凑齐 prev/curr 后才开始投递插帧
        } else if (frame.data != curr.data) {
            // 新帧判定：相机采集线程未更新缓存时，get_color_image 返回的 frame
            // 与 curr 共享同一缓冲（data 指针相同），此时不滚动帧对也不投递
            prev = curr;
            curr = frame;
            // 投递最新帧对（覆盖式：工作线程处理不完自动丢旧对，只插最新一对）
            if (!prev.empty() && prev.size() == curr.size()) {
                {
                    std::lock_guard<std::mutex> lock(pipeline.mtx);
                    pipeline.pending_prev = prev;
                    pipeline.pending_curr = curr;
                }
                pipeline.pair_seq.fetch_add(1, std::memory_order_release);
                pipeline.cv.notify_one();
            }
        }

        // 窗口1：原始帧按采集节奏刷新（30fps 相机下即 ~30fps，不再被插帧拖慢）
        cv::imshow(k_window_raw, curr);

        // 窗口2：显示最近完成的插帧结果（无则显示原始帧占位）。有新完成结果
        // 时仅拷贝 Mat 句柄（引用计数共享缓冲，工作线程不回写已发布缓冲）
        if (pipeline.done_seq.load(std::memory_order_acquire) != done_seen) {
            std::lock_guard<std::mutex> lock(pipeline.mtx);
            display_interp = pipeline.latest_result;
            done_seen = pipeline.done_seq.load(std::memory_order_acquire);
        }
        cv::imshow(k_window_interp, display_interp.empty() ? curr : display_interp);

        ++display_frames;
        if (cv::waitKey(1) == 27) quit = true; // ESC 退出
    }

    // 7. 收尾：先停工作线程再关 GPU（工作线程仍在调用插帧接口），最后关 GUI。
    // stop 置位 + notify 唤醒阻塞在条件变量上的工作线程 → join 等其在插中
    // 的最后一帧算完退出（不做半途强杀，避免与 GPU 资源析构竞争）
    pipeline.stop.store(true, std::memory_order_relaxed);
    pipeline.cv.notify_all();
    worker.join();
    camera.stop();
    cv::destroyAllWindows();
    CV::gpu::shutdown();

    // 8. 统计：采集显示帧率（主循环）+ 插帧完成帧率（工作线程结果发布速率）
    const double elapsed_sec =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - loop_start).count();
    if (elapsed_sec > 0.0) {
        const unsigned long long done_total = pipeline.done_seq.load();
        print(MES::_inf, "<CV_CAM_INTERP> 采集显示 {} 帧（{:.1f} FPS），完成插帧 {} 次（{:.1f} FPS）",
              display_frames, static_cast<double>(display_frames) / elapsed_sec,
              done_total, static_cast<double>(done_total) / elapsed_sec);
    }
    thread::get_pool().shut_down();
    return 0;
}
