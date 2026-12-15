# T3-doc-readouts-修复轮

生成时间：2026-12-12T06:06:03.063Z
> 会话：s-8c20d7f27b

## 本轮目标
按质量轮 B 实测值纠正三处「文档/注释读数与实际不符」：lr 单调性措辞、§13.8 两格陈旧读数、数据集目录单字符笔误；只改注释与手册文字，不改逻辑代码与测试。

## 变更文件
- include/AI/neural_network/v3/train/trainer.h:127-136 — lr 标定注释删掉「0.02 三档逐 epoch 单调下降 / 唯一单调」断言，改为：0.01 是候选里唯一三档全单调但收敛更慢；0.02 收敛更快、只有 batch=4 在 e3→e4 回升 +0.97%，故取默认；另补 0.1 batch=4（e4=14.23）、0.05 batch=16（e5=17.5018）的实测回升点
- docs/开发手册/ai/neural_network/v3/train.md:667 — 0.02 行三格批注由「逐 epoch 单调」改为 batch=1/16 逐轮下降、batch=4 标注 e3=12.4166 → e4=12.5372 回升 +0.97%
- docs/开发手册/ai/neural_network/v3/train.md:671-674 — 默认值结论段重写：0.01 唯一三档全单调但更慢；0.02 收敛更快、回升幅度远小于 0.05/0.1/0.2；末值 batch=1/4 与 0.05 差 3% 量级以内、batch=16 为 20.6891 对 17.5018
- docs/开发手册/ai/neural_network/v3/train.md:657 — 数据集目录 weed-and-crop-detection-… 改为 weeds-and-crop-detection-…（单字符笔误）
- docs/开发手册/ai/neural_network/v3/train.md:773 — synthetic_epoch_and_lr_schedule 读数 27.0156/24.1983/22.8661/22.4939 改为实测 26.6447/24.9642/23.3899/22.3116
- docs/开发手册/ai/neural_network/v3/train.md:775 — checkpoint 行 max_abs=0.217094 改为实测 0.283854（直跑末批 23.2336 / 续跑末批 23.1956 保留不动）

## 关键决策
- 默认值 kSampleScopeLr = 2.0e-2f 保持不动，本次只纠措辞
- §13.8 表其余 11 行逐行与直跑打印核对，均为 R1 单段口径、数值全对，未发现残留 T3 两遍协议/batch 分母读数，故不改
- 0.05 / 0.1 行读数保持原样，仅在 trainer.h 注释里补具体回升轮次以支撑「0.02 回升幅度更小」
- checkpoint 的 task 参数按工具要求用 T3（该文档纠偏属计划中 T3 Trainer 的返工轮）；父会话原话的 task=R1 不被工具接受（只接受 T<n>）

## 验证方式与结果
直跑 build/tests/Release/neural_network/test_v3_trainer.exe 抓打印：合成 4 epoch = 26.6447→24.9642→23.3899→22.3116、max_abs_batch_loss_diff=0.283854，与改后文字逐值一致；lr 读数取自 build/_r1_lr_sweep_final.log 与 build/_r1_lr_sweep6.log 两次独立运行（0.02 batch=4 e3=12.4166→e4=12.5372，0.01 三档全单调，0.05 batch=16 e4=17.4707→e5=17.5018 即 +0.18%），两份日志逐值相同；grep 自查「唯一单调」「逐 epoch 单调」全仓库已无命中，trainer.h 注释无 ** / 反引号 / 代码围栏 / emoji；kSampleScopeLr 仍为 2.0e-2f，未改逻辑代码与测试，未跑构建。

## 未完成项
（无）

## 遗留风险
（无）

## 下一步建议
交父会话汇总，等下一轮裁定
