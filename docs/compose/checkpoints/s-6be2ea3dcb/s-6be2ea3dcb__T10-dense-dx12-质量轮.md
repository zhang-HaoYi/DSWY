# T10-dense-dx12-质量轮

生成时间：2026-11-20T12:09:09.158Z
> 会话：s-6be2ea3dcb

## 本轮目标
T10.0b 只读质量轮：独立复核 dense 的 DX12 原生 HLSL 补齐（根因结论 / GL 行为不变 / HLSL 与 GLSL 语义对齐 / 实测数据可复现 / 回归面 / 代码卫生 / 范围 / 遗留登记）。

## 变更文件
（无）

## 关键决策
- 质量轮判定 PASS：根因结论成立（就地替换+翻译器未改，(3,33) 列号可用代码+存量 rhi 日志同机制反证），GL 行为零变化，HLSL 与 GLSL 逐 token 对齐，实测与检查点逐字一致，回归全绿，卫生/范围/遗留登记均达标。
- 必修项：无。
- 建议（不计入必修）：① 补 DX12 dense backward 长期回归用例（当前仅静态等价+实现者临时探针证据，探针源已还原不可复跑）；② 补一条低成本守门（断言 dense 各 HLSL 源不含 "layout("，且 "[numthreads(" 位于 void main 之前），防日后回退到翻译路径；③ 翻译器坑仍存（含 numthreads 属性就地就近问题），建议在 rhi 侧单列，别让下一个算子重复踩。

## 验证方式与结果
结论：PASS（8/8 条全 PASS，无必修项；2 条建议）。只读执行：未改文件、未改 git、未构建；仅运行已构建产物（跑前核 mtime：exe 均晚于源码 19:45:46/19:46:01）。
1) 根因 PASS。(a) include\rhi\directx12\dx12_shader.h:560-600 确实**就地**把 `layout(local_size_x = ...)` 替换成 `[numthreads(lx, ly, lz)]`（:587 hlsl.replace(pos, ...)），未把属性挪到 main；(b) `git status --porcelain -- include/rhi/directx12/dx12_shader.h` 空输出，mtime=2026-10-17 13:30:41 ⇒ 翻译器未改。列号独立复算成立：parse_shader_code 从 #version 行之后开始（:399-401），故翻译结果第 3 行 = 首个资源声明 `RWStructuredBuffer<float> Input : register(u0);`，'：' 恰为第 33 列（"RWStructuredBuffer<float>"25+空格+Input5+空格=32）；同机制在存量 build\tests\rhi\Testing\Temporary\LastTest.log 得 (3,34)/(3,37)，分别对应 InputA(6 字符)/InputRGBA(9 字符) ⇒ 列号模型 26+len(name)+1 完全吻合，反证 (3,33) 成立。
2) GL 路径 PASS。4 处 pick_shader 实参均为 `ctx.backend() == rhi::backend_type::directx12`（dense_operator.cpp:407/580/631/681），fp16_select.h:57 `p.source = dx12 ? hlsl : glsl` ⇒ 非 DX12 恒取 GLSL；native 槽位 GL 侧仍取 native_glsl（fp16_select.h:64）。实跑 build\tests\Release\neural_network\test_gpu_dense.exe exit=0，[PASSED] 2，[Dense Forward] max_diff=1.19209e-07。
3) HLSL 语义对齐 PASS。逐 token 比对：fp32 forward（GLSL:53-57 vs HLSL:433-437 `sum=Bbuf[col]; for k<IF: sum += Xbuf[row*IF+k]*Wbuf[col*IF+k]`）、fp32 bwd_input（GLSL:87-91 vs HLSL:466-470 `Wbuf[j*IF+col]`）、fp32 bwd_weight（GLSL:121-125 vs HLSL:499-503）、fp32 bwd_bias（GLSL:149-153 vs HLSL:527-531）、fp16-A forward/bwd_input/bwd_weight/bwd_bias 的 row/col/oc/ic 映射与累加顺序逐项一致；fp16-A 位位置同（偶数=低16位、奇数=w>>16；写端先清对侧 16 位再 OR，`packHalf2x16(vec2(v,0))&0xFFFF`≡`f32tof16(v)&0xFFFF`，均 RN）；native 仅 forward（k_dense_forward_fp16_native_hlsl 唯一，反向 pick 只传 7 参无 native 槽）且 half×half→widen float 累加（HLSL:758 vs GLSL:381）。绑定序与 u0..uN 一致（dense_operator.cpp:422-440/592-603/643-654/692-701）。
4) 实测可复现 PASS。实跑 t10_gpu_probe.exe exit=0：dense 6 行全 OK（2 shape × fp32/fp16-A/fp16-B），[SUM] rows=73 child_units=16 child_fail=0；OK=69 / SKIP=3 / N/A=1 / hard_failures=0；结论 PASS。dense max_abs：fp32 (1,64)=2.38418579e-07 / (4,256)=8.34465027e-07；fp16-A 1.10375881e-03 / 2.0134449e-03；fp16-B 9.62257385e-04 / 2.13479996e-03（与实现轮检查点逐字一致）。
5) 回归面 PASS。全部 exit=0：[PASSED] test_gpu_dense 2、test_gpu_conv2d 4、test_gpu_batch_norm 9、test_gpu_batch_norm_fp16 9、test_gpu_backward_tensor 18、test_gpu_dx12_cbs_silu 1；test_interpreter_vs_v1 [PASSED] 1，[@96]/[@160]/[@640]/[office] TOTAL memcmp_fail=0 elems=1312416。`t9_v1_v2_outputs_memcmp_identical` 全仓 tests/CMakeLists 搜索为空 ⇒ 实现者所述「该 target 不存在、改跑 test_interpreter_vs_v1」属实。
6) 代码卫生 PASS。两文件 diff 无 printf/cout/#if 0/TODO/FIXME/临时诊断行；rhi 侧零改动（无新增 rhi→AI 依赖、未把 AI/ include 引入 rhi）；dense_shader.h 注释 3 处已更新（头:1/16-18、fp16 块:159-160、native 块:331-332），无「只有 GLSL / native_hlsl 传 nullptr」类残留；全仓仅 attention_operator.cpp:108-257 仍 /*dx12=*/false，属执行计划已声明的范围外既有缺口。
7) 范围 PASS。19:46 之后非 build 目录的改动只有 src\AI\neural_network\operators\dense_operator.cpp（19:46:01）与 include\...\dense_shader.h（19:45:46）；其余为 lead 并行 docs（parity.md 19:50、frontend_json.md 20:06、gpu_backend.md 20:08、execplan 20:08 仍在写）与既有未提交存量；git status 现 82 行。
8) 遗留登记 PASS。检查点「未完成项」第 24/25 行 + 「遗留风险」第 31 行三条齐全：DX12 dense backward 无长期用例、fp16 native 仅 forward、翻译器未修（其它算子仍可能踩同一坑）。

