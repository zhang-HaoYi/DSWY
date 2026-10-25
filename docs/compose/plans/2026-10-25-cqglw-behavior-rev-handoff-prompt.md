# CQGLW_TAA `behavior_rev` 接续提示词（V1/V2 语义锚 + 键表归位）

> 交出方：DSH 父会话（2026-10-25 19:00，CQGLW_TAA 认知负荷整改线）
> 基线提交：`743c56ca`（诊断外提）+ `b5cf5682`（改动前 restore-point）
> 相关手册：`docs/开发手册/ai/neural_network/training/cqglw_taa_assigner.md`（§4.2 键表 / §5.6 时序 / §5.8 插桩契约 / §8 基线固化）
> 相关转化文档：`docs/开发手册/ai/neural_network/ultralytics_model_loading.md`
> **接手前必读**：本文件 + 上述两本手册。**方案已裁决，不要重新做方案探讨，直接实现。**

---

## 0. 一句话现状

上一轮把诊断插桩从 `assign()` 里外提为 `DiagCtx`，`assign()` 907 → 526 行，行为零变化（15 套件 248/248 绿、FNV `0xf14b8c5450fc0b08` 未漂移、§8.3 四个 hex 未重标、探针源码零改动）。

本轮要做的**不是重构算法**，是给配置面加一个**语义锚**：

> 现在一份模型 config 只记「用户显式写的那几个键」，其余全靠库的**当下默认值**。默认值一改，同一个模型文件的行为就静默变了。`behavior_rev` 就是给"没说的地方用哪套默认"钉一个版本号。

---

## 1. 已裁决（父会话确认，**不得改判**）

| # | 裁决 |
|---|---|
| E1 | 版本值用 `"V1"` / `"V2"` 字符串；键名定为 **`behavior_rev`** |
| E2 | **缺省 `behavior_rev` = `"V1"`**，V1 = 今天跑出来的全部默认（R-Geo 三键默认开）。不得改成"缺省最新"——那会让所有历史模型静默漂移 |
| E3 | **V2 暂无内容**（尚未测试）。本轮 V2 只占位：展开表里给一条空记录 + 文档说明，**不得引入任何行为改动**。V1 与 V2 在当前代码下行为必须逐位相同 |
| E4 | 键表归位（C1）与 `behavior_rev`（B1）**同批做**。理由：rev 需要一个"属于自己的键表"当落点，否则只能塞回 `yolov8_loss.cpp` 的硬编码数组，等于加固要拆的结构 |
| E5 | 设计哲学（用户原话）：**配置驱动网络；`cqglw_taa` 的配置只属于它自己**。因此 24 个分配器键的权威表归 `CqglwTaaAssigner`，`Yolov8Loss` 只做透传，不再持有键名清单 |
| E6 | 优先级链（高→低）：`cfg.assigner_params` > `TrainConfig` 显式 > JSON `loss.params` 显式键 > **`behavior_rev` 展开** > 模块内建默认。显式键永远赢 rev |
| E7 | `behavior_rev` **只对 `cqglw_taa` 生效**。`assigner_type=task_aligned` 时静默忽略，不报错、不半生效 |
| E8 | 默认 `assigner_type` 视为**冻结**，rev 管不到"选哪个分配器"。要动就单独走一次显式变更，不许藏进 rev |
| E9 | 外部模型 `yolov8n-office` **只用于纯推理** ⇒ 不在本轮影响面内（推理路径不构造 loss，见 §3 事实 1） |
| E10 | 记忆逐出（A2，`mem_store_.erase(begin())`）本轮**不动**；A1（λ=0 时不存 `score_ema`）**未裁决，不要顺手做** |
| E11 | 开发手册是唯一规格（用户口径）；本轮的"外部模型 config 约定"写进 `ultralytics_model_loading.md`，不新建文档 |

---

## 2. 硬约束

- **V1 位级保旧**：`behavior_rev` 缺省或显式 `"V1"` 时，15 套件 248 例全绿、FNV `0xf14b8c5450fc0b08` 原值、§8.3 四个 hex（`41C81F2E` / `3C51A0B2` / `41BB3824` / `3C51A0B2`）原样通过
- **探针源码零改动**：`tests/**` 一律不改（探针契约见手册 §5.8：文本逐字节 / 打印顺序 / 计数器语义）
- 分配算法、日志文本、状态机语句时序**一字不动**（本轮只动配置面与键表）
- 每次改动前先 `git commit` 一个 restore-point；改完再提交
- 不新增外部依赖；不新增 `.cpp` 文件到 CMake 源列表以外的地方
- 不碰 A2 逐出、不碰 A1、不碰 V2 行为

