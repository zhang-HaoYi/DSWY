# T-R1-sample-denom-static-质量轮

生成时间：2026-12-12T05:49:37.194Z
> 会话：s-8c20d7f27b

## 本轮目标
R1 质量轮 A（静态验收，只读）：独立核验 sample 分母单段化改造的 10 个判定项，不构建不跑测试（B 代理负责），输出通过/未通过与路径:行号证据。

## 变更文件
- （只读轮，未改动任何文件）核查范围：include/src 的 v3/train/loss_bridge.*、v3/train/trainer.*、v3/run/train_session.*、operators/batch_norm_operator.*、tests/ai/neural_network/v3/test_train_loss_bridge.cpp、test_v3_trainer.cpp、probe/t17_lr_sweep.cpp + probe/CMakeLists.txt、docs/开发手册/ai/neural_network/v3/train.md §11-§13、STANDARDS.md §3

## 关键决策
- 第 4 项（共享算子 C1 红线）判通过：R1 对 batch_norm_operator 的改动 = .h 新增 running_update_count() 只读接口 + std::uint64_t running_update_count_ 成员，.cpp 两处 ++running_update_count_（CPU 训练态 EMA 之后与 apply_running_ema 末尾）；EMA 公式行、momentum_、训练态判定分支全部为 diff 上下文行（无 +/-），不改前向数值、不改分支、不改变 v1 行为。计数器不在逐元素热路径（每次前向/每次 EMA 各 1 次自增），对位级结果与性能无影响；该算子无 sizeof/memcpy 布局依赖，成员插入安全。
- T6 归一化循环重写（bn_normalize_affine_loop + float_control pragma + MYLIB_BN_HASH 探针）虽出现在同一次 git diff 中，但不属本轮：开工基线快照 baseline-git-status.txt（10:16:22）已记录 src/.../batch_norm_operator.cpp 为 M 而 .h 未改，且 R1 实现轮检查点明确只记了计数器；经静态推导该重写逐元素算式与访问顺序与原实现一致（新序 c→n→s 等价于原 idx 升序），其位级不变性由 T6 自己的哈希探针取证，不在 R1 判定范围。
- 手册 lr 试错表与实现一致：kSampleScopeLr=0.02 是「三档 batch 逐 epoch 单调」的唯一一档，trainer.h:123-133 的读数与 train.md:662-674 的表逐值相符，且 13.4 表明确「实际生效值仍取 cfg.learning_rate」，不存在写一套做一套。

## 验证方式与结果
结论：通过，0 个阻塞问题。逐项证据：1) 防假绿：test_train_loss_bridge.cpp:114-142 手写 ref_params()/make_ref_loss() 不经桥派生；参照侧逐样本 ref->compute→ref->gradient（:551-552 批内、:700-701 单样本），完全不调用 LossBridge 成员；dPred 用 bit_diff 全缓冲比对且先钉 size==kPred（:559、:711），bit_diff 尺寸不等返回 max(size) 即判失败（:268-275）；loss 为标量单元素缓冲（:557、:705）；参数梯度用 grad_bits_diff（尺寸+名字+逐元素，:277-286）并加累加次数自证 pgA_n==nb/pgB_n==nb 与非空（:575-578）。2) 单段：loss_bridge.cpp:260-281 compute→gradient 同一对张量对象、无拷贝；clean_grad_slot（:64-69、:281）只做 isfinite 归零，无 1/nb；v1 侧 yolov8_loss.cpp:851 compute 恒写 R2a 单槽、:1331-1333 gradient 命中即消费（sample 口径 batch_slots_ 恒空，:1325 不进批分支），故每样本恰 1 次 assign。3) 删除面：include/src/tests 下 begin_batch|submit_sample|finish_pass1|pass2_gradient|end_batch|batch_wsum_sum|batch_num_pos_sum|assign_invoke_delta|total_loss|last_dpred 在 v3 train/run 目录仅剩 loss_bridge.h:8-9 历史注释；V3TR1017 全仓仅出现在「已移除/作废」说明（train.md:488/532/566、loss_bridge.h:40、测试负向断言 :804），无常量定义、无抛出路径。5) GradPolicy：train_session.h:101/131-135/193 定义与缺省 clear；train_session.cpp:430-440 clear 才 zero_grad、值梯度槽恒清；forward_calls_ 在 forward_slots 成功点自增（:269），driver/pool 两形态均经该单一入口（:266、:458-459、:474-477），计数准确。6) Trainer 折叠：trainer.cpp:729-763 每样本仅一次 forward_det→step_sample→inject_dpred→backward；批末仅 step()+zero_grad()（:766、:772）；param_grad_acc_ 仅剩 trainer.h:24 历史注释与手册说明，无代码；验证期走 eval_loss->compute（:888）不污染 assign 计数。7) lr：trainer.h:133 kSampleScopeLr=2.0e-2f，:138-142 sample_scope_train_config() 只覆盖 learning_rate、其余沿用 v1 缺省；Trainer 不缩放调用方 lr。10) 注释 token：本轮文件 loss_bridge.*/trainer.*/train_session.*/test_train_loss_bridge.cpp/test_v3_trainer.cpp/t17_lr_sweep.cpp 中 ** 命中仅 char** argv（3 处指针写法，合规）、反引号 0、围栏 0、emoji 0；batch_norm_operator.* 的本轮新增行（git diff 的 + 行）token 命中 0。9) t17_lr_sweep：probe/CMakeLists.txt:208 EXCLUDE_FROM_ALL TRUE、无 add_test（:6 注释明示），t17_lr_sweep.cpp:214-219 无资产打印并 return 2，:235 lrs 与 :238 batches 与手册表一致。

