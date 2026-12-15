# T2-loss-bridge-fix-修复轮

生成时间：2026-12-12T03:44:14.170Z
> 会话：s-8c20d7f27b

## 本轮目标
闭环质量轮 A/B 对 T2（LossBridge 验收测试与手册）提出的四项实测问题：参数梯度对拍可被空快照恒真、数据集缺失分支真空绿、手册 §12.7 的 dag_trainer 零 diff 表述失真、冲突诊断分支无用例；不改 v1 冻结代码、不处置 dag_trainer 三例基线红。

## 变更文件
- tests/ai/neural_network/v3/test_train_loss_bridge.cpp — P2-1：accum_param_grads 改为返回本次累加样本数（std::size_t）+ tag 参数，空快照/项数不符/名字不符/尺寸不符四处由静默 return|continue 改为 DEBUG_EXPECT_TRUE 显式失败并打诊断行；用例 ② 新增 pgA_n/pgB_n 计数，断言 == nb（3）且 pgA/pgB 非空；用例 ③ 对 sesA/sesB 两个 param_grad_snapshot 加非空断言后再 grad_bits_diff。
- tests/ai/neural_network/v3/test_train_loss_bridge.cpp — P2-2：真实 det 标注用例的资产缺失分支由 DEBUG_EXPECT_TRUE(true); return; 改为 SKIP 语义：DetectDataset 建不出来时先判 test_assets::exists（资产缺失 ⇒ 打印 [SKIP] 不执行断言直接 return；资产在却建不出来 ⇒ DEBUG_EXPECT_TRUE(ds.ok()) 判失败）；新增 #include "../asset_skip.h" 与 dataset_path_ref()；main 改为先看 run_all_tests 的 rc，再按 test_assets::missing_assets_exit_code 返回 77/1（照抄 test_executor_parity.cpp / test_yolov8_config.cpp 的既有约定）。
- tests/ai/neural_network/CMakeLists.txt — 为上面这条跳过语义补一行既有机制的登记：set_tests_properties(test_train_loss_bridge ... SKIP_RETURN_CODE 77)（并加两行说明注释）。这是四项修复清单之外的最小必要配套（1 行属性改动，纯追加，无其它改动），没有它 77 会被 CTest 记 Failed 而非 Skipped。
- tests/ai/neural_network/v3/test_train_loss_bridge.cpp — 建议 2：新增用例 ⑥ conflict_diagnostics_keep_forced_semantics：配置写 assigner_type=task_aligned 与 denom_scope=sample，断言桥不报错（valid() 真、error() 空）、config_notes() 两条冲突诊断各命中一次、derived_params() 落给 v1 setup 的与 v1 实例读回的仍是 denom_scope=batch / assigner_type=cqglw_taa。
- tests/ai/neural_network/v3/test_train_loss_bridge.cpp — 顺手补齐：用例 ③ 标题由「真实 det 图」改为「真实 det 标注（合成输入 / 合成 det 头）」，文件头用例清单同步（含 ⑥ 与 ③ 的新口径）；只改标题与描述文字，不动断言。
- docs/开发手册/ai/neural_network/v3/train.md — P3-1：§12.7 末行改成本谱系可核验表述（本谱系未改动 training/dag_trainer.*；该文件工作区既有未提交改动 per_sample_dump 观测开关属其他并行工作，两遍协议区未被触碰；其余 v1 文件本谱系同样未改动）；§12.8 增补 SKIP 语义段（缺失 ⇒ 77 ⇒ CTest 记 Skipped，MYLIB_REQUIRE_ASSETS 置位改 Failed，口径同 asset_skip.h）、用例 ② 行补「累加次数 3/3 与非空自证、尺寸/名字不符改判失败」、用例 ③ 行改归属为「真实 det 标注（输入与 det 头权重均为合成）」并补快照非空、新增用例 ⑥ 行；读数（loss=33.7867、assign 3/3、params=4、max_abs/max_rel=0 等）一字未改，只改归属与覆盖面描述。

## 关键决策
- P2-1 采取「累加函数返回样本数 + 调用方断言 == nb + 三处快照非空」三重自证，而不是只加一条 pg_bits==0 的附加断言：这样即便某天快照整体退化成空，也会先在累加阶段命中 DEBUG_EXPECT_TRUE 报失败，而不会让 grad_bits_diff 的空对空恒 0 掩盖它。
- P2-2 照抄仓内既有跳过约定（asset_skip.h + CTest SKIP_RETURN_CODE 77 + main 里 rc!=0 先返回），不新造宏；同时把「资产在却建不出来」单列为失败分支，避免把真失败伪装成跳过。
- 用例 ③ 的资产探测用 test_assets::exists(locate_dataset()) 而不是新加路径常量：locate_dataset 的多候选解析（cwd 相对 + SOURCE_DIR 兜底）是既有事实源，重复一份路径字面量会造第二个事实源。
- 为让 77 在 CTest 侧记 Skipped，必须在目标属性上登记 SKIP_RETURN_CODE 77；这条改动超出四项清单给定的 4 个文件，但它是 P2-2 指定机制（CTest SKIP_RETURN_CODE）不可分割的一半，按最小改动面落地（既有 set_tests_properties 行尾追加一个属性 + 2 行注释），特此在结论里标注供上级复核。
- 实测数据集缺失分支时临时把资产 ndjson 改名（不放宽任何人权限、不改资产内容），try/finally 保证还原，并以 SHA256 比对确认资产字节未变。

