# T10-dense-dx12-实现轮

生成时间：2026-11-20T12:02:32.264Z
> 会话：s-6be2ea3dcb

## 本轮目标
为 dense 补齐 DX12 原生 HLSL 计算着色器（fp32×4、fp16 route A×4、fp16 native forward×1），把 4 处 pick_shader 改为 dx12=true + 真实 hlsl 源，使 dense 在 DX12 上 6 档不再 GPU-FAIL，且 GL 路径与 CPU 位级零变化。

## 变更文件
- include/AI/neural_network/gpu/shaders/dense_shader.h — 末尾新增「DX12 原生 HLSL」段：k_dense_forward_hlsl / k_dense_backward_input_hlsl / k_dense_backward_weight_hlsl / k_dense_backward_bias_hlsl（fp32）、k_dense_forward_fp16_hlsl / k_dense_backward_input_fp16_hlsl / k_dense_backward_weight_fp16_hlsl / k_dense_backward_bias_fp16_hlsl（路线 A packed uint + f16tof32/f32tof16）、k_dense_forward_fp16_native_hlsl（DXC cs_6_2 float16_t half 乘 + float 累加），全部按 conv2d/batch_norm 的既有约定（[numthreads] 紧贴 main、u0..uN register、b0 cbuffer 补齐到 4 int）。为什么：dense 原先在 hlsl 槽位塞 GLSL 并靠 rhi 翻译，翻译结果在 DX12 上必然编译失败。同时更新文件头与两段过期注释（原注释称 dense「与 fp32 版同样只有 GLSL / native_hlsl 传 nullptr」）——注释已与事实不符。
- src/AI/neural_network/operators/dense_operator.cpp — forward / backward grad_input / grad_weights / grad_bias 四处 pick_shader：hlsl 与 fp16_hlsl 槽位改为传入新 HLSL 源，dx12 轴由常量 false 改为 ctx.backend() == rhi::backend_type::directx12，forward 的 native_hlsl 槽位由 nullptr 改为 k_dense_forward_fp16_native_hlsl。为什么：这是 dense 在 DX12 上走真实 HLSL 的唯一开关；GL 分支因 dx12=false 仍恒取 GLSL 源，行为逐字不变。

## 关键决策
- 诊断结论 = (a) 翻译器对 dense 的 GLSL 形态失效 + (c) dense 本来没有 HLSL 源；不是 (b) 通用缺陷。根因精确到一个构造：convert_glsl_to_hlsl 把 `layout(local_size_x = 256) in;` **就地**替换成 `[numthreads(256, 1, 1)]`（dx12_shader.h:560-600），而 dense GLSL 的这条 layout 位于所有 buffer 声明之前 ⇒ 该属性挂到第一个资源声明 `RWStructuredBuffer<float> Input : register(u0);` 上；fxc 对「属性修饰的资源声明 + `: register(...)`」报 `(3,33): error X3000: syntax error: unexpected token ':'`（第 3 行第 33 列正好是该寄存器绑定冒号）。已用 SDK fxc.exe 重建同一源文本精确复现 (3,33)，与 child_key_dense.log 全部 6 条失败行一致。
- 按用户裁定与优先级 1 走「手写 HLSL」，**不动** include/rhi/directx12/dx12_shader.h：把 numthreads 移到 main 属 rhi 通用图形抽象改动，影响所有 GLSL→HLSL 消费方、风险面远大于 dense 一处，且与「dense 应像 conv2d/batch_norm 一样有真实 HLSL」的方向不符。
- HLSL 与 GLSL 逐 token 对齐：同样的 batch/out/in 线性索引映射（row=idx/OF、col=idx%OF）、同样的 `sum = bias; for k: sum += X*W` 累加顺序、累加器恒 float；fp16 路线 A 用 f16tof32/f32tof16（等价 unpackHalf2x16/packHalf2x16，同一 RN 舍入），packed 原子读改写位置（低 16=偶数下标、高 16=奇数下标）逐字一致；native 侧 half×half 乘积先舍入到 half 再 widen float（C4 铁律）。
- cbuffer/根常量口径沿用既有 HLSL 约定（4 int 补齐），dispatcher 只写 push_constants.size() 个值（3/3/3/2），根签名声明值多于实际写入是既有 bn_output 已证安全的模式。
- 9 个新 HLSL 在接进构建前先做离线编译校验：fxc /T cs_5_1 编译 8 个（fp32 4 + fp16 route A 4）全 OK，dxc -T cs_6_2 -enable-16bit-types 编译 native 1 个 OK。

