# T2-v3-compile-interpreter-r2-实现轮

生成时间：2026-11-14T09:08:22.079Z

## 本轮目标
T2 全量实现：IR→ExecPlan 8 段 pass 链 + 参考解释器 + 最小 lowering + 三个测试 + 四页手册 + 锚点回核

## 变更文件
- include/AI/neural_network/v3/compile/exec_plan.h — 新增：ExecPlan/PlanNode/PlanBridge/Bitmap/ScheduleEntry/MemorySlot/MemoryPlan 结构 + plan_hash/cache_key/derive_bitmap/bitmap_version_of 声明（plan_hash 只覆盖确定性字段，operators 权重不入 hash，C12）
- include/AI/neural_network/v3/compile/compile.h — 新增：CompileOptions（variant/thread_budget/validate 开关/weight_axis_perm）与 compile() 入口；头部写死 8 段 pass 链与 V3C 错误码表（C4/C5 红线）
- include/AI/neural_network/v3/compile/lower.h — 新增：最小 NetworkConfig→IR lowering 与 ensure_builtin_registered 声明（决策 15/16 语义复刻；T3 前端接管的过渡件）
- include/AI/neural_network/v3/compile/weight_layout.h — 新增：权重重排轴置换 transpose_axes 与按算子名回填 bind_weights（决策 14 顺序解耦；C5 逐位对拍入口）
- include/AI/neural_network/v3/run/interpreter.h — 新增：参考解释器（const ExecPlan& 只读消费，C4/C5）
- src/AI/neural_network/v3/compile/exec_plan.cpp — 新增：canonical_json/plan_hash/cache_key（fnv1a64 单源）+ 全整数成本模型 node_cost + derive_bitmap/bitmap_version_of（预算入版本哈希，决策 22）
- src/AI/neural_network/v3/compile/lower.cpp — 新增：lowering（V1 input_index/-1 稳定排序端口序、forward_dag outputs 镜像、规范化 Kahn、operator_fusion 不进 IR/C11）+ 13 个内置算子契约幂等登记（含 dfl_anchor 常量节点）
- src/AI/neural_network/v3/compile/compile.cpp — 新增：8 段 pass 链（恒等 BN 折叠/DFL anchor 内联、P2 布局声明、快照枚举融合 pass、桥物化零合成、位图/调度/内存/变体）+ 规范化 Kahn + keyed factory（lambda 静态类型直调 setup，零 dynamic_cast，决策 19）+ 前置 validate 与后置结构校验（C5）
- src/AI/neural_network/v3/compile/weight_layout.cpp — 新增：N 维轴置换（rank 匹配才应用，恒等=逐字节拷贝）与 bind_weights 按名回填（V3W1001-1004 确定性错误）
- src/AI/neural_network/v3/run/interpreter.cpp — 新增：顺序解释器（输入→值槽→按 nodes 序 forward/forward_multi→按 outputs 收集；语义逐条对齐 V1 execute_dag_forward_）
- src/AI/neural_network/CMakeLists.txt — 纯追加：AI_NN_V3_SOURCES 增加 v3/compile/{exec_plan,lower,compile,weight_layout}.cpp 与 v3/run/interpreter.cpp 共 5 个源
- tests/ai/neural_network/CMakeLists.txt — 纯追加：test_compile_passes/test_plan_repro/test_interpreter_vs_v1 三个 target（DEPENDS ai_neural_network_v3+ai_neural_network+debug_test，WHOLE_ARCHIVE opengl/dx12 配方，SOURCE_DIR/SELF_EXE 定义，TIMEOUT 300/300/900，SKIP_RETURN_CODE 77）
- tests/ai/neural_network/v3/test_compile_passes.cpp — 新增 9 用例：恒等 BN 折叠、DFL anchor 内联、融合仅注册表驱动、显式桥零合成、位图预算+重建、内存生命周期/别名/峰值/动态槽、train|infer 变体、权重重排逐位（恒等 memcmp==0 + 非恒等金标转置）、前置校验 V3C1001
- tests/ai/neural_network/v3/test_plan_repro.cpp — 新增 4 用例：删缓存重建+文本回解析同 hash、预算 3vs7 区分、规则集版本失效缓存键、跨进程 --emit-plan-hash 子进程自写结果文件三方比对
- tests/ai/neural_network/v3/test_interpreter_vs_v1.cpp — 新增：office 配对资产 V1 build_dag+load vs V3 lower→compile→bind→解释器，@96/@160/@640 同输入 memcmp 断言 0 并打印 diff 计数；宽路径读 config + ANSI 窄路径给 v1 窄 ifstream（同 bench 口径）；资产缺失 main 返回 77
- docs/开发手册/ai/neural_network/v3/compile.md — 新增：编译管线手册（8 段 pass 表/V3C·V3L·V3W 错误码/内置契约/示例/测试索引），TOC 纯文本标题
- docs/开发手册/ai/neural_network/v3/exec_plan.md — 新增：ExecPlan 手册（结构字段/规范化 hash 规则/缓存键三元组口径/参考解释器一节）
- docs/开发手册/ai/neural_network/v3/bitmap.md — 新增：位图手册（整数成本模型公式表/块划分/重建与预算区分口径）
- docs/开发手册/ai/neural_network/v3/memory_plan.md — 新增：内存计划手册（五步分配算法/峰值别名动态轴口径）
- t2_v3_logs/ — 新建：git_status_after.txt、cmake_diff_t2.txt、test_*.out、ctest_t2_and_t9.out、ctest_final_t2_and_t9.out、t9_regression_direct.out、t2_anchor_check.ps1、t2_anchor_check.out