---

## 3. 已查证的背景事实（省下重新调研）

**事实 1：纯推理路径不构造 loss，分配器根本不实例化。**
`LossRegistry::create` 只有两个调用点：`src/AI/neural_network/training/dag_trainer.cpp:501`、`src/AI/neural_network/training/trainer.cpp:181`。`src/AI/neural_network/inference/` 下 grep `loss|Loss` **零命中**。⇒ 外部模型纯推理不受任何分配器配置影响。

**事实 2：`loss.params` 随模型走。**
`NetworkConfig.loss`（`include/AI/neural_network/core/config.h`）→ `ConfigParser::to_json` → ① 训练侧 `*_config.json` ② ONNX metadata `mylib_config`（`src/AI/neural_network/versioning/checkpoint_io.cpp:310-336`）。所以 rev 一旦写进 config，就会跟着模型的两种落盘产物走。

**事实 3：外部官方模型是"空 params"通例。**
`examples/yolov8_demo/res/models/yolov8n-office/yolov8n-office_config.json:544-547`：

```json
"loss": { "type": "yolov8", "params": {} }
```

没写 `assigner_type`、没写 24 键里的任何一个 ⇒ 一切都来自默认值。这正是 rev 要保护的对象，也是现成的**兼容性夹具**（别造假的，直接用它）。同文件还有两处与预设不同的约定：`"operator_fusion": false`（预设不写、默认 true）、`"num_classes": 80` + dataset 空。

**事实 4：现网训练产物只记稀疏键。**
`build/bin/Release/yolov8_demo/res/models/yolov8n/yolov8n_config.json` 的 `loss.params` 只有 7 个键（`assigner_type`/`beta`/`conflict_rule`/`denom_scope`/`min_pos_iou`/`size_weighted_loss`/`stage_a_score_ema`）。序列化走"有才写，缺失不写"（`yolov8_loss.cpp:1761` 起 `serialize_config`）。

---

## 4. 待实施任务

### T1 · 键表归位（C1 主体）

**目标**：24 个分配器键的权威表从 `yolov8_loss.cpp` 移进 `CqglwTaaAssigner`，loss 只透传。

**改动点**：

1. `include/AI/neural_network/training/assigner.h`
   - `AssignerBase` 增加自述接口（默认空，既有派生类零改动）：
     ```cpp
     // 本分配器认的配置键（权威表在派生类；loss 只透传，不再持有键名清单）
     virtual std::vector<const char*> config_keys() const { return {}; }
     ```
     若担心每次分配 vector，可返回 `const char* const*` + count，二选一即可（实现优先简单）。

2. `cqglw_taa_assigner.h/.cpp`
   - 新增一张 key spec 表（**只描述元数据，不搬校验逻辑**——校验仍留在 `configure` 原有分支，避免"搬家变重构"）：

     | 字段 | 含义 |
     |---|---|
     | `name` | 键名（与 `configure` 逐字一致） |
     | `map_only` | `true` = 无对应成员、只存 `setup_assigner_params_`（序列化回环用） |
     | `doc` | 一行摘要（供手册核对，不必自动生成） |

     24 行，顺序与现 `assigner_keys[]` 完全一致（便于逐行核对 diff）。
   - `config_keys()` 返回该表；`configure` 保持现结构（逐键手写读取 + 拒收保默认），**不改成循环驱动**（那是下一步，本轮不做）。
   - 表放在类内 `static constexpr`，供 loss 与手册共用一处事实源。

3. `src/AI/neural_network/loss/yolov8_loss.cpp`
   - 删 `assigner_keys[]`（:117-140）与 `k_map_only_keys[]`（:1782-1792）。
   - `setup()` 顺序重排：读 `assigner_type` → `AssignerRegistry::create` → `assigner->config_keys()` → 按表过滤累积到 `setup_assigner_params_` → `configure`。注意保持既有的"累积、同名新值覆盖"语义（注释 :112-116 写明了为什么必须累积）。
   - loss 侧 5 键（`cls_monitor_interval`/`pos_cls_denom`/`neg_cls_denom`/`denom_scope`/`size_weighted_loss`）**不进入**分配器键表，仍由 loss 自己显式处理。
   - `serialize_config()` 的 map-only 部分改为遍历 `assigner_->config_keys()`，用 `map_only` 标志决定"由成员写"还是"从 map 取"。注意 `serialize_config` 是 const，`assigner_` 成员可用。

4. `TaskAlignedAssigner` 同步给一份自己的键表（它现在能吃 `topk/alpha/beta/eps` 等，按它 `configure` 实际认的键列出）。

