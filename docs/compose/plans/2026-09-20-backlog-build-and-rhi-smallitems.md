# Backlog：构建面与 RHI 小项（自 C2f GPU 前反向主线摘出）

> **来源**：本文件由 `docs/compose/plans/2026-09-13-c2f-gpu-forward-backward.md` **主线摘出**（**摘出时点 = 本笔提交时点**；**来源时点 = `5159b80d`**，该文件中旧 `:4638-4644` = P6、旧 `:4646-4652` = P7）。
> **收录范围**：**不在主线范围**的待办 —— 即原主线 **P6 / P7** 两节（摘出依据 = 用户裁定：二者与主线的 C2f GPU 前反向 / 池化全链路 / P5 RHI 绑定镜像工作**相对独立**；主线文件自此**只留指针**，不再保留正文）。
> **行号纪律（本仓）**：本文件内一切行号引用**必须带时点**；下文每节前的「摘出时点 / 来源行号」标注即该纪律的实现形式（写作 = **符号式 + 带时点行号**）。
> **开工前须重测**：文中数字与行号均为**登记时点值**（各节的登记时点见其标注）；开工前**必须现场实测复核**，**不得**直接采信。

---

> **摘出时点 / 来源行号**：摘出时点 = 本笔提交时点；来源 = `docs/compose/plans/2026-09-13-c2f-gpu-forward-backward.md` 旧 `:4638-4644`（**来源时点 `5159b80d`**）。以下正文自该处**逐字**搬运，一字未改。

### P6 —— 链接缺口：`test_inference` / `test_yolov8_train`（纯构建面，造成覆盖空洞）

- **症状**：`LNK2001 __imp_glewIsSupported` / `__imp_glGetIntegerv` + `LNK1120`（符号来自 1.14.19 起在库内的 `src/AI/neural_network/compute/compute_context_vram.cpp`）。
- **根因/范围**：`mylib_ai_neural_network` 含 GPU 专属 TU 引 GLEW，而这两个目标（与已修的 `test_operators`/`test_dag_trainer`/`test_trainer`/`test_yolov8_loss` 同族）**未链** `$<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>`。
- **影响**：`InferenceEngine::forward`（Task 7 的埋点处之一）**没有可运行回归目标**。
- **修法**：二者各补一行链接（范式照 `tests/ai/neural_network/CMakeLists.txt` 已修的目标）。**建议同时做根治评估**：让 `mylib_ai_neural_network` 自身传递 GLEW 依赖（否则每新增一个纯 CPU 测试目标都要记得补）。
- **验收判据**：两目标可构建并跑通（记录基线数值）。

---

> **摘出时点 / 来源行号**：摘出时点 = 本笔提交时点；来源 = `docs/compose/plans/2026-09-13-c2f-gpu-forward-backward.md` 旧 `:4646-4652`（**来源时点 `5159b80d`**）。以下正文自该处**逐字**搬运，一字未改。

### P7 —— 其余小项（低风险，可顺手）

1. **测试夹具缺惰性注册**：`test_operators`（4 个失败）与 `test_trainer`（0/2）的用例**从不调用 `ensure_built_in_registered()`** ⇒ `create`/`create_sub` 失败后访问 `.value()` 抛 `Bad optional access`。修法：用例开头统一调用该入口（`builtin_registry.cpp:45`），并在断言前先查 `ok()`。
2. **`test_dag_trainer` 退出期 `0xC0000005`**（用例全过）：既有 teardown 问题 ⇒ **不得以 exit code 单独判红/绿**（已记 `## Rules`）。
3. **GLSL uniform 命名迁移**：`concat`/`dfl_decode`/`sort`/`batchnorm`/`layernorm` 的 forward shaders 仍是旧命名（约定 = `push_constant_1_N`）。⚠️ **注意**：`concat` 另有 **P1** 的独立错值缺陷，**不要**与这条命名迁移混为一谈。
4. **`dag_trainer.cpp` 的静默丢弃**：`sync_cpu_backward_cache_from_gpu()` 返回 false 时 `print(_war) + continue`（丢弃该算子整个反向）。本轮已给它加了计数（`gpu_path_telemetry`），但语义仍是「静默继续」⇒ 可评估改为显式失败或计入训练结果。
5. **`_channel_slice`/`_elementwise_add` 未进 CONTEXT「关键文件」索引**：本轮文档同步刻意未动该表（它是精选索引）⇒ 需要时再补。
