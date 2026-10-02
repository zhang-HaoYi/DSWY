// test_cv_camera_interpolation.cpp
// 实时相机插帧 demo（R6 异步显示流水线 + R7 多中间帧轮流显示 + R9 帧队列恢复
// 相邻帧对）：RgbCamera 采集 + 后台工作线程插帧 + 主线程 HighGUI 显示。主循环
// 不再被插帧耗时阻塞——原始帧窗口恢复实时刷新；插帧窗口逐张轮流显示每次产出
// 的 factor-1 张中间帧（每张至少显示一帧，不再只显示最后一张）。
// R9：投递语义由"覆盖式最新帧对"改回 FIFO 帧队列取头部相邻对——此前处理完
// 一对回来时 prev 与 curr 已隔 2-3 个相机帧（~87-120ms 位移），超出光流
// ±16px 搜索范围（按相邻帧 33ms 位移设计）3 倍以上，导致光流错误、边缘
// 抖动/撕裂，且 time_ratio 时间语义错乱；恢复相邻帧对后光流输入位移回到
// 设计假设内，time_ratio 时间轴恢复真实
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
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// 插帧倍率：相邻两帧之间生成 k_interpolate_factor - 1 张中间帧，可直接修改观察效果
constexpr int k_interpolate_factor = 3;

// 光流金字塔层数（R6 引入，R13 由 3 提升为 4，仅本 demo 的 interpolation config
// 显式设置）：4 层金字塔顶层为 80×60（640×480 输入时），全分辨率有效搜索范围
// ±128px（R6 的 3 层为 ±64px）——R13 大位移覆盖，快速移动不再撞搜索上限；
// 库默认值 2 保持不动
constexpr int k_pyramid_levels = 4;

// 窗口名称常量
constexpr const char* k_window_raw = "原始帧";     // 窗口1：显示最新原始帧
constexpr const char* k_window_interp = "插帧 3x"; // 窗口2：显示最近完成的插帧结果

// 共享帧队列上限（帧数）：主循环 push 前超限丢最旧（积压跳帧的兜底）；
// 工作线程取对前也清到剩最新 2 帧（1 对），只消费时间上最新的相邻对
constexpr size_t k_max_queue_frames = 8;

// ===== 异步插帧流水线的线程共享状态（demo 内自管生命周期） =====
// 线程安全要点：
// - cv::Mat 跨线程：cv::Mat 拷贝仅复制头并原子增减引用计数，跨线程传递 Mat
//   句柄本身安全；前提是无人并发写同一像素缓冲——本 demo 中相机采集线程每采
//   到一帧就 swap 进一块新分配的缓冲（旧帧缓冲不会再被采集线程写入），主线程
//   只读展示、工作线程只读输入帧且输出写独立 Mat，队列中共享的旧帧缓冲满足
//   前提
// - 帧入队/取对与结果发布/读取均在 mutex 临界区内；停止标志与各计数用原子
//   变量免锁读取（帧入队与计数递增同在锁内，队列大小与计数严格一致）
struct interp_pipeline_state {
    std::mutex mtx;
    std::condition_variable cv;
    // 待处理帧队列（主线程生产，工作线程消费；R9：FIFO 帧队列——队列中相邻
    // 两帧即相机时间上相邻的帧，工作线程每次取头部一对消费。光流输入恢复
    // 相邻帧 ~33ms 位移，与 ±16px 搜索范围的设计假设匹配；time_ratio 时间轴
    // 恢复真实。上限 8 帧：push 前丢最旧，处理不过来（插帧 ~11.5 对/s 远低于
    // 30 帧/s 采集）时自动跳帧，显示永远偏新）
    std::deque<cv::Mat> frame_queue;
    // 最新完成的插帧结果队列（工作线程生产，主线程消费显示；R7：一次插帧
    // 产出 factor-1 张中间帧，逐张入队——主循环每见一个新结果取走一张轮流
    // 刷新显示，每张中间帧至少显示一次，不再只显示最后一张）
    std::deque<cv::Mat> latest_results;
    // 原子计数/标志（无锁读取）
    std::atomic<unsigned long long> done_seq{0};        // 已发布中间帧计数（新结果信号）
    std::atomic<unsigned long long> pairs_done{0};      // 已完成帧对计数（完成率统计）
    std::atomic<unsigned long long> frames_skipped{0};  // 积压跳帧计数（处理不过来丢帧）
    std::atomic<bool> stop{false};                      // 收尾停止标志
};