**风险点**：`setup()` 里 create 提到过滤之前，失败分支的错误码顺序可能变（例如 `assigner_type` 非法时先报哪个错）。用 `test_assigner` 40 例 + `test_yolov8_config` 8 例守住。

**期望 diff 规模**：`yolov8_loss.cpp` −35 行左右，`cqglw_taa_assigner.{h,cpp}` +55 行左右，`assigner.h` +5 行。

### T2 · `behavior_rev`

1. `configure` 读取新键（值域只收 `"V1"` / `"V2"`，其它一律拒收保 `"V1"`；缺键 = `"V1"`）。
2. 展开表（放 `cqglw_taa_assigner.cpp`，紧邻 key spec 表）：
   ```cpp
   // V1 = 2026-10-19 R-Geo 定稿默认（冻结）；V2 = 占位，当前与 V1 同值（未测试，不得引入行为）
   struct RevDefaults { const char* rev; /* 键值对列表 */ };
   static constexpr RevDefaults kRevs[] = { {"V1", ...}, {"V2", ...} };
   ```
   V1 记录**至少**这几项的现值，作为"V1 到底等于什么"的可读凭证：`select_w_geo_gamma=1.0`、`w_geo_boost_enable=true`、`boost_no_align_dilute=true`、`size_select_gamma=0.0`、`stage_a_score_ema=0.0`、`soft_gamma=6.0`、`soft_floor=0.5`、`align_ema=0.9`、`falloff_boost=5.0`、`beta=6.0`、`min_pos_iou=0.0`、`monitor_interval=0`。
3. **生效顺序**（关键，别写反）：先按 rev 播种 → 再逐键读取 `params` 覆盖（现有 `configure` 的读取顺序天然满足，只要 rev 播种在 `read_*` 之前）。等价于 E6 的优先级链。
4. `serialize_config`：`behavior_rev` 必须回环写出（否则 V2 模型存盘后丢版本，下次读回退 V1 —— 这是最隐蔽的倒退）。

**V2 的落法**：`kRevs` 里给一条与 V1 完全相同的记录 + 注释"未测试，占位"。等实验定型再改值，改值时必须同时改手册 §8.4 与预设置。

### T3 · 预设显式钉 V1

`include/AI/neural_network/config/yolov8_presets.h:65-67` 的共享尾（一份宏管两版，**只改一处**）：

```diff
-"loss": {"type": "yolov8", "params": {"assigner_type": "cqglw_taa", "beta": 2, ...}}
+"loss": {"type": "yolov8", "params": {"assigner_type": "cqglw_taa", "behavior_rev": "V1",
+                                      "beta": 2, ...}}
```

同时补 `:42-59` 那段注释：加一句"`behavior_rev` 是本预设的语义锚点，改任何默认值前先确认验收结论属于哪个 rev"。并同步 `docs/开发手册/ai/neural_network/config/yolov8_presets.md`（该文档里有预设 JSON 的逐字摘录，会跟着漂）。

### T4 · 文档

1. `cqglw_taa_assigner.md`：
   - §4.2 键表加 `behavior_rev` 行（值域、缺省 V1、拒收语义）；
   - 新增 §5.9「`behavior_rev`：默认值版本锚」——讲清"稀疏 config + 变化默认 = 静默漂移"这个动机，给 V1 的展开清单与 E5/E6 优先级链；
   - §8.4 改写：原「显式关开关」表前面加一句"历史基线现在有了唯一入口：`behavior_rev=V1`"；但**保留**现有表（V1 内部仍需显式关路径 2，见 E2/E3）；
   - §8.5 键计数口径：分配器键 24 → 25（加 `behavior_rev`），loss 白名单 29 → 30。**三处数字必须同改**（这是本文档自己强调的防漂移）。
2. `ultralytics_model_loading.md`：在 §6「转化检查清单」后补一节「外部模型的配置约定」，内容：
   - 外部官方模型（如 `yolov8n-office`）的 `loss.params` 是**空的**，`assigner_type` 与全部键都落默认；
   - 因此 `behavior_rev` 缺省 V1 —— 即"转化时刻的库默认语义"，升级库不会改变纯推理结果（推理不构造 loss），但**续训/微调会**；
   - 这份文件里 `operator_fusion:false`、`num_classes:80` 与预设不同，属外部约定，不是缺陷；
   - 若要复现某次外部模型续训的历史行为，显式补 `"behavior_rev": "V1"`。
3. `CHANGELOG.md` / `CONTEXT.md`：各加一段/一行（照现有格式）。

