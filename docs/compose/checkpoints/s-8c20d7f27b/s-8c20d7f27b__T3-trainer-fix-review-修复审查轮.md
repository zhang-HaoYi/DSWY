# T3-trainer-fix-review-修复审查轮

生成时间：2026-12-12T04:41:20.168Z
> 会话：s-8c20d7f27b

## 本轮目标
只读复核 T3 修复轮对 F1/F2/F3/F4/F5 的闭环：代码位置、守卫语义、错误码逐字一致性、新断言有效性、口径登记、范围冻结，并独立复跑构建与 5 目标回归。

## 变更文件
- （只读，未改任何源码/文档）仅新增 build\_review_status.txt 与 build\_review_test.txt 两份取证产物（build/ 已被 .gitignore:2 忽略）

## 关键决策
- F1 认位置不认措辞：train_plan.cpp:104-106 的 set_training(true) 在 tp.plan 派生（83-85）之后、损失节点追加（117 起）之前，与 compile.cpp:941-943 的 infer⇒eval 对称；compile.cpp mtime 2026-12-05 16:09 早于本轮（train_plan.cpp 2026-12-12 12:22），本轮未碰 v3/compile/**。
- F2 认 RAII：EvalModeGuard 析构 restore() 覆盖 evaluate_val 的全部早退（含 count==0 的失败返回与 continue），进入切算子 eval+损失 eval 门，退出先恢复算子训练态再关损失门。
- F4 认比较完整性：c_segment_reforward_bitwise 对两次 forward 的每个输出张量做全缓冲 memcmp + 逐元素 max_abs（非抽样），DEBUG_EXPECT_TRUE 经 record_failure 是真失败（test_assertions.h:113-118），非软打印。
- F5 认『不做位级门』：用例对 nb=1/nb=4 的 diff 只 print 不断言，硬门只有『初始化 diff=0』与 elements 相等；手册 §13.3 明写 nb=1 也不做位级门。
- F3 判定：归属全部正确（1019 已剔除画布整除、1020 已含 strides/画布整除/in_channels 非正、1022 含布局总量为 0、1023 含开批、1025 含尾标/参数个数），但『全表逐字』未达成 ⇒ 记 1 项未闭合（文档层，非代码阻塞）。

## 验证方式与结果
构建前 Get-Process msbuild,cl,link,cmake 为空；单目标串行 cmake --build build --config Release --target test_v3_trainer 成功（仅基线 LNK4075）。直跑 test_v3_trainer.exe：12/12 PASSED、exit=0。F1：训练臂 n01 mean 0→0.593716(8/8,max_abs=1.01725)、var 1→0.213322(max_abs=0.938296)；n05 mean 0→0.0741151(max_abs=0.306352)、var 1→1.15961(max_abs=0.679399)；train_loss 29.9774→24.25、steps=9、training()=1；eval 反证臂统计变化元素=0/max_abs=0（train_loss 仍 25.7155→22.7138）。F2：带 val/不带 val 两臂 BN 统计差 diff=0/max_abs=0、跑完 training()=1、val_loss=25.3194 val_samples=2。F4：outputs=1、det 22176 元素 memcmp_mismatch=0、max_abs=0、首值 -3.51057 末值 1.30941。F5：初始化 20 参数/3758 元素 diff=0 max_abs=0；nb=1 关裁剪 diff=472 max_abs=5.96046e-08（v3 位移 0.214038）；nb=1 开裁剪 diff=0 位移 0.058887（登记为不具区分力）；nb=4 关裁剪 diff=2606 max_abs=0.13045。既有读数未变：真实数据 24.8092/21.7409/20.7193、首批 26.8809→末批 21.7083。ctest -R "^(test_v3_trainer|test_train_loss_bridge|test_train_session|test_train_plan|test_yolov8_loss)$" = 5/5 Passed 3.30s。范围：git status 566 行 = 基线 556 + 10（train_plan.cpp 1 M + v3/train/* 与 v3/run/train_session*、3 个新测试 ?? 共 9），无基线条目消失；v1 冻结 numstat 7 1（include/.../dag_trainer.h）与 29 22（src/.../dag_trainer.cpp）不变；无 v3_trainer* 残留目录。

## 未完成项
- F3『全表逐字』未闭合：§13.7 有 4 个代码分支未登记——1019 的『批次划分失败』(trainer.cpp:582，仅 §13.1 步10 的失败码列间接体现)、1020 的『num_classes 非法值』(trainer.cpp:337)、1020 的『detect_head 无 output_00 端口 / det 输出不是图输出』(trainer.cpp:389/394)、1026 的『验证集无有效样本可评估』(trainer.cpp:949-952，全手册无记载)。
- F3 附带的 trainer.h 头注释摘要与 §13.7 不逐字一致 5 处（均为头注释省略、无实质冲突）：1019 缺 learning_rate<0 / max_grad_norm<0 / epoch 越界；1021 缺『输出表不含 det 输出』；1022 缺『损失布局总量为 0』；1023 缺『开批』；1025 缺『尾标不符』与『参数个数』。

## 遗留风险
- F1 改变含 BN 网络训练数值路径（BN 从冻结统计变为单样本批统计），真实 YOLOv8 训线与 v1 的差异属用户已裁定设计差异；按 v1 BN 统计数值对拍者会看到系统性偏差。
- F5 的 v1 侧依赖 DAGTrainer save_every=1 + CheckpointIO::load_into 回填，v1 检查点格式或算子序变化时该用例会响亮失败（不会静默通过），但也意味着它耦合了 v1 的检查点实现。
- F2 的守卫在 val 期间把整个计划算子置 eval，当前 evaluate_val 与训练同线程串行；将来若出现重叠训练前向会读到 eval 态。

## 下一步建议
把 §13.7 补齐 4 个未登记分支（建议按 1019/1020×2/1026 分条），并把 trainer.h 头注释改为『摘要，权威表见 train.md §13.7』或以相同措辞补齐 5 处省略；除此之外 F1/F2/F4/F5 与范围冻结全部可复现，无需返工代码。
