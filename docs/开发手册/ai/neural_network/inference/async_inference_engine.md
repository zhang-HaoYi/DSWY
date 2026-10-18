# async_inference_engine

> **模块文件**：`include/AI/neural_network/inference/async_inference_engine.h` + `src/AI/neural_network/inference/async_inference_engine.cpp`
> **职责**：异步推理引擎——单工作线程串行消费 `InferenceEngine::predict`，输入有界队列 + 结果单槽最新覆盖，使采集/letterbox/绘制与推理重叠。
> **相关手册**：[inference_engine.md](./inference_engine.md)、[post_processor.md](./post_processor.md)
> **日期**：2026-10-18（未提交）

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 设计约束（必读）](#2-设计约束必读)
- [3. API 参考](#3-api-参考)
- [4. 行为详解](#4-行为详解)
- [5. run_yolov8 接入模式（最新框表）](#5-run_yolov8-接入模式最新框表)
- [6. 已知边界](#6-已知边界)

## 1. 模块定位

实时相机推理若在主线程同步 `predict`，推理忙时画面冻结、输入帧被相机覆盖缓存丢弃。`AsyncInferenceEngine` 把 `predict` 移到专用 worker 线程：

```
主线程: 采集 → letterbox → submit ──┐        ┌─ try_take_result → 绘制/imshow
                                    ▼        ▲
Worker:              输入 FIFO → predict → 结果单槽（最新覆盖）
```

仓内唯一消费方：`examples/yolov8_demo/run_yolov8.cpp`。

## 2. 设计约束（必读）

| 约束 | 原因 |
|------|------|
| 同一时刻仅 worker 线程触碰引擎本体 | `TensorRouter` 裸 `std::map` 无锁；`execute_dag_forward_` 入口 `router.clear()`——并发 `predict` 必互踩 |
| 引擎其余配置接口须在构造前用完 | build_dag / load / set_device / set_postprocess_config 一次配置后移交所有权 |
| GL 后端：worker 线程启动时 `compute_context::make_current_on_thread()` 切绑 | GL 上下文线程亲和（`gl_context` override `glfwMakeContextCurrent`）；DX12 基类默认 `true` no-op |
| 训练器不经本类 | `DAGTrainer::evaluate_loss` / `run_inference_vis_` 走自有前向 + `PostProcessorRegistry`，与异步封装零接触 |
| 禁止拷贝/移动；析构自动 `stop()`+join | `std::thread` 成员生命周期 |

## 3. API 参考

```cpp
#include "AI/neural_network/inference/async_inference_engine.h"
// 命名空间：AI::neural_network::inference
```

| 接口 | 说明 |
|------|------|
| `AsyncInferenceEngine(unique_ptr<InferenceEngine>, Options)` | 接管已配置完成的引擎；空指针→警告后所有操作空转 |
| `struct Options { size_t input_queue_depth=2; overflow_policy overflow=drop_oldest; bool gl_make_current_on_worker=true; }` | 队列深度 0 视为 1；v1 仅 DropOldest |
| `size_t submit(Tensor, uint64_t frame_id=0)` | 入队一帧；队满丢最旧并返回丢弃数；stop/空引擎不入队返回 0 |
| `std::optional<AsyncResult> try_take_result()` | 非阻塞取最新结果；无新结果 nullopt |
| `std::optional<AsyncResult> wait_take_result(ms)` | 阻塞等待；stop 唤醒 |
| `void update_postprocess_config(const PostProcessConfig&)` | 帧间热更新；pending 快照，worker 帧前应用 |
| `Stats stats() const` | submitted/accepted/dropped_input/completed/dropped_output/take_result/last_elapsed_ms |
| `void stop()` / `bool running()` / `bool valid()` | stop 幂等；析构自动调用 |

`AsyncResult { InferenceResult result; uint64_t frame_id; }`——不改公共 `InferenceResult`；demo 最新框表模式可不消费 frame_id（用默认 0 提交）。

## 4. 行为详解

### 输入队列

- 默认深度 2：吸收一帧推理抖动（~40ms 量级）。
- 队满 DropOldest：保最新、丢最旧；返回值=本次丢弃数。
- **吞吐硬上限**：推理 ≥ 采集间隔的持续过载下稳态丢帧——预期语义，加深队列只加延迟不提吞吐。

### 结果槽

- 单槽最新覆盖；覆盖时 `dropped_output++`。
- worker 内 `predict` 包 try/catch，异常转 `ok=false` 结果（防 worker terminate）。
- 失败结果（`ok==false`）take 时同样清槽；消费方应决定是否覆盖本地框表（demo：失败保留旧框）。

### 配对与「最新框表」模式

引擎保留 frame_id 通道供「框钉帧」显示。`run_yolov8` 最终裁定**不做帧配对**：

- 历史教训：`pending_frames` 按 frame_id 逐帧配对时，输入队满丢弃若在提交侧按 id 清 pending，会把「仍在队列、稍后会出结果」的帧一并误删——持续过载下结果永远对不上 front，检测框永画不上（真机「框被刷没了」）。
- 正确取舍（固定分辨率下 letterbox meta 每帧相同，归一化框可用当前 meta 映射）：`last_detections` 只保留最近一次成功解码框表；**成功空结果立刻清框**；失败保留旧框；每迭代画在当前帧。代价=框滞后约一个推理周期，换画面永不阻塞。

### GL 切绑

`rhi::context::make_current_on_thread()`：基类默认 `return true`（DX12 等无亲和约束）；`gl_context` override 检查 `m_initialized && m_window` 后 `glfwMakeContextCurrent`。`compute_context::make_current_on_thread()` 转发；未初始化返回 false（CPU 推理无影响）。

## 5. run_yolov8 接入模式（最新框表）

```cpp
auto engine = std::make_unique<InferenceEngine>();
// ... build_dag / load / set_training / set_device / set_postprocess_config ...
AsyncInferenceEngine async_engine(std::move(engine), {/*默认*/});

std::vector<Detection> last_detections;
while (true) {
    camera->get_color_image(frame);
    letterbox_bgr_to_nchw(...);
    (void)async_engine.submit(std::move(input));  // demo 不消费 frame_id

    if (auto pred = async_engine.try_take_result()) {
        if (pred->result.ok)
            last_detections = pred->result.detections.empty()
                ? std::vector<Detection>{} : std::move(pred->result.detections[0]);
        // !ok：保留旧框
    }
    // 每迭代：用当前 meta 把 last_detections 画在 frame 上 → imshow → waitKey(1)
}
async_engine.stop();
```

## 6. 已知边界

- 多实例并发 `predict` 不支持（单引擎权重 + router 无锁）；显存紧张场景勿开第二引擎。
- demo 最新框表模式下 frame_id 未消费——后续若做「框钉帧」显示可直接启用 `AsyncResult::frame_id`。
- 相机层 `CameraBase` 后台采集本身为覆盖式缓存，中间帧在源头即可能丢失，与本类无关。
- 无单元测试（仓内唯一使用方为 demo）；后续加测试须用 `submit(Tensor, frame_id)` 与 `optional<AsyncResult>` 新签名。