## 验证方式与结果
实跑命令与关键输出：① `cmake --build build --config Release --target t10_gpu_probe`（build 工具）成功；`build\tests\Release\neural_network\t10_gpu_probe.exe`：[SUM] rows=73 child_units=16 child_fail=0；status OK=69 SKIP=3 N/A=1；hard_failures=0；结论 PASS。dense 行（改前 6 档全 GPU-FAIL X3000 (3,33)，改后）：`[ROW]|dense|(1,64)|fp32|OK|2.38418579e-07|913|913|20|4|7.16045184e-05|104|128|128|`、`[ROW]|dense|(1,64)|fp16-A|OK|0.00110375881|101696|101696|99568|10863|0.00671606149|128|128|128|`、`[ROW]|dense|(1,64)|fp16-B|OK|0.000962257385|1445632|1445632|206064|12900|0.113377638|128|128|128|`、`[ROW]|dense|(4,256)|fp32|OK|8.34465027e-07|195|195|92|13|1.64333861e-05|1707|2048|2048|`、`[ROW]|dense|(4,256)|fp16-A|OK|0.0020134449|709930|709930|112397|18719|0.0461784838|2045|2048|2048|`、`[ROW]|dense|(4,256)|fp16-B|OK|0.00213479996|693008|693008|203714|20663|0.0658539515|2048|2048|2048|`；[AGG] dense fp32 OK / fp16-A OK / fp16-B OK。② 反向 DX12 实测（临时诊断单元，跑完已还原探针源、SHA256=5A230212… 与原件一致）：`t10_gpu_probe.exe --child=bwd` exit=0 → `[BWD] fp32 OK max_abs dx=5.96046e-07 dW=2.38419e-07 db=0 (tol=1e-05)`、`[BWD] fp16 OK max_abs dx=0.00237918 dW=0.000939369 db=0.000795364 (tol=5e-03)`（4 个 fp32/route-A 反向 + native 均由真实 dispatch 执行）。③ GL 回归（build 工具定向构建后运行，均 exit=0）：test_gpu_dense PASSED 2（[Dense Forward] max_diff=1.19209e-07）、test_gpu_conv2d PASSED 4（3x3 max_diff=4.76837e-07）、test_gpu_batch_norm PASSED 9、test_gpu_batch_norm_fp16 PASSED 9、test_gpu_backward_tensor PASSED 18、test_gpu_dx12_cbs_silu PASSED 1。④ 位级基线：target `t9_v1_v2_outputs_memcmp_identical` 不存在（glob 全仓无 test_*v1_v2*memcmp*），改跑 tests 里的 V1 vs V3 输出 memcmp 用例 test_interpreter_vs_v1（PASSED，[@96]/[@160]/[@640] memcmp_fail=0，[office] TOTAL memcmp_fail=0 elems=1312416）。⑤ git status：开工 77 行 → 收工 81 行；本会话仅 `M include/AI/neural_network/gpu/shaders/dense_shader.h`、`M src/AI/neural_network/operators/dense_operator.cpp`（按 mtime 核对：除 build/ 外本会话只改这两个文件，无新增文件；探针源与原件逐字节一致）；其余 4 行增量来自 lead 并行写入的 docs（plan / gpu_backend.md / checkpoints），非本会话改动。

## 未完成项
- 长期回归用例缺失：DX12 dense backward 无现成 test target（test_gpu_dense 走 opengl，test_gpu_backward_tensor 无 dense 反向），本次反向验证靠临时探针单元完成且源已还原 ⇒ 建议 T10.x 增补 DX12 dense bwd 用例。
- dense fp16 native 反向不存在（GLSL 侧本轮也仅 forward native），DX12 fp16 反向恒走路线 A。

## 遗留风险
- 影响面：所有走 DenseOperator 的路径（V3 训练/推理、v1/v2 网络）在 DX12 上现在会选中新 HLSL 并真实执行；GL 路径不变（dx12=false 恒取 GLSL）。fp32 前向实测 max_abs 8.3e-07（与 conv2d 同量级），说明 GPU 侧 fma 收缩差异照旧存在但不扩大。
- fp16 B 轨（native）本轮只补了 forward（与 GLSL 侧 native 覆盖对齐）⇒ DX12 fp16 反向走路线 A fp16 HLSL，不是 native；GL 侧同形态，非新差异。
- 反向 6 个 HLSL 没有长期回归用例：探针只覆盖 forward，本次用临时诊断单元（生产入口 run_gpu_backward，fp32/fp16 双档）实测通过后已把探针源文件按 SHA256 还原（5A230212…），未留用例；若 T10.x 要求长期守门，需要另加 DX12 dense backward 用例。
- 未修 rhi 的 GLSL→HLSL 翻译器：仓库中若还有别的算子把 GLSL 塞进 hlsl 槽位，在 DX12 上仍会踩同一 (3,33) 坑（本次只处理 dense）。
- fp16 前向 fp16-B 档 max_abs 0.00213、max_rel 0.066（|ref|>=1e-3 口径），与 conv2d fp16-B（0.00236 / 0.52）同量级，属 half 存储+half 乘的正常误差，不是错值。

## 下一步建议
质量轮可独立复核：重跑探针确认 dense 6 档 OK、抽查 HLSL 与 GLSL 的索引/累加顺序一致性、核对 git status 仅两个文件。