## 未完成项
- 建议 1：新增 DX12 dense backward 回归用例（fp32 + fp16-A），把实现者临时探针的证据固化为测试。
- 建议 2：加 HLSL 源守门断言（无 layout(、[numthreads 在 main 前），或为 dense 增加静态单测。
- 建议 3：翻译器 numthreads 就地替换缺陷单列遗留（影响其它把 GLSL 塞 hlsl 槽位的算子：attention 等）。

## 遗留风险
- 旧失败日志 build\t10_probe_logs\child_key_dense.log 已被本轮成功运行覆盖（现为 6 行全 OK），(3,33) 无法用原始失败日志直接复核；已用翻译器代码逐行推导（第 3 行、第 33 列）+ 存量 test_rhi_dx12 同机制日志 (3,34)/(3,37) 的列号模型反证，结论不受影响。
- DX12 dense backward（fp32 3 个 + fp16-A 3 个 HLSL）本质量轮只做静态逐 token 等价检查，无持久运行证据；实现者称临时探针（SHA256 已还原、源内无 bwd 单元）实测通过，不可复跑。
- cbuffer 声明 4 int、dispatcher 实际只写 3/3/3/2 个 root constants（dense_operator.cpp:415/586/637/687）；未写入的 push_constant_1_3 为未定义值但着色器不读取，属 batch_norm BNOutputParams（batch_norm_shader.h:320-324）既有同型模式，不构成本轮缺陷。

## 下一步建议
父会话据此收口 T10.0b（PASS，无必修）；建议三条按 T10.x 排期，本轮不阻塞。