## 关键决策
（无）

## 验证方式与结果
【构建】cmake -S . -B build 重新生成（首次 configure 因测试源缺失 generate 失败，补齐源后重生成，仍为 build\ 同目录）；定向 target：mylib_ai_neural_network_v3 → 退出 0（MSVC /LTCG，仅 rhi 头 C4240 既有告警）；test_compile_passes / test_plan_repro / test_interpreter_vs_v1 → 全部编译链接成功产出 exe；exe 时间戳逐个核对晚于对应源码（exe>src=True）。全程只做定向 target 构建，无全量/无 --clean-first/无换目录，日志只写 t2_v3_logs\。【测试】ctest -C Release -R 'test_compile_passes|test_plan_repro|test_interpreter_vs_v1|test_parallel_inference' → 100% tests passed, 0 failed out of 4（test_parallel_inference Passed 48.87s / test_compile_passes 0.19s / test_plan_repro 0.36s / test_interpreter_vs_v1 6.95s，Total 56.41s，退出码 0）。【t9 回归】test_parallel_inference.exe 直跑实录：[ RUN ] parallel_inference_fixture.t9_v1_v2_outputs_memcmp_identical → [ OK ] → [ PASSED ] 15，EXIT=0。【位级门实录】[office] operators=37 operator_fusion=false；IR nodes=37 ir_hash=c867bb5c76878de7；plan nodes=37 plan_hash=79adde056a44aa0a cache_key=c867bb5c76878de7|ac5183c60b1e7edd|f888468b6d10d917 bound=37 elems=3162480；[@96] memcmp_fail=0 elems=27216；[@160] memcmp_fail=0 elems=75600；[@640] memcmp_fail=0 elems=1209600；[office] TOTAL memcmp_fail=0 elems=1312416；[repeat] @160 双跑位级一致 → PASSED 1。【复现门实录】[repro] plan_hash=17f387ea6a97dfd0；[cross-proc] parent=17f387ea6a97dfd0 child1=17f387ea6a97dfd0 child2=17f387ea6a97dfd0 → PASSED 4/4；[ruleset] A=ac5183c60b1e7edd B=1c73b2a4f71ba10b。【位图门实录】[bitmap] budget1=07c89ad7b55f2e5f budget8=c63eba056c0951ae blocks 1 vs 8；[memory] slots=4 peak=1536 arena=1728；dynamic mid: peak=704 arena=704。【grep 门】src/include 的 v3/{compile,run} 零命中 DAGBuilder/intraop_scheduler 字面（注释已改写为中文口径）；v3/run 下 parse|load 零命中；v3 测试无容差 eps 断言（仅注释声明无容差）。【锚点回核】t2_v3_logs/t2_anchor_check.ps1 → SCALE=160 OK=160 MISMATCH=0 NOTFOUND=0 VERDICT=PASS。【git 基线】47 行 → 48 行，唯一新增 ?? t2_v3_logs/；v1/v2 生产文件零改动，两处 CMake 为纯追加（git diff --stat：src +33 / tests +103 含 T1 既有追加，cmake_diff_t2.txt 存档）。

## 未完成项
- 未跑全量 ctest（113+ target 回归）——C14 只允许定向构建/定向测试；本轮只跑了 T2 三新测 + t9 定向回归，全量回归留给 T12 收口
- 未实现：T2 范围外的形状传播（lowering 产出的 value.shape 为空 ⇒ office 内存计划全按 dynamic 登记，需 T3 前端补形状后才能量化 arena）
- 未实现：桥的执行（T2 解释器不执行 plan.bridges，桥产物值仅登记生命周期；执行器语义属 T4）
- 未实现：多输出节点（T2 后置校验强制每节点恰 1 输出端口，多输出 head 属 T5）
- 融合后的 CBS权重量值搬运未做实测（office 位级门走的是无融合注册表路径；融合用例只做结构断言，CBS vs 三连位级等价属 T9 对拍框架范围）

## 遗留风险
（无）

## 下一步建议
派 T2 只读质量轮：按 5 条质量门逐条取证（位级/复现/位图/无解析+只读/融合仅注册表），复跑 t2_v3_logs/t2_anchor_check.ps1 与四测 ctest，重点审查 lowered outputs 镜像、融合链判定、内存分配算法与跨进程取证的诚实性
