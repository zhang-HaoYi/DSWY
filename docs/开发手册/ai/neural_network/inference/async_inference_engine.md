# async_inference_engine

> **模块文件**：`include/AI/neural_network/inference/async_inference_engine.h` + `src/AI/neural_network/inference/async_inference_engine.cpp`
> **职责**：异步推理引擎——单工作线程串行消费 `InferenceEngine::predict`，输入有界队列 + 结果单槽最新覆盖，使采集/绘制与推理重叠；裸帧提交（worker 内 letterbox）与取结果侧运动补偿（框速度×延迟外推）。
> **相关手册**：[inference_engine.md](./inference_engine.md)、[post_processor.md](./post_processor.md)、[async_parallel_engine.md](./async_parallel_engine.md)（多帧在途 + 保序交付的另一种异步外壳，2026-11-02）
> **日期**：2026-10-20（未提交；2026-10-18 首版 + 2026-10-20 R3/R4 延迟优化）

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 设计约束（必读）](#2-设计约束必读)
- [3. API 参考](#3-api-参考)
- [4. 行为详解](#4-行为详解)
- [5. 运动补偿 motion_compensator](#5-运动补偿-motion_compensator)
- [6. run_yolov8 接入模式（最新框表 + 裸帧 + 运动补偿）](#6-run_yolov8-接入模式最新框表--裸帧--运动补偿)
- [7. 已知边界](#7-已知边界)

## 1. 模块定位

实时相机推理若在主线程同步 `predict`，推理忙时画面冻结、输入帧被相机覆盖缓存丢弃。`AsyncInferenceEngine` 把 `predict` 与 letterbox 像素变换都移到专用 worker 线程：

```
主线程: 采集 → submit_frame（裸 BGR 拷贝入队）──┐        ┌─ try_take_result（运动补偿外推）→ 绘制/imshow
                                               ▼        ▲
Worker:              输入 FIFO → letterbox → predict → 结果单槽（最新覆盖）
```

仓内唯一消费方：`examples/yolov8_demo/run_yolov8.cpp`。

## 2. 设计约束（必读）

| 约束 | 原因 |
|------|------|
| 同一时刻仅 worker 线程触碰引擎本体 | `TensorRouter` 裸 `std::map` 无锁；`execute_dag_forward_` 入口 `router.clear()`——并发 `predict` 必互踩 |
| **例外**：`submit_frame` 在 `config_mutex_` 内**只读** `postprocess_config()` 画布字段 | 画布读与热更新写同锁互斥；worker 内双重校验路径仍仅 worker 访问（无双锁嵌套：画布锁域独立、先于 `input_mutex_` 释放） |
| 引擎其余配置接口须在构造前用完 | build_dag / load / set_device / set_postprocess_config 一次配置后移交所有权 |
| GL 后端（T3 纯投递）：worker 不切绑上下文，`predict` 内 GL 工作经 RHI 唯一执行线程投递执行，worker 只投递并等 fence | `Options::gl_make_current_on_worker` 默认 `false`（保留字段仅为兼容旧调用形态，置 true 亦不切绑）；DX12 无亲和约束，行为不变 |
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
| `struct Options { size_t input_queue_depth=2; overflow_policy overflow=drop_oldest; bool gl_make_current_on_worker=false; bool motion_compensation=true; }` | 队列深度 0 视为 1；v1 仅 DropOldest；**运动补偿默认开**（用户要求；demo 菜单可关）；`gl_make_current_on_worker` 默认 `false`（T3 保留字段兼容旧调用形态，不再切绑） |
| `size_t submit(Tensor, uint64_t frame_id=0)` | 入队一帧；队满丢最旧并返回丢弃数；stop/空引擎不入队返回 0 |
| `size_t submit_frame(const uint8_t* bgr, int w, int h, uint64_t frame_id=0)` | **裸帧提交**：拷贝 HWC BGR 像素入队（调用方可立即复用源缓冲），worker 内 letterbox 再 predict；画布边长从 `postprocess_config()` 推导（要求 input_h==input_w>0，不满足拒入队返回 0 + 一次性 `_war`）；与 `submit` 可混用 |
| `std::optional<AsyncResult> try_take_result()` | 非阻塞取最新结果；无新结果 nullopt；运动补偿开时取前外推（见 §5） |
| `std::optional<AsyncResult> wait_take_result(ms)` | 阻塞等待；stop 唤醒；运动补偿语义同 try |
| `void update_postprocess_config(const PostProcessConfig&)` | 帧间热更新；pending 快照，worker 帧前应用 |
| `Stats stats() const` | submitted/accepted/dropped_input/completed/dropped_output/take_result/**motion_compensated**/last_elapsed_ms |
| `void stop()` / `bool running()` / `bool valid()` | stop 幂等；析构自动调用 |

`AsyncResult { InferenceResult result; uint64_t frame_id; /*内部*/ steady_clock::time_point submit_tp; }`——不改公共 `InferenceResult`；`submit_tp` 为运动补偿延迟量测起点，调用方勿依赖细节。

## 4. 行为详解

### 输入队列

- 默认深度 2：吸收一帧推理抖动（~40ms 量级）。
- 队满 DropOldest：保最新、丢最旧；返回值=本次丢弃数。
- **吞吐硬上限**：推理 ≥ 采集间隔的持续过载下稳态丢帧——预期语义，加深队列只加延迟不提吞吐。

### 裸帧路径（submit_frame）

- worker 按 `is_raw_frame` 分支：`letterbox_bgr_to_nchw`（画布=pcfg.input_h，失败转 ok=false）→ `Tensor({1,3,S,S})` → 既有 predict 管线；统计 completed 语义不变。
- 主线程用 `data::compute_letterbox_meta(w, h, img_size)` 纯算术推导画布→原图映射供画框——该助手与 `letterbox_bgr_to_nchw` 内部回填的 meta **单一事实源、位级一致**（契约见 `letterbox.h`），demo 与 worker 无需互相传 meta。
- 入队时拷贝像素（长度 `size_t(w)*h*3`），主线程热路径不再做 BGR→RGB+NCHW 逐像素变换。

### 结果槽

- 单槽最新覆盖；覆盖时 `dropped_output++`；take 后槽显式 `reset()`（计数语义与头注一致）。
- worker 内 letterbox/`predict` 均包 try/catch，异常转 `ok=false` 结果（防 worker terminate）。
- 失败结果（`ok==false`）take 时同样清槽；消费方应决定是否覆盖本地框表（demo：失败保留旧框）。

### 配对与「最新框表」模式

引擎保留 frame_id 通道供「框钉帧」显示。`run_yolov8` 最终裁定**不做帧配对**：

- 历史教训：`pending_frames` 按 frame_id 逐帧配对时，输入队满丢弃若在提交侧按 id 清 pending，会把「仍在队列、稍后会出结果」的帧一并误删——持续过载下结果永远对不上 front，检测框永画不上（真机「框被刷没了」）。
- 正确取舍（固定分辨率下 letterbox meta 每帧相同，归一化框可用当前 meta 映射）：`last_detections` 只保留最近一次成功解码框表；**成功空结果立刻清框**；失败保留旧框；每迭代画在当前帧。物理滞后≈排队+推理周期，由运动补偿（§5）压感知滞后。

### GL 纯投递与泵点（T3）

worker 不再调用 `make_current_on_thread()` 抢占 GPU 上下文（推理路径源码内无该调用，测试有 grep 断言）。`predict` 内 GL 工作经 `gl_submit_executor` 唯一执行线程投递执行，worker 只投递并等待 fence。执行线程在等待点必须泵，否则投递饿死；本类有三处泵点：

| 泵点 | 位置 | 做法 |
|---|---|---|
| 等待点一 | `wait_take_result` | 执行线程 `pump_until`（边等边泵 + 0 超时轮询在飞 fence）；关闭态回退 `result_cv_` 等待 |
| 等待点二 | `try_take_result` | 取结果前 `pump(0)` 一次（主循环每帧调用即每帧兜底推进） |
| 主循环兜底 | `submit` / `submit_frame` | 每帧入口 `pump(0)` 一次（生产 owner 主循环每帧调用，补齐无显式泵点的缺口） |

`pump(0)` 排空投递队列，队列空时 0 超时轮询在飞 fence 并唤醒等待中的 worker；仅执行线程生效，关闭态（`RHI_GL_SUBMIT_EXECUTOR=0`）与非执行线程为 no-op。

worker 与执行线程分用不同帧槽：`compute_context::acquire_worker_slot_scope()` 经 `dispatcher_slot_scope.h` 的 `frame_slot_scope`（acquire + set_current_slot / 还原 + release）把 worker 绑到独立槽，避开 worker 持槽锁等 fence 时执行线程闭包争用同一槽锁的死锁。

worker 纯投递后自身无 GL 上下文，GPU 缓冲分配（`compute_context::allocate_gpu_tensor` → `create_gpu_buffer`）在「开启且有 GL 执行线程且本线程非执行线程」时经 `rhi::opengl::gl_post` 整段投递到执行线程，避开 `gl_buffer_pool` 内裸 `glGetError` / 显存采样在非上下文线程上执行导致的悬挂；DX12 / 关闭态 / 无执行线程仍原地执行，与既有路径逐位一致。

R2 核实结论：`gl_submit_executor` 的 `poll_fences` 仅在 `pump` / `pump_until` 内被调用（`gl_submit_executor.h:203/262`），`examples` 主循环只调 `try_take_result` / `wait_take_result` 而不直接泵；故 T3 在上表三处补齐泵点，跨线程 fence 等待不再拖到 5s 超时。

R-T3-1 支持边界（收口文档化）：T3 已把 worker 改为纯投递并移除推理路径内的上下文切绑；关闭态（`RHI_GL_SUBMIT_EXECUTOR=0`）下 worker 不再切绑 GL 上下文，也没有唯一执行线程可承接投递，因此「关闭态 + GL 后端异步推理」不受支持——使用 GL 后端经本类做异步推理必须开启执行器（缺省 `RHI_GL_SUBMIT_EXECUTOR=1`）。不要为关闭态恢复 `make_current_on_thread`：它会重新引入多进程抢占上下文的复杂度与线程归属状态，并使 T3 门 2 的源码 grep 断言（推理路径内无该字面量）失败。关闭态下 DX12 / CPU-only 推理路径行为不变。

## 5. 运动补偿 motion_compensator

命名空间级独立组件（同头文件声明，值语义、无锁——并发安全由引擎的 `result_mutex_` 保证），取结果侧（try/wait 共用 `take_result_locked_`）在返回前对成功结果做「框速度 × 实测延迟」线性外推，抵消排队+推理的感知滞后。

### 状态机

- **轨迹** `track { ltrb, t_last, vx, vy, unmatched_age, class_id }`——速度为画布归一化单位/秒的 2 分量平移模型（l/r 共用 vx、t/b 共用 vy，检测框跳变不致 l/r 反向拉伸）。
- **匹配**：同 `class_id` + IoU 贪心（阈值 0.3，候选对按 IoU 降序占坑）。
- **速度**：匹配成功且 dt>ε 时 `raw_v = 中心位移/dt`，EMA `vel = (1-α)·vel + α·raw_v`（α=0.5）；新建轨迹 vel=0。
- **老化顺序（P0 教训，勿改）**：先对**旧**未匹配轨迹 age++ → erase 超 TTL（=2） → 再 push 新轨迹。反过来（先 push 再按变更后 `tracks_.size()` 遍历）会用 push 前尺寸的 `track_matched` 越界——首帧出框必崩（`vector<bool>` 位压缩越界 UB，2026-10-20 真机实测）。回归用例：`test_async_inference` 空轨迹+首帧非空。
- **外推**：`out = det + vel×latency`；latency = take_now − submit_tp，钳上限 0.25s；单轴位移钳 0.5×对应边长；逐边钳 [0,1]。

### 语义边界

- 仅处理 `detections[0]`（batch=1 语义；batch>1 不补偿）。
- 失败结果不碰轨迹；成功空结果清轨迹（场景无目标）；开关关=零状态更新、零位移、结果位级不变。
- 无随机数、无墙钟依赖（steady_clock 只作时延差量测），给定相同 Detection 序列与时间戳输出可复现。
- 参数集中在 `motion_compensator::config` 具名常量（IoU/α/TTL/延迟钳/位移钳/dt_epsilon），真机手感过冲或抖动时调参，不改结构。

### 统计

`Stats::motion_compensated`：取结果时送入补偿处理的成功结果数（detections 非空即计，含零位移；失败与空样本不计）。

## 6. run_yolov8 接入模式（最新框表 + 裸帧 + 运动补偿）

```cpp
auto engine = std::make_unique<InferenceEngine>();
// ... build_dag / load / set_training / set_device / set_postprocess_config ...
AsyncInferenceEngine::Options opts;
opts.motion_compensation = app_cfg.motion_compensation;  // 菜单项 8，缺省 true
AsyncInferenceEngine async_engine(std::move(engine), opts);

std::vector<Detection> last_detections;
while (true) {
    camera->get_color_image(frame);
    (void)async_engine.submit_frame(frame.data, frame.cols, frame.rows);  // 裸帧，worker 内 letterbox

    if (auto pred = async_engine.try_take_result()) {  // 内含运动补偿外推
        if (pred->result.ok)
            last_detections = pred->result.detections.empty()
                ? std::vector<Detection>{} : std::move(pred->result.detections[0]);
        // !ok：保留旧框
    }
    // 每迭代：compute_letterbox_meta 推导 meta → map_box_back 画 last_detections → imshow → waitKey(1)
}
async_engine.stop();
```

demo 配置菜单：编号 8「运动补偿」二级子菜单（照混合精度样式），`RunAppConfig::motion_compensation` 缺省 true。

## 7. 已知边界

- 多实例并发 `predict` 不支持（单引擎权重 + router 无锁）；显存紧张场景勿开第二引擎。
- demo 最新框表模式下 frame_id 未消费——后续若做「框钉帧」显示可直接启用 `AsyncResult::frame_id`。
- 运动补偿不覆盖多目标交叉换位（IoU 贪心固有局限，实时 demo 可接受）；速度 EMA 首帧 `vel=α·raw_v`（初速 0 被折半）是 α=0.5 的规格行为。
- 相机层 `CameraBase` 后台采集本身为覆盖式缓存，中间帧在源头即可能丢失；`submit_tp` 记于入队时刻，采集→入队的短暂拷贝间隔未单独补偿。
- 单元测试：`tests/ai/neural_network/test_async_inference.cpp` 18 用例（meta 单源位级一致 / 裸帧 vs Tensor 路径位级一致 / 补偿关=直接 predict 位级一致 / 开=合成序列全分支含 TTL 崩溃现场回归 / submit_frame 守卫 / T3 三项：GL 真机位级对拍、泵点无饿死无死锁、推理路径 grep 断言）。
- T3 纯投递依赖执行线程泵：若宿主完全不调 `try/wait_take_result` 也不调 `submit`，且无其它每帧泵点，worker 的 fence 等待仍可能拖到 5s 超时——本类已在自身所有对外入口兜底泵，但宿主若有长阻塞（如模态对话框）应自行保证每帧泵一次。
- `gl_make_current_on_worker` 置 true 不再产生切绑行为（纯投递路径无切绑语义）；需要切绑的旧调用方应改用 `compute_context::make_current_on_thread()` 显式调用。
- 关闭态（`RHI_GL_SUBMIT_EXECUTOR=0`）：worker 不切绑 GL 上下文，「关闭态 + GL 后端异步推理」不受支持，须开启执行器；不要恢复 `make_current_on_thread`（见 §4 R-T3-1）。