## 验证方式与结果
构建：cmake --build build --config Release --target test_train_loss_bridge ⇒ 成功（仅既有 C4530/LNK4075 警告，无 error；产物 build/tests/Release/neural_network/test_train_loss_bridge.exe）。\nCTest 单目标：ctest --test-dir build -C Release -R "^test_train_loss_bridge$" --output-on-failure ⇒ 1/1 Passed 0.24s；exe 直跑打印 [==========] 6 tests ran / [  PASSED  ] 6（5 → 6，新增用例 ⑥）。\n参数梯度自证（exe 真实打印行）：[bridge] synth nb=3 loss bit-diff=0 dPred bit-diff=0 batch_wsum_sum=6 (bit-diff=0) batch_num_pos_sum=6 (bit-diff=0) assign=3/3 param_grad bit-diff=0 params=4 pg_accum=3/3 (期望各 3) total_loss=115.261。\n冲突诊断（exe 真实打印行）：[bridge] conflict note: 配置的 assigner_type 为 task_aligned，桥按 v1 语义基线强制改写为 cqglw_taa / [bridge] conflict note: 配置的 denom_scope 为 sample，桥按两遍协议强制改写为 batch / [bridge] conflict 配置 ... ⇒ 读回 denom_scope=batch assigner_type=cqglw_taa notes=2 valid=1。\n数据集缺失分支（临时把 assets ndjson 改名后跑 exe，跑完立即还原）：[SKIP] 真实 det 标注不存在：examples/model/res/datasets/weeds-and-crop-detection-v20v1iyolov8.ndjson（该文件未入库，需要时从备份/训练产物放入） + [SKIP] 本用例的断言未执行（真实模型资产缺失，不是通过、也不是失败） + [exe exit=77]；同条件下 ctest ⇒ ***Skipped 0.13 sec（证明 SKIP_RETURN_CODE 77 生效，不是 Failed）。资产还原后 SHA256 与 size 与改名前完全一致（F1FC1197...785F52 / 1303255）。\n回归（锚定正则）：ctest --test-dir build -C Release -R "^(test_train_session|test_train_plan|test_yolov8_loss|test_train_loss_bridge)$" --output-on-failure ⇒ 4/4 Passed（test_yolov8_loss 1.16s、test_train_plan 0.12s、test_train_session 0.14s、test_train_loss_bridge 0.25s）。\n冻结路径零改动自证：git diff --numstat 在改动前后完全一致 —— 改前 {7 1 include/AI/neural_network/training/dag_trainer.h; 29 22 src/AI/neural_network/training/dag_trainer.cpp}，改后完全相同；loss/ versioning/ data/ 两侧均无条目，冻结路径下也无新增未跟踪文件。\n注释 token：test_train_loss_bridge.cpp / loss_bridge.cpp / loss_bridge.h 三个改动文件里，注释行对 ** 与反引号的扫描命中 0；emoji 扫描无代理对/表情码点（仅沿用该文件既有的 ── 分隔线风格）。CMakeLists.txt 的 22 处命中全部是既有行（618-623、753、1269、2523 等），我新增的 3 行（说明 2 行 + 属性 1 行）0 命中。\n未修 dag_trainer 三例红：tail_parameterless_op_updates_upstream_params / export_onnx_embeds_config_and_parent_edges / run_injects_assigner_only_when_explicit 一未触碰测试期望、二未改任何生产代码、三未 git stash/checkout；本轮改动面里没有这三例的成因文件（我只动 tests/v3 的 loss bridge 用例、tests CMake 的一行属性登记与 v3/train.md）。

## 未完成项
（无）

## 遗留风险
- tests/ai/neural_network/CMakeLists.txt 的 SKIP_RETURN_CODE 77 登记超出了「只改 4 个路径」的字面范围（虽属 P2-2 机制的必要配套）。若上级裁定严格禁止，只需删掉该属性即可回到「只改测试文件」，但届时时资产缺失环境下 CTest 会把 77 记成 Failed。
- 用例 ③ 现按 test_executor_parity 的既有先例把资产缺失判定放在 main（进程级）：若将来只 --debug_filter 选跑合成用例而资产缺失，整个进程仍会被记 Skipped。这是仓内既有约定的一致行为，不是本轮新引入的口径。
- 本谱系仍未处置 dag_trainer 三例基线红（其中两例与环境 TMP/TEMP 有关）；本轮证据只覆盖 T2 的 6 个用例与锚定回归的 4 个目标。
- docs 与 tests/ai/neural_network/CMakeLists.txt 是累计脏文件（本轮前后都在 M 状态），其 git diff 行数包含前序轮次改动，不能按单文件 diff 行数反推本轮改动量。

## 下一步建议
上级复核两处需表态的点：① tests/ai/neural_network/CMakeLists.txt 的 SKIP_RETURN_CODE 77 一行（清单外最小配套）是否保留；② 用例 ③ 的跳过判定放在 main（进程级，照 test_executor_parity 先例）是否符合预期。若无异议，T2 可进质量轮 B 复验：建议复验点 = 空快照自证是否真的会红（可临时把 param_grad_snapshot 的返回置空做反证）、资产缺失下 ctest 记 Skipped 而非 Passed/Failed、§12.7 表述与 git diff 事实一致。
