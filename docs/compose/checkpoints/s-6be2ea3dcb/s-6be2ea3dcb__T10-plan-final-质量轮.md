# T10-plan-final-质量轮

生成时间：2026-11-20T12:02:09.849Z
> 会话：s-6be2ea3dcb

## 本轮目标
只读质量轮：逐条验证 T10.1 定稿（方案 276 行 / gpu_backend.md 225 行 / parity.md 1 行）的阈值、口径可判定性、11 条现状修正、任务分解、锚点、手册一致性与开放项收敛。

## 变更文件
- （只读质量轮：未修改任何文件、未构建、未改 git 状态；仅读取与运行 check_anchors.ps1）

## 关键决策
- 以「当前工作区 + 最新探针日志」为审查真源，而非实现者自述/T10.0 旧批；行号逐条打开文件核对。
- 9e329b572655bcbb 与 dc1972e3b1876bbb 经 build/Testing/Temporary/LastTest.log 证实，不判为臆造；frontend_json.md 的 53ef9fbcef5a0fe0 才是过时值。
- A/B/E/F/G 判 PASS；C 的 11 条中 10 条落实、⑪ 状态过时；D 结构自洽但 T10.0b 状态过时。整体因 2 处必须修判 fail。

## 验证方式与结果
只读，未改文件/未构建/未改 git。锚点三份文档各跑 check_anchors.ps1（Root=E:\文档\work_space\C++\My_lib）：方案 SCALE=108 OK=108 MISMATCH=0 VERDICT=PASS；gpu_backend.md SCALE=31 OK=31 MISMATCH=0 VERDICT=PASS；parity.md SCALE=46 OK=46 MISMATCH=0 VERDICT=PASS。逐条实读核对：A 阈值逐字一致（1e-4/256/|ref|>=5e-2/5e-3，朴素 ULP 只打印，双参考 CPU fp32 判定；无 1e-3/64 旧门残留，1e-3 仅作 ulp 分档诊断）；B 无「适当/合理/尽量」模糊词（仅 T10.1 自检句）；C 抽查 11 条：vk_device.h 9 处 throw(187-238)、context.h:299/313/327、device.h:29 仅 4 字段、dx12_device.h:390/399、executor.cpp:952/972/1145/1156、concat:532/detect_head:1100（DetectHeadOperator 仅多输入，内部 BranchComposite 才有 forward_device）、conv_bn_silu:338、lower.cpp:335/354、exec_plan.cpp:167/183、compute_shader.h:1752/command_queue.h:609/README:345、fp16_env.h:41/109、家底 31/26 与 16 个 .h(15+fp16_select)、child_inflight.log cache_points_frame2=1、child_vram.log plan.memory=0 与 46.14MB 驻留；D T10.0 探针实测存在（rows=73 child_fail=0 hard_failures=0）、D1 由父会话+检查点验证；G §10 五项均为真未决（#4 随 T10.0b 落地变过期）。关键实测发现：T10.1 定稿(19:51)前，T10.0b 已于 19:45-19:46 在工作区落地（dense_shader.h 新增 HLSL、dense_operator.cpp:401-409 按 ctx.backend() 选 HLSL），19:48 探针复跑 t10_gpu_probe.log 为 OK=69/SKIP=3/N/A=1、fp32 samples=33 max_abs=8.34465e-07 ulp[>=5e-2]=92、dense 三档全 OK；而方案/手册仍写 OK=63/GPU-FAIL=6、4.77e-7、66。另 LastTest.log(11-18 22:28) 证实 9e329b572655bcbb、dc1972e3b1876bbb、041c 来源；14b7eef57e92e6dd 全仓无来源。

## 未完成项
- 必须修 2 项（dense 现状/行号同步、探针数字批次标注）由实现者处理后可复审；其余为建议。
- T10.0b 第三门（反向 pick_shader + ctest -R ^test_gpu_dense）本轮只读未构建，未验证。

## 遗留风险
- 若 T10.3 按旧方案执行「dense 必须回退」断言，会与已修复的 dense 冲突（误判 FAIL 或做无用功）。
- 方案 §9.4 复现命令 ④ 现在会打印 9e32（LastTest.log 已证），但 frontend_json.md 仍写 53ef，读者可能误判台账。
- T10.1 声称「行号核对基线 d9425474（现状树）」，但工作区 dense 两文件已被 T10.0b 改动，行号只在 d9425474 成立。

## 下一步建议
实现者按「必须修」两项同步方案 §2/§5 R4/§6 T10.0b/§7/§9.2 与手册 §4.2/§6/§8.1（或显式冻结 d9425474 基线并注明工作区已前进、给出 19:48 复跑数据），随后复跑 check_anchors 三份文档；建议项择机处理。