### T5 · 测试（`tests/**` 只在必要时新增文件，既有探针不改）

| 用例 | 断言 |
|---|---|
| V1 位级守护 | `behavior_rev` 缺省 & 显式 `"V1"` 两臂：FNV `0xf14b8c5450fc0b08` + §8.3 四 hex 原值 |
| office 夹具 | 读 `examples/yolov8_demo/res/models/yolov8n-office/yolov8n-office_config.json` → `Yolov8Loss::setup` 后 assigner 参数等价 V1 臂；一轮 assign 结果与 V1 臂逐位一致 |
| 显式覆盖优先 | `rev="V2"` + 显式 `w_geo_boost_enable=false` ⇒ 显式值赢 |
| 非法 rev | `"v1"` / `"V3"` / `""` ⇒ 拒收保 `"V1"`，且不 panic |
| task_aligned 忽略 | `assigner_type="task_aligned"` + `rev="V2"` ⇒ 不报错、参数不变 |
| 序列化回环 | `rev="V2"` 存 `serialize_config` → 回读仍 `"V2"` |

夹具建议加在现有 `test_yolov8_config.cpp`（8 例）或 `test_assigner.cpp`（40 例）里，**不新建测试目标**，避免动 CMake。

---

## 5. 验证口径（照抄可用）

构建（VS 18 2026 多配置，Release）：

```powershell
cmake --build build --config Release --target test_assigner test_cqglw_taa_targeted `
  test_assigner_multigt_dose test_cqglw_taa_churn_probe test_cqglw_taa_size_select_probe `
  test_cqglw_taa_cand_pool_probe test_yolov8_assign_state test_yolov8_loss_targeted `
  test_yolov8_loss test_batch_grad_scale test_yolov8_soft_probe test_yolov8_loss_multigt_dose `
  test_yolov8_config test_yolov8_ciou_probe test_yolov8_e2e -- /m:8 /nologo /v:m
```

跑（exe 在 `build/tests/Release/neural_network/`），基线：

| 套件 | 例数 |
|---|---|
| test_assigner | 40 |
| test_cqglw_taa_targeted | 55 |
| test_assigner_multigt_dose | 15 |
| test_cqglw_taa_churn_probe | 10 |
| test_cqglw_taa_size_select_probe | 9 |
| test_cqglw_taa_cand_pool_probe | 3 |
| test_yolov8_assign_state | 6 |
| test_yolov8_loss_targeted | 38 |
| test_yolov8_loss | 34 |
| test_batch_grad_scale | 4 |
| test_yolov8_soft_probe | 2 |
| test_yolov8_loss_multigt_dose | 11 |
| test_yolov8_config | 8 |
| test_yolov8_ciou_probe | 7 |
| test_yolov8_e2e | 6 |
| **合计** | **248** |

金标：FNV `0xf14b8c5450fc0b08`；hex `41C81F2E` / `3C51A0B2` / `41BB3824` / `3C51A0B2`（`test_yolov8_loss`，见手册 §8.3）。

---

## 6. 环境坑（都是实测踩过的）

1. **构建类命令被 `BUILD-EXEC-GUARD` 拦截**：命令文本里含 `build` / `cmake` / 可执行路径都会被拦。必须带 `sandbox_permissions`（`danger-full-access`）+ 中文 justification 重试**同一条命令**。不要改用别的工具绕。
2. **`.git` 与 `src/AI/...` 目录对 pwsh 写权限被拒**（`edit`/`write` 工具可写）。`git add/commit` 需要提权；`[System.IO.File]::WriteAllText` 写这些目录会 `Access denied`，别指望脚本改文件。
3. 文件是 **CRLF**（无 BOM）；`edit` 工具按原文精确匹配，改动前先 `read` 到位。
4. `tests/engine/res/models/明日方舟：终末地_祀/`（47 MB）**不要入库**，`git add -A -- . ':(exclude)tests/engine/res/models'`。
5. `test_yolov8_e2e` 偶发**用例全绿后**退出 AV（0xC0000005，线程池 × 日志管理已知竞态）。**只看 `[  PASSED  ]` 计数，退出码不作判据**。
6. 构建产物在 `build/tests/<Config>/neural_network/`，不在 `build/bin`。

---

## 7. 沟通口径

- 用户偏好：先描述问题与改法（机制 → 证据 → 代价 → 验证），再动手；**开发手册是唯一规格**；改前必须 commit。
- 不要引入未裁决的改动（A1 / A2 / V2 行为）——需要就单独问。
- 交付时按"改了什么 / 怎么证明没改行为 / 手册改了哪几节"三段说，别贴大段代码。
