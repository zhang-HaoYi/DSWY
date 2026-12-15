# T1-v3-ir-registry-实现轮

生成时间：2026-11-13T14:25:32.474Z

## 本轮目标
T1 · v3 IR 与注册表契约：新建 v3 目录/命名空间，IR 承载 values/nodes/tasks/outputs/bridges + schema_version + 规范化序列化 hash；注册表统一登记六类契约 + RuleSetVersion；校验 pass 给确定性错误码 + 节点清单；四个 test_ir_* 单测与两份手册页

## 变更文件
- include/AI/neural_network/v3/ir/{ir.h,hash.h,serialize.h,validate.h} — 新建：IR 核心结构（Value/Node/Task/Bridge/Ir + kIrSchemaVersion=1）、FNV-1a64 单源、规范化 dump/parse/ir_hash/write_dump 声明、ValidateCode 稳定错误码与 Diagnostic/ValidateReport
- include/AI/neural_network/v3/registry/registry.h — 新建：OperatorDesc/FusionRule/SubgraphTemplate/TaskKindDesc/BridgeDesc/ProcessorDesc 六类契约 + 实例化 Registry（std::map 存储保证快照确定性）
- src/AI/neural_network/v3/ir/{ir.cpp,hash.cpp,serialize.cpp,validate.cpp} — 新建：枚举名映射、rebuild_connectivity（节点先于桥、consumers 排序去重）、nlohmann 规范化 JSON 序列化（集合按名排序、outputs 保序、显式类型标签、非有限浮点拒绝）、validate() 非 fail-fast 收集后按 (code,format) 排序（缺端口/形状/多输出未声明/位图空间四类 + 结构/任务/桥/schema 共 23 个错误码）
- src/AI/neural_network/v3/registry/registry.cpp — 新建：六类登记（重复键 already_exists、空键 invalid_argument）、查找、snapshot()（只含声明式字段，函数对象记 0/1 存在性，C12 无指针）、rule_set_version()=fnv1a64_hex(snapshot)
- tests/ai/neural_network/v3/test_ir_model.cpp — 新建：结构（多输出/tasks/bridge/bitmap/schema_version）、连通性、dump 回解析与落盘、C11 无 mode 字段、合法 IR 零诊断
- tests/ai/neural_network/v3/test_ir_hash.cpp — 新建：顺序无关同 hash、字段改动 hash 变、往返稳定、无 0x/时间戳、非有限拒绝、fnv1a64 金标、--emit-hash 跨进程模式
- tests/ai/neural_network/v3/test_ir_validate.cpp — 新建：四类确定性拒绝（2001/3001/4001/6001 断言数值+节点清单）+ 23 个错误码金标 + 诊断确定性 + 未知注册项拒绝
- tests/ai/neural_network/v3/test_ir_registry.cpp — 新建：质量门 2 对照单测（新算子+新融合纯注册表路径）、重复注册拒绝、RuleSetVersion 顺序无关/内容敏感/无 0x、六类登记可查、实例隔离
- src/AI/neural_network/CMakeLists.txt — 文件末尾追加 ai_neural_network_v3 独立静态库 target（5 个 v3 源 + nlohmann 链接）；既有 target 内容零改动
- tests/ai/neural_network/CMakeLists.txt — 文件末尾追加 4 个 test_ir_* target（链 ai_neural_network_v3 + debug_test，纯 CPU 无 GPU 补链）；既有 target 零改动
- docs/开发手册/ai/neural_network/v3/ir.md — 新建：v3 IR 手册（结构/规范化 hash 规则/23 错误码表/示例/测试索引），52 条 file:line 锚点经脚本核对 OK=52 BAD=0
- docs/开发手册/ai/neural_network/v3/registry.md — 新建：注册表契约手册（六类类型表/API/快照规则/质量门 2 对照表述），锚点同批核对通过
- t1_v3_logs/ — 基线与收尾 git status、CMake diff 前后对照落盘（baseline 43 行 → after 47 行，新增仅 4 个 v3 目录，无删除）

## 关键决策
（无）

## 验证方式与结果
【受阻未完成】构建与测试在本会话无法执行：build 工具报 'no approval service is composed'，pwsh 带 danger-full-access 提权重试被自动拒绝（本会话运行时策略：审批提示已禁用，sandbox 升级一律自动拒绝）。按 AGENTS.md 与任务指令，提权被拒后停止重试、如实报告。【已完成的静态验证】(1) git status 前后对照：基线 43 行 → 现 47 行，新增仅 docs/开发手册/.../v3/、include/.../v3/、src/.../v3/、tests/.../v3/ 四个目录，零删除，v1/v2 生产文件零新改动（两份 CMakeLists 的既有基线 diff 行全部保留在 after diff 中，我的改动是纯文件末尾追加 61 行）；(2) 手册锚点脚本核对 52 条全部 OK、0 NOTFOUND/0 OUT_OF_RANGE；(3) 静态代码复查修复 1 处真实编译错误（validate.cpp 中 ShapeResult 未加 registry:: 前缀）并移除 serialize.cpp 两处未用方法与 validate.cpp 一处未用变量；(4) 四个 v1 反例锚点（dag_builder.cpp:53/inference_engine.cpp:43/parallel_inference_engine.cpp:76/trainer.cpp:31）实读核对为 configure_operator/try_setup_operator 分派函数。

## 未完成项
- 构建与运行全部 v3 测试（build 工具与提权均被会话策略拒绝）—— 代码未经编译验证，可能存在残余编译错误
- 跨进程 hash 两次独立进程实测（test_ir_hash --emit-hash 两次运行比对）—— 依赖构建成功
- t9_v1_v2_outputs_memcmp_identical 回归运行 —— 依赖构建成功
- exe 时间戳核对（晚于源码）—— 无 exe 产出

## 遗留风险
- 代码未经过任何编译器检查，首轮构建可能暴露编译错误（尤其是 nlohmann JSON 用法与模板实例化细节）
- test_ir_hash 的 --emit-hash 跨进程验证与 t9 回归必须在有构建权限的会话补跑，否则质量门 1/4 无实测证据
- CMake 追加块依赖 find_package(nlohmann_json) 在同文件前文已执行（line 108 REQUIRED），配置顺序已核对但未经 configure 实跑验证

## 下一步建议
父会话在有构建审批权限的环境中执行：cmake --build build --config Release --target mylib_ai_neural_network_v3 test_ir_model test_ir_hash test_ir_validate test_ir_registry → 运行四个 test_ir_* 与 t9 过滤用例 → 两次独立进程跑 test_ir_hash --emit-hash 比对 hash → 按失败项派修复轮。
