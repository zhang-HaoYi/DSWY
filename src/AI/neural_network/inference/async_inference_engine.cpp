// async_inference_engine.cpp - 异步推理引擎实现（单 worker + 有界输入队列 + 运动补偿）

#include "AI/neural_network/inference/async_inference_engine.h"

#include <algorithm>  // std::clamp / std::max / std::remove_if
#include <exception>  // std::exception（predict try/catch 转失败结果）

#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/data/letterbox.h"
#include "rhi/opengl/gl_submit_executor.h"
#include "message/print.hpp"

namespace AI::neural_network::inference {

namespace {

// T3：泵一次 GL 提交执行器（仅执行线程生效；关闭态 / 非执行线程为 no-op，
// 见 gl_submit_executor.h）。pump(0) 排空投递队列，并在队列空时 0 超时轮询在飞
// fence，唤醒等待中的 worker——这是纯投递路径不被饿死的关键。
void pump_gpu_once() {
    auto& ex = rhi::opengl::gl_submit_executor::instance();
    if (ex.enabled()) {
        (void)ex.pump(0);
    }
}

} // namespace

// ==================== motion_compensator ====================

std::vector<Detection> motion_compensator::process(
    const std::vector<Detection>& dets,
    std::chrono::steady_clock::time_point submit_tp,
    float latency_s)
{
    // 成功空结果：场景无目标，清空全部轨迹，原样返回空
    if (dets.empty()) {
        tracks_.clear();
        return {};
    }

    // ── 匹配：同 class_id + IoU 贪心（候选对按 IoU 降序，高分对优先占坑）──
    struct pair_candidate {
        size_t det_idx;
        size_t track_idx;
        float iou;
    };
    std::vector<pair_candidate> pairs;
    pairs.reserve(dets.size() * tracks_.size());
    for (size_t di = 0; di < dets.size(); ++di) {
        for (size_t ti = 0; ti < tracks_.size(); ++ti) {
            if (dets[di].class_id != tracks_[ti].class_id) continue;  // class 过滤
            // track 不是 Detection，直接用四元组算 IoU（等价 box_iou 但免转换）
            const Detection& d = dets[di];
            const track& tr = tracks_[ti];
            const float iw = std::min(d.r, tr.r) - std::max(d.l, tr.l);
            const float ih = std::min(d.b, tr.b) - std::max(d.t, tr.t);
            if (iw <= 0.f || ih <= 0.f) continue;
            const float inter = iw * ih;
            const float area_d = std::max(0.f, d.r - d.l) * std::max(0.f, d.b - d.t);
            const float area_t = std::max(0.f, tr.r - tr.l) * std::max(0.f, tr.b - tr.t);
            const float uni = area_d + area_t - inter;
            if (uni <= 0.f) continue;
            const float iou = inter / uni;
            if (iou < cfg_.match_iou_threshold) continue;
            pairs.push_back({di, ti, iou});
        }
    }
    std::sort(pairs.begin(), pairs.end(),
              [](const pair_candidate& a, const pair_candidate& b) { return a.iou > b.iou; });

    std::vector<bool> det_matched(dets.size(), false);
    std::vector<bool> track_matched(tracks_.size(), false);
    // 每检测的速度映射（外推用）：匹配轨迹填 EMA 速度，新建轨迹恒 0
    std::vector<std::pair<float, float>> det_speed(dets.size(), {0.f, 0.f});
    for (const auto& p : pairs) {
        if (det_matched[p.det_idx] || track_matched[p.track_idx]) continue;
        det_matched[p.det_idx] = true;
        track_matched[p.track_idx] = true;

        // 匹配成功：dt = 本次 submit_tp − track.t_last；dt>ε 时更新速度
        track& tr = tracks_[p.track_idx];
        const Detection& d = dets[p.det_idx];
        const float dt = std::chrono::duration<float>(submit_tp - tr.t_last).count();
        if (dt > cfg_.dt_epsilon_s) {
            // raw_v 用框中心位移（平移模型：l/r 共用 vx、t/b 共用 vy——
            // 2 分量速度，检测框跳变不会让 l/r 反向拉伸）
            const float raw_vx = ((d.l + d.r) - (tr.l + tr.r)) * 0.5f / dt;
            const float raw_vy = ((d.t + d.b) - (tr.t + tr.b)) * 0.5f / dt;
            const float alpha = cfg_.velocity_ema_alpha;
            tr.vx = (1.f - alpha) * tr.vx + alpha * raw_vx;
            tr.vy = (1.f - alpha) * tr.vy + alpha * raw_vy;
        }
        // 更新框/时刻（dt≤ε 时只刷新框与 t_last，不更新速度防除零爆炸）
        tr.l = d.l; tr.t = d.t; tr.r = d.r; tr.b = d.b;
        tr.t_last = submit_tp;
        tr.class_id = d.class_id;
        tr.unmatched_age = 0;
        det_speed[p.det_idx] = {tr.vx, tr.vy};
    }

    // ── 未匹配旧轨迹：age++，超过 TTL 清除 ──
    //（必须在 push 新轨迹之前——track_matched 按 push 前的旧轨迹数分配，
    //  新建轨迹 age 恒 0 不参与老化）
    for (size_t ti = 0; ti < tracks_.size(); ++ti) {
        if (track_matched[ti]) continue;
        ++tracks_[ti].unmatched_age;
    }
    tracks_.erase(std::remove_if(tracks_.begin(), tracks_.end(),
                                 [this](const track& tr) {
                                     return tr.unmatched_age > cfg_.track_ttl;
                                 }),
                  tracks_.end());

    // ── 未匹配检测：新建轨迹（vel=0；det_speed 已为 0；age 恒 0）──
    for (size_t di = 0; di < dets.size(); ++di) {
        if (det_matched[di]) continue;
        const Detection& d = dets[di];
        track tr;
        tr.l = d.l; tr.t = d.t; tr.r = d.r; tr.b = d.b;
        tr.t_last = submit_tp;
        tr.vx = 0.f; tr.vy = 0.f;  // 新建轨迹无速度信息
        tr.unmatched_age = 0;
        tr.class_id = d.class_id;
        tracks_.push_back(tr);
    }

    // ── 外推：out = det + vel×latency（latency 钳上限；单轴位移钳 0.5×边长；
    //    逐边钳 [0,1]）──
    float lat = std::max(0.f, latency_s);
    lat = std::min(lat, cfg_.max_latency_s);  // 防结果槽久置后过冲
    std::vector<Detection> out = dets;  // 结构（class/conf/顺序）沿用原始检测
    for (size_t i = 0; i < out.size(); ++i) {
        const float vx = det_speed[i].first;
        const float vy = det_speed[i].second;
        float dx = vx * lat;
        float dy = vy * lat;
        // 单轴位移上限：不超过该框对应边长的 max_displacement_ratio
        const float box_w = std::max(0.f, dets[i].r - dets[i].l);
        const float box_h = std::max(0.f, dets[i].b - dets[i].t);
        const float max_dx = cfg_.max_displacement_ratio * box_w;
        const float max_dy = cfg_.max_displacement_ratio * box_h;
        dx = std::clamp(dx, -max_dx, max_dx);
        dy = std::clamp(dy, -max_dy, max_dy);
        // 逐边钳 [0,1]
        out[i].l = std::clamp(dets[i].l + dx, 0.f, 1.f);
        out[i].r = std::clamp(dets[i].r + dx, 0.f, 1.f);
        out[i].t = std::clamp(dets[i].t + dy, 0.f, 1.f);
        out[i].b = std::clamp(dets[i].b + dy, 0.f, 1.f);
    }
    return out;
}

// ==================== AsyncInferenceEngine ====================

AsyncInferenceEngine::AsyncInferenceEngine(std::unique_ptr<InferenceEngine> engine,
                                           Options opts)
    : engine_(std::move(engine)), opts_(opts)
{
    if (opts_.input_queue_depth == 0) opts_.input_queue_depth = 1;

    if (!engine_) {
        print(MES::_war, "<AsyncInferenceEngine> 接管的引擎为空，所有操作空转");
        return;
    }

    // GL 切绑在 worker 首帧前做；CPU 模式下 compute_context 未初始化则跳过
    running_.store(true, std::memory_order_release);
    worker_ = std::thread([this]() { worker_loop(); });
}

AsyncInferenceEngine::~AsyncInferenceEngine() {
    stop();
}

void AsyncInferenceEngine::worker_loop() {
    // T3：worker 为纯投递方——不再抢占 / 切绑 GPU 上下文（推理路径无该调用）。
    // predict 内的 GL 工作经 RHI 唯一执行线程投递执行，worker 只投递并等待 fence。
    // 帧槽与执行线程分用（compute_context::acquire_worker_slot_scope）：worker 持
    // 本槽锁等待 fence 时，执行线程闭包在自己的槽上运行，不争用同一把槽锁（避死锁）。
    // 未初始化 / 无 dispatcher 时为空 scope，纯 CPU 路径零开销。
    auto worker_slot = compute::compute_context::instance().acquire_worker_slot_scope();

    while (!stop_.load(std::memory_order_acquire)) {
        InputItem item;
        {
            std::unique_lock lock(input_mutex_);
            input_cv_.wait(lock, [this]() {
                return stop_.load(std::memory_order_acquire) || !input_queue_.empty();
            });
            if (stop_.load(std::memory_order_acquire)) break;
            item = std::move(input_queue_.front());
            input_queue_.pop_front();
        }

        // 帧前应用热更新配置（引擎方法仅本线程调用，无并发）
        {
            std::lock_guard cfg_lock(config_mutex_);
            if (pending_config_) {
                engine_->set_postprocess_config(*pending_config_);
                pending_config_.reset();
            }
        }

        // 裸帧形态：worker 内做 letterbox 再 predict（像素变换移出主线程热路径）；
        // Tensor 形态：直接 predict。
        // letterbox/predict 均 try/catch 转 ok=false 结果，防 worker 线程 terminate。
        InferenceResult result;
        try {
            if (item.is_raw_frame) {
                // 画布边长从 postconfig 推导（submit_frame 入队时已校验非方/为 0，
                // 此处 double-check 防热更新把 input_h/w 改坏）
                const auto& pcfg = engine_->postprocess_config();
                if (pcfg.input_h != pcfg.input_w || pcfg.input_h == 0) {
                    result.ok = false;
                    result.error = "submit_frame: postprocess_config 画布非方图或为 0"
                                   "（input_h != input_w 或 input_h == 0）";
                } else {
                    const size_t canvas = pcfg.input_h;
                    data::letterbox_meta meta;
                    auto lb = data::letterbox_bgr_to_nchw(
                        item.raw_bgr.data(), item.raw_w, item.raw_h, canvas, meta);
                    if (!lb.ok()) {
                        result.ok = false;
                        result.error = std::string("letterbox 失败: ") + lb.message();
                    } else {
                        Tensor input({1u, 3u, canvas, canvas}, lb.value());
                        auto pred = engine_->predict(input);
                        if (pred.ok()) {
                            result = std::move(pred.value());
                        } else {
                            result.ok = false;
                            result.error = pred.message();
                        }
                    }
                }
            } else {
                auto pred = engine_->predict(item.input);
                if (pred.ok()) {
                    result = std::move(pred.value());
                } else {
                    result.ok = false;
                    result.error = pred.message();
                }
            }
        } catch (const std::exception& ex) {
            result.ok = false;
            result.error = std::string("predict 抛出异常: ") + ex.what();
            print(MES::_war, "<AsyncInferenceEngine> predict 异常转失败结果: {}",
                  result.error);
        } catch (...) {
            result.ok = false;
            result.error = "predict 抛出未知异常";
            print(MES::_war, "<AsyncInferenceEngine> predict 未知异常转失败结果");
        }
        stat_completed_.fetch_add(1, std::memory_order_relaxed);
        stat_last_elapsed_ms_.store(result.elapsed_ms, std::memory_order_relaxed);

        // 结果槽覆盖（显示端只取最新）；槽内带 frame_id 供调用方按 id 对齐配对队列
        {
            std::lock_guard result_lock(result_mutex_);
            if (result_slot_.has_value()) {
                stat_dropped_output_.fetch_add(1, std::memory_order_relaxed);
            }
            result_slot_ = AsyncResult{std::move(result), item.frame_id, item.submit_tp};
            has_new_result_ = true;
        }
        result_cv_.notify_all();
    }

    running_.store(false, std::memory_order_release);
}

size_t AsyncInferenceEngine::submit(Tensor input, uint64_t frame_id) {
    stat_submitted_.fetch_add(1, std::memory_order_relaxed);
    // C9 主循环兜底泵：submit/submit_frame 被主循环每帧调用，入口泵一次保证
    // worker 投递的 GPU 工作被推进（仅执行线程生效，关闭态 / 非执行线程 no-op）。
    pump_gpu_once();
    // 引擎无效或已 stop：不入队、返回 0（语义见头文件——调用方勿再压配对帧）
    if (!engine_ || stop_.load(std::memory_order_acquire)) return 0;

    size_t dropped = 0;
    {
        std::lock_guard lock(input_mutex_);
        if (input_queue_.size() >= opts_.input_queue_depth) {
            // DropOldest（v1 唯一策略）：丢最旧保最新，吸收抖动
            input_queue_.pop_front();
            stat_dropped_input_.fetch_add(1, std::memory_order_relaxed);
            ++dropped;
        }
        InputItem item;
        item.input = std::move(input);
        item.frame_id = frame_id;
        item.submit_tp = steady_clock::now();  // 入队时刻（延迟量测起点）
        input_queue_.push_back(std::move(item));
        stat_accepted_.fetch_add(1, std::memory_order_relaxed);
    }
    input_cv_.notify_one();
    return dropped;
}

size_t AsyncInferenceEngine::submit_frame(const uint8_t* bgr, int width, int height,
                                          uint64_t frame_id) {
    stat_submitted_.fetch_add(1, std::memory_order_relaxed);
    // C9 主循环兜底泵：同 submit，每帧入口泵一次（见 submit 注释）
    pump_gpu_once();
    // 引擎无效或已 stop：不入队、返回 0（与 submit 同语义）
    if (!engine_ || stop_.load(std::memory_order_acquire)) return 0;
    if (bgr == nullptr || width <= 0 || height <= 0) return 0;

    // letterbox 画布边长从接管引擎 postprocess_config 推导（要求方图且 >0）；
    // 不满足则不入队返回 0，一次性告警防刷屏。
    // 读画布须持 config_mutex_：与 worker 帧前应用热更新（set_postprocess_config）
    // 互斥，防跨线程裸读引擎配置构成数据竞争。独立小锁域——读完立即释放再取
    // input_mutex_，两锁永不嵌套（锁序：config_mutex_ 单独 → input_mutex_ 单独）。
    size_t canvas_h = 0, canvas_w = 0;
    {
        std::lock_guard cfg_lock(config_mutex_);
        const auto& pcfg = engine_->postprocess_config();
        canvas_h = pcfg.input_h;
        canvas_w = pcfg.input_w;
    }
    if (canvas_h != canvas_w || canvas_h == 0) {
        std::lock_guard lock(input_mutex_);
        if (!canvas_guard_warned_) {
            print(MES::_war, "<AsyncInferenceEngine> submit_frame 拒绝入队："
                  "postprocess_config 画布非方图或为 0（input_h={} input_w={}），"
                  "须先 set_postprocess_config 配置方图输入尺寸",
                  canvas_h, canvas_w);
            canvas_guard_warned_ = true;
        }
        return 0;
    }

    size_t dropped = 0;
    {
        std::lock_guard lock(input_mutex_);
        if (input_queue_.size() >= opts_.input_queue_depth) {
            input_queue_.pop_front();
            stat_dropped_input_.fetch_add(1, std::memory_order_relaxed);
            ++dropped;
        }
        InputItem item;
        // 拷贝像素入队（调用方可立即复用源缓冲；letterbox 在 worker 内做）
        item.raw_bgr.assign(bgr, bgr + static_cast<size_t>(width) * height * 3);
        item.raw_w = width;
        item.raw_h = height;
        item.is_raw_frame = true;
        item.frame_id = frame_id;
        item.submit_tp = steady_clock::now();
        input_queue_.push_back(std::move(item));
        stat_accepted_.fetch_add(1, std::memory_order_relaxed);
    }
    input_cv_.notify_one();
    return dropped;
}

// 取结果共用逻辑（try/wait 两函数共享）：调用方须已持 result_mutex_。
// 运动补偿在既有 result_mutex_ 保护下完成后返回——轨迹状态与结果槽同锁，
// 两取结果路径天然串行，无需额外互斥。
std::optional<AsyncInferenceEngine::AsyncResult>
AsyncInferenceEngine::take_result_locked_() {
    if (!has_new_result_ || !result_slot_.has_value()) return std::nullopt;
    has_new_result_ = false;
    stat_take_result_.fetch_add(1, std::memory_order_relaxed);

    AsyncResult ar = std::move(*result_slot_);
    result_slot_.reset();

    // 运动补偿：仅对成功且有检测的结果做外推；失败结果不碰轨迹原样返回；
    // 成功空结果清轨迹（process 内处理）。开关关闭时零状态更新、零位移。
    if (opts_.motion_compensation && ar.result.ok) {
        if (!ar.result.detections.empty()) {
            const float latency_s =
                std::chrono::duration<float>(steady_clock::now() - ar.submit_tp).count();
            ar.result.detections[0] = motion_.process(
                ar.result.detections[0], ar.submit_tp, latency_s);
            stat_motion_compensated_.fetch_add(1, std::memory_order_relaxed);
        } else {
            // 成功空结果：清轨迹，detections 本身保持空（原样）
            motion_.clear();
        }
    }
    return ar;
}

std::optional<AsyncInferenceEngine::AsyncResult>
AsyncInferenceEngine::try_take_result() {
    // C9 等待点之一：非阻塞取结果前泵一次（0 超时轮询在飞 fence），
    // 主循环每帧调用 try_take_result 即每帧兜底推进投递队列。
    pump_gpu_once();
    std::lock_guard lock(result_mutex_);
    return take_result_locked_();
}

std::optional<AsyncInferenceEngine::AsyncResult>
AsyncInferenceEngine::wait_take_result(std::chrono::milliseconds timeout)
{
    // C9 等待点之二：执行线程边等边泵（pump_until 内部反复 pump + 0 超时轮询
    // 在飞 fence），否则 worker 投递的 GPU 工作无人推进，会拖到 wait_fence 的
    // 5s 超时。done 谓词在 result_mutex_ 下读，避免与 worker 写结果槽竞态。
    // 关闭态（RHI_GL_SUBMIT_EXECUTOR=0）pump_until 直接返回 done()，故保留
    // result_cv_ 等待以维持 CPU-only 路径语义逐位不变（C3/C5）。
    auto& ex = rhi::opengl::gl_submit_executor::instance();
    const auto done = [this]() {
        std::lock_guard lock(result_mutex_);
        return has_new_result_ || stop_.load(std::memory_order_acquire);
    };
    // 无执行线程（CPU-only）时 pump_until 会直接返回 done()，故必须回退 cv 等待。
    if (ex.enabled() && ex.is_owner_thread() &&
        timeout > std::chrono::milliseconds::zero()) {
        ex.pump_until(done, static_cast<uint64_t>(timeout.count()));
    } else {
        std::unique_lock lock(result_mutex_);
        result_cv_.wait_for(lock, timeout, [this]() {
            return has_new_result_ || stop_.load(std::memory_order_acquire);
        });
    }
    std::lock_guard lock(result_mutex_);
    return take_result_locked_();
}

void AsyncInferenceEngine::update_postprocess_config(const PostProcessConfig& config) {
    std::lock_guard lock(config_mutex_);
    pending_config_ = config;
}

AsyncInferenceEngine::Stats AsyncInferenceEngine::stats() const {
    Stats s;
    s.submitted = stat_submitted_.load(std::memory_order_relaxed);
    s.accepted = stat_accepted_.load(std::memory_order_relaxed);
    s.dropped_input = stat_dropped_input_.load(std::memory_order_relaxed);
    s.completed = stat_completed_.load(std::memory_order_relaxed);
    s.dropped_output = stat_dropped_output_.load(std::memory_order_relaxed);
    s.take_result = stat_take_result_.load(std::memory_order_relaxed);
    s.motion_compensated = stat_motion_compensated_.load(std::memory_order_relaxed);
    s.last_elapsed_ms = stat_last_elapsed_ms_.load(std::memory_order_relaxed);
    return s;
}

void AsyncInferenceEngine::stop() {
    stop_.store(true, std::memory_order_release);
    input_cv_.notify_all();
    result_cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

} // namespace AI::neural_network::inference
