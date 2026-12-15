# T2-v3-compile-interpreter-实现轮

生成时间：2026-11-14T06:23:32.432Z

## 本轮目标
IR→ExecPlan 编译管线 + 参考解释器 + 位级/复现/位图质量门（本轮实际产出=完成全部前置调研与设计定案、验证构建工具链可用；代码零落盘）

## 变更文件
- 无源码/测试/手册/CMake 改动 — 本轮为实现前的完整调研与设计定案，按父会话指示提前收口上报
- 无 t2_v3_logs 目录 — 未进入构建验证阶段，下一轮创建

## 关键决策
- 构建权限：本会话 build 工具直接可用（T1 轮的审批拒绝不复现），下一轮先 build 后测试即可
- 权重绑定方案：CheckpointIO::load_onnx_into 按索引匹配 ONNX 节点（checkpoint_io.cpp:689-713，节点数+逐位 op_type 校验），计划算子序若与保存序不一致会静默错位/报错 → 测试采用『DAGBuilder 参照实例 + CheckpointIO::load_into + 按算子名把 Parameter 张量拷入 plan 算子』解耦顺序依赖；不依赖编译期拓扑序与 V1 完全一致
- 多输入端口序：V1 语义=input_index 升序、-1 按连接出现序稳定排在最后（inference_engine.cpp:298-316）；IR 端口命名用零填充 input_00/input_01…，map 字典序即执行序，lowering 复刻同一 comparator
- 输出收集镜像 V1：forward_dag 优先收集全部 detect_head 输出、无 detect_head 则取叶节点（inference_engine.cpp:439-463）；lowering 按此规则写 Ir::outputs，保证与 V1 predict().outputs 一一对应可 memcmp
- 常量折叠范围受 T1 IR 硬限制：Value 无数据载荷（ir.h:54-65），且 C12 缓存键仅 IR hash+规则集+位图版本 → 折叠必须与权重无关：仅做参数可判定的恒等 BN 消除与 DFL anchor 参数内联；『BN 折入卷积』类权重依赖折叠既破缓存键又破位级门，明确不做
- 融合门控：Registry 无融合规则枚举 API（仅 find_fusion(name)），经 snapshot() JSON 解析枚举规则名再 find_fusion 取函数对象（不给 registry.h 加字段/不插行，避免 T1 手册锚点行号漂移致 MISMATCH）；门1 位级对拍必须用『只注册算子、不注册 CBS 融合规则』的 Registry 实例，匹配 V1 operator_fusion=false 的 37 节点未融合图（office config 第 4 行 false）
- 算子实例化零 dynamic_cast：v1 的 setup 是 4 份 dynamic_cast 分派（C6 禁新增副本），v3/compile 建 keyed factory 表（每 op_key 一个 lambda，lambda 内静态类型直调 setup），不改 T1 registry.h
- 解释器语义：单输入 forward、多输入 forward_multi（基类缺省=forward(inputs[0])，与 V1 对非 detect/concat 多输入的 else 分支逐字等价，inference_engine.cpp:414-424）；计划节点序=编译期规范化 Kahn（就绪集取字典序最小，保证 dump/parse 往返后 plan_hash 稳定）
- plan_hash=fnv1a64(规范化 JSON)，仅含确定性结构字段（节点/端口/参数/位图/调度/内存/variant + ir_hash + rule_set_version + bitmap_version），排除权重字节、指针、时间戳；缓存键=三元组按方案原文
- 位图：blocks=f(整数成本, thread_budget)，bitmap_version 哈希含 budget → 不同预算必产不同 bitmap_version 且 plan_hash 可区分（门3）；成本模型全程整数运算避免 FP 舍入漂移
- CMake 接线：v3 编译/解释器引用 v1 算子内核与 Tensor → 新测试 target DEPENDS ai_neural_network_v3 + ai_neural_network + debug_test，并按 test_parallel_inference 配方补 WHOLE_ARCHIVE opengl/dx12（ai_neural_network 含 GPU TU）；不给 mylib_ai_neural_network_v3 加 DEPENDS（避免牵连 T1 四个纯 CPU 测试链接），新源文件只追加进 T1 段的 AI_NN_V3_SOURCES
- 测试文件规划：test_compile_passes.cpp（折叠/重排逐位/融合仅注册表/bridge 显式/位图/内存/variant）、test_plan_repro.cpp（重建+跨进程 --emit-plan-hash 双跑+预算区分）、test_interpreter_vs_v1.cpp（office @96/@160/@640 三档 memcmp，SOURCE_DIR+资产缺失返回 77 跳过）
- 手册：compile/exec_plan/bitmap/memory_plan 四页，TOC 用纯标题（无括号后缀，T1 死锚教训）；锚点脚本与日志落 t2_v3_logs\

## 验证方式与结果
【构建工具链验证成功】build 工具定向命令 `cmake --build build --config Release --target test_ir_model` 退出 0，产出 mylib_ai_neural_network_v3.lib + test_ir_model.exe（MSVC 18.7.8 /LTCG）——本会话构建权限可用，与 T1 轮『no approval service is composed』不同，下一轮可直接定向构建。【未跑】T2 新测试（尚未编写）；ctest -R test_parallel_inference 回归本轮未跑，基线证据沿用 T1 质量轮实录（Passed 84.18s 100%，t9 [OK]）。【已核实资产】examples/yolov8_demo/res/models/yolov8n-office-old/ 三件套在库（config 9874B + onnx 12.6MB + class_name.txt）。

## 未完成项
（无）

## 遗留风险
- 代码零落盘：编译管线/解释器/测试/手册全部未实现，下一轮工作量即为 T2 全量
- 若下一轮选择『直接 CheckpointIO::load_into(plan.operators())』路径，必须先证明计划拓扑序与 DAGBuilder Kahn 序逐位一致（含 adjacency 出现序），否则按索引错位——已给按名拷贝方案规避
- office config operator_fusion=false 与方案『CBS 统一折叠』的张力：位级门要求未融合图，T3 需接管该决策（本设计以 Registry 实例不注册融合规则解决，需质量轮认可）
- registry.h/ir.h 为 T1 锚点文件，任何行号变动都会 MISMATCH——T2 全程只新增文件
- @640 单帧 CPU ≈2.6s（bench 注释），三档双臂测试预计数十秒，需设 TIMEOUT
- 融合后的权重量值搬运（conv+bn→conv_bn_silu 子算子参数拼接顺序）需读 ConvBnSiLU/BatchNorm::parameters() 实序后实现，本轮未读完

## 下一步建议
父会话直接派 T2 新实现轮：按本检查点 decisions 即可开工（调研不必重复）；顺序=先写 include/v3/{compile,run} 头与 src/v3/{compile,run} 源 → 追加两处 CMake → 三个测试 → 构建（本会话已证可用）+ t9 回归 → 四页手册+锚点脚本 → longrun 检查点，再派只读质量轮