## 未完成项
- train.md 目录（§目录）只列到第 10 节，§11-§13 未进 TOC（既有状态，实现轮已登记未做）
- 无阻塞项需要修复轮；上述两条文档缺陷与 sample_scope_train_config 缺用例建议在收尾轮或 T3-doc-closeout 一并处理

## 遗留风险
- 手册两处非阻塞文档缺陷：(a) train.md:657 数据集目录写成 weed-and-crop-detection-v20v1iyolov8，实际资产与探针缺省路径是 weeds-and-crop-detection-v20v1iyolov8（t17_lr_sweep.cpp:204/209），13.8:781 处写法正确 ⇒ §13.3 单字符笔误；(b) t17_lr_sweep.cpp:9 头注与 :44 缺省都是 3 epoch，而 §13.3 表标注 96 样本 × 6 epoch（实测用 argv[3]=6 跑出）⇒ 按缺省复跑得不到同一张表，建议在手册或探针头注写明 argv[3]=6。
- sample_scope_train_config()（trainer.h:138-142）目前无任何调用点与用例断言（t17 直接用 kSampleScopeLr 常量），属导出但未被消费/未取证的新 API；建议后续加一条「缺省学习率来源」断言，避免常量与函数两处漂移。
- assign_invoke_count 的「恰等于 step_sample 成功次数」这一注释契约依赖调用方不拷贝张量与不切 eval 模式：Trainer 与测试都满足（验证期改走 eval_loss->compute，trainer.cpp:888），但该约束只写在注释与手册里，代码层无守卫；若将来有人用临时 Tensor 或 eval 调 step_sample，assign 计数会静默偏小而不报错。
- GradPolicy::accumulate 依赖「优化器批末 zero_grad + 参数 grad 长度不符时按需补零」（optimizer.cpp:143-147、tensor.h:97-99），静态看成立；但 accumulate 与 TrainExecMode::pool 的组合仍无用例（实现轮已登记），B 代理的回归不应把它当作已覆盖。
- B 代理需独立复跑的锚定项：test_train_loss_bridge 7 用例（资产缺失时 main 返回 77 → CTest Skipped，tests/ai/neural_network/CMakeLists.txt:3285/3288 已配 SKIP_RETURN_CODE）、test_v3_trainer 的 single_forward_per_sample 与 param_grad_parity_vs_v1_by_batch_size、test_train_session（缺省 clear 位级对拍应不受影响）。

## 下一步建议
交 B 代理做动态验收：ctest -R "^(test_v3_trainer|test_train_loss_bridge|test_train_session|test_train_plan|test_yolov8_loss)$" 应 5/5 Passed；重点复核 test_train_loss_bridge 的 7 用例读数（synth nb=3 的 loss/dPred/param_grad bit-diff=0、assign 3/3、pg_accum 3/3）与 F4 的 forward 次数 4/4、BN running_update_count 4/4。静态侧无需返工。
