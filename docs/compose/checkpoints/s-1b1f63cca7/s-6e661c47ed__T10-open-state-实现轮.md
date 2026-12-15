# T10-open-state-实现轮

生成时间：2026-12-10T11:41:55.240Z
> 会话：s-6e661c47ed

## 本轮目标
让「v3 调试层开启态」在 --config Release 下可构建、可复现，并接通 rhi 时间线（三件事：解开 _DEBUG 强绑、timeline 开关认中立头、v3 侧 sink 真实挂接 + 去掉全局 g_tl_mutex）。

## 变更文件
- include/mylib/debug_profile.h — 新增显式强制旋钮 MYLIB_DEBUG_PROFILE_FORCE（未定义/1/0 三态），外部已定义 MYLIB_V3_PROFILE 时优先级最高；MYLIB_DEBUG_PROFILE 仍严格派生自 MYLIB_V3_PROFILE 不新增独立覆盖；对 FORCE 做 0/1 合法性 #error 自检；文件头补三态表与「用完改回未定义」，明确不写成 CMake option 用法、不加 -D。为什么：用户裁定调试层可手动打开、不必强绑 debug 构型。
- include/rhi/debug/perf_timeline.h — MYLIB_PERF_TIMELINE 增加第三条来源：中立头 MYLIB_DEBUG_PROFILE 为真即为真（保留 MYLIB_PERF_PROFILE 原语义与外部 MYLIB_PERF_TIMELINE 覆盖）。经相对路径 ../../mylib/debug_profile.h 包含中立头，未引入任何 AI/ 头（C6）。关闭态仍整段消失。为什么：用户裁定 L 允许让 perf_timeline.h 也认中立头开关。
- src/AI/neural_network/v3/run/profile_layer.cpp — 时间轴挂接槽去全局锁：g_tl_mutex 拆成 g_tl_publish_mutex（只护挂接/摘除与冷路径）+ g_tl_marks_mutex（只护账本）；热路径 begin_mark/end_mark 改为无锁读 std::atomic<const timeline_sink*> 双缓冲快照；账本追加从每节点一次降到每帧一次；JSON 写出段改持账本锁；attach_rhi_timeline 改为经 timeline_begin_frame 惰性挂接（层静态构造早于设备创建，构造期解析必然失败）。为什么：这是 T10 自己引入的争用点，挂上 sink 后每节点两次全局锁会改变被测对象。
- include/AI/neural_network/v3/run/profile_layer.h — 只改注释（挂接时机与锁口径说明），对外公开签名一行未动（用户裁定 H）。

## 关键决策
（无）

## 验证方式与结果
（未填写）

## 未完成项
（无）

## 遗留风险
- DX12 时间轴的惰性 resolver 依赖 rhi::set_active_device()（只有 UI/CV 宿主路径会调），v3 纯 compute 路径不设置它 ⇒ 生产路径上 attach_rhi_timeline 仍返回 false，timeline 数组为空。已实证：探针 publish=0 时 attach=0/available=0/backend=none；publish=1 时 attach=1/12 条 mark。属于既有 rhi 侧设计边界，T10 未越界改它。
- bench_inference_v1v2 实跑（--device rhi，真 DX12 设备）v3_profile.json 的 timeline 仍为 []：原因同上，bench 不调 set_active_device。行级 profile 正常（rows=74/2 帧）。
- timeline 数值量级为亚毫秒（0.009–0.8 ms），因 DX12 实现每节点 submit_and_wait，属该设施既有粒度约束（dx12_perf_timeline.h 文件头已声明为观测者效应），非本轮引入。
- profile_layer.h 与 profile_layer.cpp 的历史注释仍有 ** 与反引号（§3.3 历史容忍），本轮新增行已全部合规；本次修正了自己新写的 4 处。

## 下一步建议
质量轮独立复跑：三态（未定义/FORCE=1/FORCE=0）× 两构型、4 值锚点、C2 位级门、零开销 obj 检索、timeline 挂接与非挂接两态；文档同步留待后续文档轮（本次未碰 compute_context.md/compile.md/executor.md/gpu_backend.md）。
