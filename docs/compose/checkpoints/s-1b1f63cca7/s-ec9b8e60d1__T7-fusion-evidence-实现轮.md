# T7-fusion-evidence-实现轮

生成时间：2026-11-29T03:25:02.826Z
> 会话：s-ec9b8e60d1

## 本轮目标
T7-fusion-evidence 实现轮：补齐三阻塞证据——① GPU 整网 fused vs unfused 数值对拍 ② fold_cache 世代失效钩子 ③ CPU 交错 A/B ≥6 对重测

## 变更文件
- include/AI/neural_network/compute/compute_context.h — 纯追加 generation_ 计数 + generation()/advance_generation_for_test() 访问器；shutdown() 与成功 initialize() 各 ++generation_（一次完整 shutdown→initialize 跨两个世代）
- src/AI/neural_network/operators/conv_bn_silu_operator.cpp — fold_cache_ 键以 ctx.generation() 最先混入（世代变更 ⇒ 键必变 ⇒ 必 miss ⇒ 重折+新设备上传）；键其余成员与 memcmp==0 命中语义一行未动
- include/AI/neural_network/operators/conv_bn_silu_operator.h — invalidate_fold_cache 注释补世代语义（钩子本体保留为世代外显式失效入口）
- tests/ai/neural_network/test_gpu_dx12_cbs_silu.cpp — 新增用例 cbs_fold_cache_generation_invalidate（(d)：真实 shutdown→initialize 断言 generation+2、重建后首帧必 miss（misses==2 hits==0）、重折输出 vs 关缓存重折 memcmp==0）
- tests/ai/neural_network/v3/test_gpu_net_fusion_parity.cpp — 新文件：DX12 下 office ONNX 整网 fused(23,enable_fusion=true,enable_fusion=false 双 CompileOptions 直接构造非 env) vs unfused(37) GpuExecSession 对拍
- tests/ai/neural_network/CMakeLists.txt — test_gpu_net_fusion_parity target 纯追加登记（TIMEOUT 900 / SKIP_RETURN_CODE 77）
- old/t7_cpu_ab/run_ab.ps1 + runs/*（12 run 全套 console.log/meta.txt/status_before+after）+ summary.txt + REPORT.md + gpu_net_fusion_parity.log + cbs_fold_cache_generation.log — CPU A/B 与两用例证据落盘

## 关键决策
- 融合门控形态读源码确认：CompileOptions::enable_fusion（compile.h:66 缺省 false）为唯一真源，MYLIB_V3_FUSION 只是 bench 进程内的翻译；测试直接构造两个 CompileOptions，不碰 env、不碰 compile.h（compile.h 本轮零 diff 已核实）
- GPU 执行器 vs 融合解释器**不设位级硬断言**改为 max_abs≤1e-3 记录级：首轮跑出 bit_equal=NO max_abs=6.1e-5，与第 4 棒质量轮事实一致（640 档 CPU 解释器双跑位级即漂 gemm N 余数 ULP，T9 office@160 位级门只对 160 单帧成立）；640 GPU 整网强设位级会把固有噪声误判为回归
- 框数/类别一致性判据具体化为「平铺检测张量按 4*reg_max+num_classes=144 切块、类别段 argmax 逐位置一致」（office 输出是 [1,1209600] 平铺、非 NCHW 4 维，首轮 4 维探针失败后改平铺切块；num_classes=80/reg_max=16 从 plan 节点参数读取）
- 世代递增点钉在 shutdown() 末尾与 initialize() 成功出口（失败路径不虚增）；测试用真实 shutdown→initialize 而非 advance_generation_for_test 等价构造（实测 gen 7→9 增量=2 自证递增点），等价性无需额外论证
- CPU A/B runner 的『对』= 同 wall 窗内相邻两进程 f0→f1：bench 的 MYLIB_V3_FUSION 在 build_v3_plan 进程内翻译为 enable_fusion，进程级 env 决定同进程双臂不可行；『同 run V1 归一』由 bench 自带 v3onnx_lat_over_v1 满足（质量轮口径）
- A/B 规模 rounds=6/对（t6 是 rounds=1）：单 run 175~304s，12 run 总 ~36 分钟，6 对达到任务下限；不改 bench 任何阈值/断言（C10 纯追加纪律，bench 源码本轮零改动）

## 验证方式与结果
构建串行（每 build 前 Get-Process msbuild/cl/link/cmake 确认空）Release 定向 target 三个：test_gpu_dx12_cbs_silu（含世代用例）、test_gpu_net_fusion_parity（新）、bench_inference_v1v2（Release 补建）。运行：test_gpu_net_fusion_parity exit 0 三门 PASS；test_gpu_dx12_cbs_silu exit 0（含新用例 (d) PASS）；runner 12 run 全 exit 0 且 status_before==status_after。git diff 核对：compile.h 0 行 diff；我方改动=compute_context.h(+27)/conv_bn_silu_operator.h(+30 注释)/conv_bn_silu_operator.cpp(世代入键 3 行)/test_gpu_dx12_cbs_silu.cpp(+239)/CMakeLists.txt(+32 追加块)/新文件 test_gpu_net_fusion_parity.cpp；其余 porcelain 为用户并行改动（未回滚未暂存未清理）。日志落盘 old/t7_cpu_ab/{gpu_net_fusion_parity.log,cbs_fold_cache_generation.log,runs/*,summary.txt,REPORT.md}

## 未完成项
- CPU A/B 结论仍为「无结论」：区间跨 1.0 + 窗口不干净，融合对 CPU 单帧延迟的影响未定论（未复现 1.4x 也未证明持平）——需空载窗或更多对数才能收敛
- GPU 整网对拍只在 DX12 实机跑通；OpenGL 后端未跑（本机 DX12 可用，按用例设计 DX12-only）
- 世代钩子的生产调用点只有 fold_cache 键混入一处；conv2d/dense 的 invalidate_gpu_param_cache 若同受世代影响属另一条线，本轮未评估（任务只点名 fold_cache）

## 遗留风险
- GPU 整网对拍的 max_ulp 值巨大（2883584/2473984）——来自近 0 值元素（检测分数跨 0 的 ULP 被压缩放大），max_abs 4.77e-5 与 CPU 层 3.8e-5/4.0e-5 同量级；ULP 门未设（记录级），质量轮若要求 ULP 口径需另行裁定
- CPU A/B 6 对区间 [0.829,1.182] 跨 1.0，中位 1.042；窗口 CPU 占用 26%~77% 不可控，结论只能写「无结论」，融合性能问题悬而未决（未复现也未排除 1.4x）
- 对 5 吞吐对内比值 1.335 离群（f0_5 窗口最差 wall 277s）——两进程窗内交错仍有机器噪声穿透，若质量轮要求更窄区间需空载窗
- fold_cache_hits_/misses_ 非原子问题按任务要求未动（仅登记）；generation 键混入不改任何线程安全语义
- runner 的 f0/f1 相邻对共享窗口但非同进程双臂——若质量轮认定这不满足『同 run 交错』口径，需要给 bench 加进程内双臂档（属 bench 改动，本轮禁区外未做）
- 用户 147 行并行改动仍在工作区且持续增长（现 porcelain 256 行，含 runtime/periodic_timer 等新文件）——我的 6 文件改动与其在同文件上重叠的只有 test_gpu_dx12_cbs_silu.cpp/CMakeLists.txt（追加式，未回滚未暂存未清理）

## 下一步建议
质量轮验收：① 复核 test_gpu_net_fusion_parity 三门与 1e-3 口径是否被认可为「GPU 整网等价」证据；② (d) 用例的 misses==2 断言口径；③ CPU A/B「无结论」是否需空载窗补采（建议窗口 CPU<20% 时重跑 run_ab.ps1，或改用短 rounds 提高对数）；④ generation 计数是否需登记 fold_cache_hits_/misses_ 非原子问题为独立遗留（本轮未动，按任务要求只登记）