// 工作线程主函数：等队列凑齐一对相邻帧 → 积压超限先跳帧 → 取头部相邻对 →
// 插帧 → 存最新结果。注意 cv::imshow 必须主线程调用（HighGUI 限制），工作线程
// 只做插帧不碰任何 GUI；取对在锁内（纯队列操作），插帧在锁外执行（耗时操作
// 不阻塞主线程投递与显示）
void interpolation_worker(interp_pipeline_state& state) {
    CV::interpolation::config interp_config;
    interp_config.pyramid_levels = k_pyramid_levels; // 4 层金字塔见常量旁注释（R13）

    while (!state.stop.load(std::memory_order_relaxed)) {
        cv::Mat prev;
        cv::Mat curr;
        {
            std::unique_lock<std::mutex> lock(state.mtx);
            // 等队列凑齐一对相邻帧或停止信号（<2 帧时条件变量阻塞，不忙轮询空转）
            state.cv.wait(lock, [&] {
                return state.stop.load() || state.frame_queue.size() >= 2;
            });
            if (state.stop.load()) break;
            // 积压跳帧（取对前做）：处理速度落后于采集时，清到剩最新 2 帧
            // （1 对）——只处理时间上最新的一对，避免逐对磨最旧帧把显示延迟
            // 越磨越大，显示永远偏新。生产端 push 前丢最旧已兜底（队列常态
            // ≤8 帧），此处兜底清掉中间积压、保留最新一对
            while (state.frame_queue.size() > 2) {
                state.frame_queue.pop_front();
                state.frames_skipped.fetch_add(1, std::memory_order_relaxed);
            }
            // 取头部相邻对并消费掉（队首两帧时间上严格相邻：prev 与 curr 间隔
            // ~33ms 位移，回到光流 ±16px 搜索范围的设计假设内；time_ratio 的
            // 时间轴同步恢复真实——中间帧位置对应真实的帧间隔比例）
            prev = state.frame_queue.front();
            state.frame_queue.pop_front();
            curr = state.frame_queue.front();
            state.frame_queue.pop_front();
        }

        // 插帧：得到 factor-1 张中间帧（GPU 失败自动 CPU 回退）
        std::vector<cv::Mat> middle_frames =
            CV::gpu::interpolate_frames(prev, curr, k_interpolate_factor, interp_config);
        if (middle_frames.empty()) continue;

        // 发布结果：全部中间帧逐张入队（R7 显示语义——轮流刷新显示，每张中间
        // 帧至少显示一次，不再只取最后一张）。队列设上限并丢最旧：显示停顿
        // （窗口拖拽等）期间持续堆积会让恢复后的画面重新滞后，故超限丢弃
        // 最旧结果，保证插帧窗口永远偏新
        {
            std::lock_guard<std::mutex> lock(state.mtx);
            for (auto& f : middle_frames) {
                constexpr size_t k_max_pending = 4;
                while (state.latest_results.size() >= k_max_pending) {
                    state.latest_results.pop_front();
                }
                state.latest_results.push_back(std::move(f));
            }
        }
        state.done_seq.fetch_add(middle_frames.size(), std::memory_order_release);
        state.pairs_done.fetch_add(1, std::memory_order_release);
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

    // 6. 主循环（不再被插帧耗时阻塞）：取最新帧 → 新帧入队 → 双窗口显示。
    // cv::imshow/waitKey 必须主线程调用（HighGUI 限制），工作线程不碰 GUI
    cv::Mat curr;                   // 当前帧（滚动维护：显示 + 新帧入队）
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
            curr = frame; // 首帧仅入缓存，凑齐相邻帧后才开始入队插帧
        } else if (frame.data != curr.data) {
            // 新帧判定：相机采集线程未更新缓存时，get_color_image 返回的 frame
            // 与 curr 共享同一缓冲（data 指针相同），此时不滚动也不入队
            const bool size_matched = (curr.size() == frame.size());
            curr = frame;
            // 新帧入共享帧队列（R9：FIFO——队列中相邻两帧即相机时间上相邻的
            // 帧，工作线程取头部一对插帧）。上限 8 帧：push 前丢最旧——插帧
            // 处理不过来（~11.5 对/s < 30 帧/s 采集）时自动跳帧，被丢帧计入
            // frames_skipped，显示永远偏新。相机采集线程每帧换新缓冲，入队
            // 旧帧缓冲不会再被写入，跨线程共享安全。分辨率突变的帧不入队，
            // 避免工作线程拿到尺寸不等的帧对
            if (size_matched) {
                {
                    std::lock_guard<std::mutex> lock(pipeline.mtx);
                    while (pipeline.frame_queue.size() >= k_max_queue_frames) {
                        pipeline.frame_queue.pop_front();
                        pipeline.frames_skipped.fetch_add(1, std::memory_order_relaxed);
                    }
                    pipeline.frame_queue.push_back(curr);
                }
                pipeline.cv.notify_one();
            }
        }

        // 窗口1：原始帧按采集节奏刷新（30fps 相机下即 ~30fps，不再被插帧拖慢）
        cv::imshow(k_window_raw, curr);

        // 窗口2：显示最近完成的插帧结果（无则显示原始帧占位）。有新完成结果
        // 时从队列取走一张（先入先出）——factor-1 张中间帧轮流刷新显示，每张
        // 至少显示一次；主循环远快于结果产出速率，一般无积压。取帧仅拷贝 Mat
        // 句柄（引用计数共享缓冲，工作线程不回写已发布缓冲）
        if (pipeline.done_seq.load(std::memory_order_acquire) != done_seen) {
            std::lock_guard<std::mutex> lock(pipeline.mtx);
            if (!pipeline.latest_results.empty()) {
                display_interp = pipeline.latest_results.front();
                pipeline.latest_results.pop_front();
                ++done_seen;
            } else {
                // 队列被主循环滞后清空过：对齐计数避免长期误判有新结果
                done_seen = pipeline.done_seq.load(std::memory_order_acquire);
            }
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

    // 8. 统计：采集显示帧率（主循环）+ 插帧完成帧率（工作线程帧对完成速率，
    // 完成一对即产出 factor-1 张中间帧，显示帧数 = pairs_done × (factor-1)）
    // + 积压跳帧数（处理不过来被丢弃的帧：处理速度跟不上采集速度的程度）
    const double elapsed_sec =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - loop_start).count();
    if (elapsed_sec > 0.0) {
        const unsigned long long pairs_total = pipeline.pairs_done.load();
        const unsigned long long frames_total = pipeline.done_seq.load();
        const unsigned long long skipped_total = pipeline.frames_skipped.load();
        print(MES::_inf, "<CV_CAM_INTERP> 采集显示 {} 帧（{:.1f} FPS），完成插帧 {} 对（{:.1f} FPS，产出 {} 张中间帧），积压跳帧 {} 帧",
              display_frames, static_cast<double>(display_frames) / elapsed_sec,
              pairs_total, static_cast<double>(pairs_total) / elapsed_sec, frames_total,
              skipped_total);
    }
    thread::get_pool().shut_down();
    return 0;
}
