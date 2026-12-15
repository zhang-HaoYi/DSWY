# v3/frontend/json（JSON → IR）

> 模块文件：include/AI/neural_network/v3/frontend/json/frontend_json.h（入口）+ src/AI/neural_network/v3/frontend/json/frontend_json.cpp（实现）+ src/AI/neural_network/v3/frontend/frontend.cpp（公共 canonicalize）
> 职责：把 v1 `NetworkConfig`（JSON 解析结果）迁到规范化 IR；**复用 v1 `ConfigParser` 的 JSON 语法解析**，不重写语法、不直接喂 DAGBuilder；产出 IR 后由 T2 编译管线派生 ExecPlan。
> 构建目标：`ai_neural_network_v3_frontend`（新独立静态库，target 前缀 `mylib_`，定义见 src/AI/neural_network/CMakeLists.txt:191）
> 交叉链接：[frontend_onnx.md](./frontend_onnx.md)、[compile.md](./compile.md)、[ir.md](./ir.md)、[registry.md](./registry.md)

## 目录

- [1. 入口与职责边界](#1-入口与职责边界)
- [2. 拓扑语义（与 v1 图构建等价）](#2-拓扑语义与-v1-图构建等价)
- [3. 命名规范化（两前端同 hash 的根）](#3-命名规范化两前端同-hash-的根)
- [4. 参数与形状口径](#4-参数与形状口径)
- [5. 错误码](#5-错误码)
- [6. 支持面与明确不做](#6-支持面与明确不做)
- [7. 测试索引](#7-测试索引)
- [8. 实测取证](#8-实测取证)

## 1. 入口与职责边界

| 入口 | 位置 | 说明 |
|---|---|---|
| `lower_json_config` | include/AI/neural_network/v3/frontend/json/frontend_json.h:29 | 已解析 `NetworkConfig` → `FrontendResult`（IR + 命名映射） |
| `lower_json_text` | include/AI/neural_network/v3/frontend/json/frontend_json.h:33 | JSON 文本 → 先走 v1 `ConfigParser::parse_json`，再上者 |
| `lower_json_file` | include/AI/neural_network/v3/frontend/json/frontend_json.h:37 | 宽路径（`std::filesystem::path`）读文件 → 文本入口；中文/宽路径可用 |
| `canonicalize_ir` | include/AI/neural_network/v3/frontend/frontend.h:105 | 公共命名/顺序规范化（JSON 与 ONNX 共用） |

边界：

1. **解析兼容**：JSON 语法、算子键、参数 `std::any` 类型全部沿用 v1 `ConfigParser`（src/AI/neural_network/v3/frontend/json/frontend_json.cpp:50）；本前端不新增 JSON 字段。
2. **产出 IR，不喂执行器**：T3 起 JSON 前端只产出 `Ir`；T2 过渡件 `lower_network_config` 仍保留给 T2 测试（`Ir` 名字/顺序未规范化），T3 测试走本前端（src/AI/neural_network/v3/frontend/json/frontend_json.cpp:24）。
3. **operator_fusion 不进 IR**：JSON 的 `operator_fusion` 布尔不参与任何 IR 字段（C11）；是否折叠 CBS 只由注册表融合规则决定（见 [frontend_onnx.md](./frontend_onnx.md) §4 与 [compile.md](./compile.md) §4）。

## 2. 拓扑语义（与 v1 图构建等价）

`lower_json_config` 直接复用 T2 `lower_network_config` 的 v1 等价搬运语义，再追加 canonicalize：

| 语义点 | 落点 | 与 v1 对齐方式 |
|---|---|---|
| 多输入端口序 | src/AI/neural_network/v3/compile/lower.cpp:117 | `input_index` 升序、`-1` 按连接出现序稳定排后（同 `inference_engine` 的 stable_sort 比较器）；端口名 `input_00…` 零填充，map 字典序 = 执行取入序 |
| outputs 收集 | src/AI/neural_network/v3/compile/lower.cpp:586 | 有 `detect_head` 节点 ⇒ 只收其输出；否则取叶节点（镜像 `forward_dag`） |
| 图输入 value | src/AI/neural_network/v3/compile/lower.cpp:530 | 单源 = `input`；多源 = `input__<源节点名>`（源序 = 字典序，同 v1 Kahn 先出全部源的口径） |
| 节点输出 value | src/AI/neural_network/v3/compile/lower.cpp:548 | `v_<节点名>`（value 与 unit 不同名，避免 T1 校验 1001） |

注意：canonicalize 之后 IR 内名字为 `n00…` / `v_nXX`，上表是**搬运时**的源名字；测试通过 `FrontendResult.naming` 把 canonical 名映射回 JSON 源算子名，再与 `cfg.connections` 逐节点比对端口序（`naming` 映射断言见 tests/ai/neural_network/v3/test_frontend_json.cpp:155）。

## 3. 命名规范化（两前端同 hash 的根）

JSON 源名（conv_1/bn_1/detect…）与 ONNX 源名（op_0/op_1…，或官方 `/model.0/conv/Conv`）不同；若直接进 IR 哈希，两前端永远不可能同 hash。`canonicalize_ir` 用**与源名无关的结构化 DFS** 统一命名：

1. 生产者索引：value ← 节点输出；重复生产者 ⇒ V3C1022。
2. 从 `ir.outputs` 声明序出发，对每个生产节点先按**端口名有序**递归输入生产者，再后序登记该节点（端口 `input_00/input_01…` 决定遍历序）。
3. 节点名一律 `n00/n01…`（宽度 = max(2, 节点数-1 的十进制位数)）；节点输出 value = `v_<节点名>`（多输出端口追加 `_<port>`）；图输入按「首个消费者 canonical 序, 源名」排序后命名 `input` / `input_1…`。
4. `Ir.name` 规范化为 `network`（源图名/配置名保存在 `CanonicalMap::source_ir_name`）；nodes/values 顺序按 DFS 重排；`rebuild_connectivity()` 重建 producer/consumers。
5. 失败路径：图输出无生产者、有环、有从输出不可达的节点、游离 value ⇒ V3C1022 确定性拒绝。

实现：src/AI/neural_network/v3/frontend/frontend.cpp:65；类型定义见 include/AI/neural_network/v3/frontend/frontend.h:86。

> 为什么不用「按 op_key 计数命名」：类型计数依赖遍历序，而遍历序若按源名做 Kahn 就再次依赖源名；结构化 DFS 只依赖图边与端口序，JSON/ONNX 同图必得同名。

## 4. 参数与形状口径

- **typed params**：IR `params` 为 `std::map<std::string, ParamValue>`；v1 `std::any` 的 int/double/float/bool/string/vector<int>/vector<double> 在搬运时转成 i64/f64/bool/str/i64s/f64s（src/AI/neural_network/v3/compile/lower.cpp:80）。JSON 与 ONNX 两前端最终参数**逐键逐值相等**（质量门 1 的断言项）。
- **dtype/layout/bitmap_space 初始值**：图输入与节点输出统一 `f32 / nchw / none`；形状字段为空 = 动态，**前端不做形状推导**（T2 编译管线把空形状登记为动态槽，见 [memory_plan.md](./memory_plan.md) §4）。形状推导/校验属 T2 之后的形状 pass（T3 只保证两前端初值一致；多输出形态测试显式声明形状，见 src/AI/neural_network/v3/compile/lower.cpp:534）。
- **权重**：JSON 配置本身不携带权重；JSON 臂的权重由调用方用 v1 `CheckpointIO` 装进参照算子，再经 `compile::bind_weights` 或 `bind_frontend_weights` 回填（见 [frontend_onnx.md](./frontend_onnx.md) §5）。前端产物 `WeightBundle` 在 JSON 路径为空。

## 5. 错误码

| 前缀 | 触发 | 位置 |
|---|---|---|
| `V3C1019` | JSON 文本解析失败 / `NetworkConfig→IR` 搬运失败（细节保留 V3L* 或 v1 解析错误） | src/AI/neural_network/v3/frontend/json/frontend_json.cpp:30 |
| `V3C1022` | canonicalize 失败（环 / 不可达节点 / 游离 value / 图输出无生产者） | src/AI/neural_network/v3/frontend/frontend.cpp:65 |
| `V3L1001`-`V3L1008` | 搬运层确定性拒绝（重名 / 参数类型不可迁移 / 无算子 / 无源 / 引用非算子 / 无法确定输出 / 端口超限 / 端口重复） | src/AI/neural_network/v3/compile/lower.cpp:15 |

错误码总表见 [compile.md](./compile.md) §5。

## 6. 支持面与明确不做

- 支持：v1 `ConfigParser` 能解析的全部 `NetworkConfig`（含 c2f/sppf/detect_head 复合算子、多输入 concat、单/多 detect_head 输出、多源输入）；
- 支持多输出：IR 的 `outputs[]` 可为多个（合成用例 `multi_output_pose_channel_form`，tests/ai/neural_network/v3/test_frontend_json.cpp:326 证明 plan 层 2 输出）；
- 不做：形状推导（见 §4）、权重内嵌（JSON 无权重）、`operator_fusion` 语义（C11）、JSON 语法扩展。

## 7. 测试索引

| 用例 | 位置 | 覆盖 |
|---|---|---|
| `office_json_to_ir_structure` | tests/ai/neural_network/v3/test_frontend_json.cpp:132 | 37 节点 / 38 value / 1 输出；算子直方图 7/7/7/8/1/2/4/1；端口序逐节点与 cfg 一致；outputs = detect_head 输出；CBS 三连 7 组存在；v1 DAG 同图 37 算子 |
| `cbs_fold_via_registry` | tests/ai/neural_network/v3/test_frontend_json.cpp:262 | 注册表 `fold_cbs_conv_bn_silu` ⇒ 37→23、`conv_bn_silu`×7、无残留 conv/bn/silu；v1 fused 路径实测 23 |
| `multi_output_pose_channel_form` | tests/ai/neural_network/v3/test_frontend_json.cpp:326 | 合成 IR 两输出：56 = 4+nc+3K（nc=1,K=17）与 51 = 3K；plan.outputs=2、2 个图输入 |

## 8. 实测取证

2026-11-14 T3 实现轮（t3_v3_logs/run_frontend_json.out）：

| 项 | 值 |
|---|---|
| JSON IR | 37 节点 / 38 value / 1 输出 / `ir_hash=ae23ba85600eea4a` |
| plan_hash（无融合、无 ONNX 规则的注册表） | `9e329b572655bcbb`（**实测来源**：`build/Testing/Temporary/LastTest.log` 的 `[json] plan_hash(nofuse)=9e329b572655bcbb` 与 `[fold] plan_hash nofuse=9e329b572655bcbb`，2026-11-18 22:28 批；旧记 `53ef9fbcef5a0fe0` 无实测支撑，**已作废**）。**T9 复核：逐字未变**——该臂的注册表不含融合规则，`enable_fusion` 缺省翻 `true` 对它零影响（T9 实跑 `[json] plan_hash(nofuse)=9e329b572655bcbb`） |
| plan_hash（注册表含 ONNX 规则，对照 ONNX 前端） | `f5c76261d17a8117`（与 ONNX 前端逐字节同） |
| CBS 折叠（`CompileOptions::enable_fusion` **T9 起缺省 `true`**，显式 `false` 可关） | 37→23，`conv_bn_silu`=7，`leftover_cbs=0`，fused plan_hash=`87772fbffb433b0b`（~~`16f48c9c89e02348`~~ 为 T3 值；T9 前置 D 给融合节快照加 `has_weight_fold` 后 RuleSetVersion 变化 ⇒ 融合计划 hash 更新，未融合计划 hash 不受影响）。**T9 复核：该值未变**——用例的注册表是「operators + fusion rules」，T9 前已显式 `enable_fusion=true`，缺省翻转不改变这条装配 |
| v1 fused 路径（只读取证实） | `operator_fusion` = true ⇒ 23 算子（tests/ai/neural_network/test_yolov8_e2e.cpp:155-157；DAGBuilder 构建与调度器初始化见同文件 140-162 段） |
| 多输出合成 | det 通道 56 / kpt 形状 17×3×8400；plan.outputs=2 |

> 注意：`plan_hash` 含 `rule_set_version`（注册表快照哈希）。**只有当两条前端使用同一注册表**（同样登记了 onnx_expand 规则/融合规则）时 hash 才可直接比较；§8 中的 `9e32…`（无融合、无 ONNX 规则）是 JSON 单测注册表（未登记 ONNX 规则）的结果，不是与 ONNX 臂的比较口径。