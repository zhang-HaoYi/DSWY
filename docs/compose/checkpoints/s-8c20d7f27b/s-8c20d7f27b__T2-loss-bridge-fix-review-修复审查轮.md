# T2-loss-bridge-fix-review-修复审查轮

生成时间：2026-12-12T03:50:00.985Z
> 会话：s-8c20d7f27b

## 本轮目标
复核 T2 修复轮 4 项修复是否闭环且未放松门

## 变更文件
- 由父会话只读执行：两次独立派发的修复审查子代理均在执行阶段崩溃无输出，改由父会话逐行核对原文（父会话独立于实现者，仍满足不采信自述）
- tests/ai/neural_network/v3/test_train_loss_bridge.cpp:290-327 — 空快照/项数/名字/尺寸四处均已改为 DEBUG_EXPECT_TRUE 显式失败并返回累加计数
- test_train_loss_bridge.cpp:600-603 — 断言 pgA_n==nb、pgB_n==nb、两个累加器非空，参数梯度门自证成立
- include/debug/test/test_assertions.h:152-157 与 src/debug/test/test_runner.cpp:300 — DEBUG_EXPECT_TRUE 经 record_failure 计入 failed，run_all_tests 返回 1，失败不会被吞掉
- tests/ai/neural_network/asset_skip.h — 77 跳过 / MYLIB_REQUIRE_ASSETS 时返回 1 双档语义；test_train_loss_bridge.cpp:944-952 先判 rc 再判资产，真失败不会被伪装成 Skipped
- tests/ai/neural_network/CMakeLists.txt:3285-3288 — set_tests_properties 追加 SKIP_RETURN_CODE 77
- docs/开发手册/ai/neural_network/v3/train.md:523 — 表述改为「本谱系未改动 dag_trainer.*，既有未提交改动属并行工作」，与 git diff --numstat 的 7/1 与 29/22 一致
- train.md:536-543 — §12.8 六个用例读数表，读数与 T2 实现轮及 B 代理实测一致
- test_train_loss_bridge.cpp:890-942 — 新用例钉住冲突诊断：两条 note 命中、读回 batch/cqglw_taa、derived_params 仍为强制值、valid 为真

## 关键决策
- 裁定 (a)：CMakeLists 追加 SKIP_RETURN_CODE 77 属「指定机制的必要一半」，接受为已登记偏差（无此属性 77 会被记 Failed）
- 裁定 (b)：无断言被削弱——本轮只增断言；资产缺失从「真空绿」改为 Skipped 属收紧

## 验证方式与结果
ctest --test-dir build -C Release -R "^（test_train_loss_bridge|test_train_session|test_train_plan|test_yolov8_loss）$" → 4/4 Passed，0 failed，1.69s；git diff --numstat -- src/AI/neural_network/training/ include/AI/neural_network/training/ → 7/1 dag_trainer.h、29/22 dag_trainer.cpp（与基线一致，本谱系零新增）

## 未完成项
- T2 修复审查由父会话执行而非独立子代理（两次派发崩溃）——已在 changes 记录

## 遗留风险
- 资产缺失时整进程 Skipped，即便用 --debug_filter 只跑合成用例也会记 Skipped（沿用 tests 既有先例）
- tests/ai/neural_network/CMakeLists.txt 与 docs 是累计脏文件，diff 行数不能反推单轮改动量

## 下一步建议
T2 判通过，进入 T3（v3::train::Trainer 训练循环与配置）
