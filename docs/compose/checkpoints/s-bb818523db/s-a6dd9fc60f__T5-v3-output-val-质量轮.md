# T5-v3-output-val-质量轮

> 父会话代录说明：T5 质量轮由独立子代理 t5-quality-2 完成主要独立核验并报告“总体判定：PASS（附非阻塞项）”；其 `longrun checkpoint` 调用因上游 `Messages stream ended before message_stop` 中断卡住，检查点未由该子代理落盘。本文件由父会话依据该子代理最终答复与 `build/profile_on/evidence_t5_qa/` 原始日志代录，未新增质量结论。T5 仍有未独立核完项（见下），不得视为质量门完全闭环。

## 本轮目标
独立核验 T5「v3 训练输出与 val_interval / val_loss」实现轮的 C1/C2、ctest、源码/文档/范围与边界语义；T6 未进入。

## 变更文件
- 未修改源码/文档/测试/证据；质量证据位于 `build/profile_on/evidence_t5_qa/`（由前一个独立质量子代理产生）。

## 关键决策
- 总体判定：PASS（附非阻塞项与待补核清单）；无阻塞项，但文档同步/范围核对未在本轮独立完成，T6 前应补核。

## 验证方式与结果
- **独立 ctest**：`ctest_v3_train_qa.log` 为 13/13 Passed、0 failed、总耗时 22.48s、`ctest_exit=0`（质量轮独立跑出，非复用实现轮证据）。`raw_test_v3_trainer.log` 为 18 tests ran / 18 PASSED，含 T5 新增 5 用例：`val_interval_gates_val_epochs`（7 epoch、interval=3，仅 epoch 2/5 has_val=1，val_loss=22.6826/15.4486，val_samples=2，其余 has_val=0）、`val_interval_zero_disables_val`、`val_interval_default_is_one`、`trainlog_parse_and_format`、`trainlog_batch_lines_gated_by_log_every`（log_every=1 时 headers=1/batch_lines=3；log_every=0 时 0/0）。`raw_test_v3_save_artifacts.log` 为 3/3 PASSED，`validation_interval_gates_images_and_best` 覆盖 due=0/1 交替：epoch1 无图无 best、epoch2 写图+best、epoch3 无图、epoch4 写图+best。
- **C1/C2（Turbo 同口径第二稳定窗，22:24:11–22:25:02）**：`qa_bench_turbo2_summary.txt` batch8 = 116.628 / 117.264 / 122.078 → 中位 **117.264 ≤ 125（C1 PASS）**；batch10 = 119.259 / 123.778 / 122.168 → 中位 **122.168 ≤ 186.7255×1.05=196.062（C2 PASS）**；三次全 exit=0，Turbo GUID 6fecc5ae-f350-48a5-b669-b472cb895ccf 全程、clock 2500/2500MHz。
- **作废/干扰窗口已如实保留**：Silent 窗（22:21:20–22:22:43，GUID 64a64f24…）batch8 163.768/169.226/175.754、batch10 155.007/170.237/172.533，作废；第一 Turbo 窗（22:22:53–22:24:05）batch8 185.525/188.391/196.216 等异常高值，判为干扰窗；三份 summary 与原始 run 日志齐全，不得用其覆盖第二稳定窗。
- **源码已核部分**：`TrainOptions::val_interval=1`（库侧默认 1、0 关闭，1-based 到期轮验证）；`trainer.cpp` 条件 `evaluate_val && val_interval>0 && (epoch+1)%val_interval==0 && !val_indices.empty()` 正确；非到期轮不跑 val、has_val=false、val_loss 保持 -1/未计算；`EpochStats::val_available` 设置逻辑见下边界备注。输出：头行/批行经 `print(MES::_inf, ...)`；`log_every=0` 无头/批行；GPU_mem 由 `compute_context::instance().query_vram()` used_bytes 转 GiB（CPU/失败 `---`）；Instances 逐样本/批化两路径按 `target.size()/5` 累加；box/cls/dfl 从 v1 Yolov8Loss `format_loss_batch()` 只读解析，每批 reset 窗口（不论日志开关），epoch 按样本加权；解析失败 `?`；未改 loss/梯度/BN/优化器数值路径。`train_v3.cpp` 映射 `cfg.val_interval=app_cfg.val_interval`、`evaluate_val=val_interval>0`、`art_opts.val_interval`；`artifacts.h` 的 `val_interval=1` 与 best 注释已读。
- **文档未独立核完**：`train.md §13.20` 四项勘误（16 位措辞、n00 85.4 归属、T1 batch=10 179.528 归属、:1844/:1893 历史 batch=10 注记）、新增 `§13.21`、`demo.md` 同步、T4 四份文档是否被 T5 改、T5 最终 diff 范围/C5 越界，均**未在本轮独立完成**；前序质量子代理证据亦无这些结论。`artifacts.cpp` 的完整到期门/ best 回退代码也未逐行读完，只核了头文件语义与 `_best` 存在性测试行为。
- **非阻塞/边界**：`val_available` 未含 `evaluate_val`：若库侧直接调用者设 `evaluate_val=false` 且 val 划分非空、`val_interval>0`，则 `val_available=true` 而 `has_val` 恒 false，best 可能不再回退 train_loss；model 侧映射同源不会触发，但头注释写“或验证关闭”，需后续核对/修注释或语义。首个验证轮前不产生 `_best.onnx`（按未到期不更新 best 的预期口径）。`train_session.cpp:364` 旧注释未改（不在 T5 写集）。GL/VK 的 GPU_mem 未单独验证；本机仅 DX12 路径；未做 model 侧真实 CLI 训练实跑（留待 T7）；批行为行日志、无 tqdm live 刷新（设计选择）。
- **范围/状态**：工作区 HEAD b6a43f20、大量并行既有改动未触碰；T4 文档与 T5 写集需补核区分。未 commit/stage/revert；未进入 T6。

## 未完成项
- T5 质量门待补核：`artifacts.cpp` 实际到期门/ best 回退逻辑、`train.md §13.20/§13.21` 与 `demo.md`、T4 四份文档未被 T5 改动、T5 最终 diff/C5 越界。
- `val_available` 与 `evaluate_val=false` 的边界语义待核对（非阻塞，但应明确）。
- T6 验证指标表（P/R/mAP50/mAP50-95）未实现；T7 最终质量轮与优化机会汇总未做；收尾未做。

## 遗留风险
- 上游 `Messages stream ended before message_stop` 导致质量子代理无法完成/落盘；本检查点为父会话代录，后续必须以补核与可复核证据为准。
- 性能读数对电源/硬件模式与负载敏感；Silent/干扰窗口已保留，C1/C2 以第二 Turbo 稳定窗为准。
- 首个验证轮前无 `_best.onnx`，短跑（epochs<val_interval）可能没有 best 产物。
- 验证间隔/输出变更虽不改训练数值，但仍需 T7 独立复跑确认 C1/C2 与全量回归。

## 下一步建议
先补核 T5 未完成项（重点 `artifacts.cpp` 实际代码、train.md §13.20/§13.21/demo/T4 文档范围），确认 `val_available` 边界语义；T5 质量门闭环后再派 T6（验证指标表），然后 T7 最终质量轮 + 优化机会汇总，最后按用户授权收尾。若继续使用本会话/新会话，先读 `docs/compose/plans/2026-12-19-v3训练器专项三-性能线10图1s.md` §9 与此检查点。
