# T2-loss-bridge-实现轮

生成时间：2026-12-12T03:16:56.351Z
> 会话：s-8c20d7f27b

## 本轮目标
新增 v3 训练侧 v1 语义桥 train::LossBridge：经 LossRegistry::create("yolov8") 复用 v1 Yolov8Loss（CIoU+BCE+DFL）+ CQGLW-TAA + denom_scope=batch 两遍协议，产 dPred 喂 run::TrainSession::inject_dpred 与 backward；配置键全部从同一份 NetworkConfig 派生；补 T1 质量轮硬要求的 inject_dpred 尺寸校验与超/欠尺寸用例；同轮写手册 §12。

## 变更文件
- include/AI/neural_network/v3/train/loss_bridge.h（新增，197 行）：LossBridgeConfig（det 输出 value 名/名义批大小/img_size/strides）、V3TR1015-1018 错误码常量、kBridgeAssignerType=cqglw_taa 与 kBridgeDenomScope=batch、LossBridge 声明（begin_batch/submit_sample/finish_pass1/pass2_gradient/end_batch + 派生口径与读数只读视图）；头注写清职责边界、两遍协议节拍出处、1/nb 口径出处、A/C 两段各前向一次的理由、样本缓冲所有权与键匹配理由
- src/AI/neural_network/v3/train/loss_bridge.cpp（新增，约 430 行）：detect_head 优先的布局派生（num_classes/reg_max/block_order/scale_sizes，缺键回退 loss.params，scale_sizes 缺键按 img_size 与 strides 派生）、setup 参数表以 NetworkConfig.loss.params 为底只补布局键与两个强制口径键、注册表建损失并 dynamic_cast 到 Yolov8Loss、两遍协议实现（begin_batch_denoms / compute / set_batch_denom_ready / gradient）、clean_grad_slot 与 v1 taa_clean_grad_slot 逐语句同款（非有限值置 0，nb>1 乘 1/nb）、样本 pred/target 深拷贝持有
- tests/ai/neural_network/v3/test_train_loss_bridge.cpp（新增，约 830 行）：5 个 debug::test 用例（config_keys_from_same_source / synthetic_batch_bitwise_parity / real_det_sample_parity / inject_dpred_size_guard / protocol_state_and_error_codes）；参照侧手写 v1 节拍与手写参数表，不复用桥代码路径；数据集路径的运行期解析 locate_dataset（规避 MSVC 命令行非 ASCII 编码破坏 SOURCE_DIR）
- src/AI/neural_network/CMakeLists.txt（末尾纯追加 4 行）：AI_NN_V3_TRAIN_SOURCES 加 v3/train/loss_bridge.cpp，无删除行
- tests/ai/neural_network/CMakeLists.txt（末尾纯追加 25 行）：test_train_loss_bridge 目标 + SOURCE_DIR 定义 + WHOLE_ARCHIVE rhi 链接 + add_test + TIMEOUT 300
- src/AI/neural_network/v3/run/train_session.cpp（T1 质量轮遗留项，最小校验补充）：inject_dpred 增「静态梯度槽注入尺寸必须等于槽容量」校验，超/欠尺寸同码 V3TR1014；动态轴槽口径不变
- include/AI/neural_network/v3/run/train_session.h（注释同步）：V3TR1014 行改为含静态槽尺寸不符（超/欠同码）
- docs/开发手册/ai/neural_network/v3/train.md（末尾追加 §12，约 117 行 + §11.4 的 V3TR1014 行同步）：职责边界表、两遍协议节拍表、批均值化口径、配置键来源表、与 TrainSession 的 A/B/C 段配合、错误码表、不得自造 loss/分配器的结构性保证表、取证表（含实测读数）

## 关键决策
- 损失实例只经 LossRegistry::create(net.loss.type) 取得，dynamic_cast 到 v1 Yolov8Loss 失败即 V3TR1015：非 v1 损失没有两遍协议的非虚接口（begin_batch_denoms/set_batch_denom_ready），结构性拒绝比运行期猜更好
- setup 参数表以 NetworkConfig.loss.params 为底，只补 detect_head 派生的布局键与 denom_scope=batch、assigner_type=cqglw_taa 两个强制口径键；三个权重缺键时不复制 v1 常量、留给 v1 成员缺省，避免双份事实源（权重冲突由 v1 侧单一权威决定）
- detect_head 是布局权威：num_classes/reg_max/block_order 优先取算子参数，缺键才回退 loss.params；scale_sizes 缺键时按 img_size 与 strides 派生，与 v1 的自动推断同源（同样的 img/stride 三档网格）
- assigner_type/denom_scope 与配置冲突时只记诊断（config_notes）不报错也不改写调用方配置：v1 预设 JSON 里 denom_scope 仍是 sample（单遍口径遗留值），报错会让默认预设直接不可用；分配语义实际仍由桥强制口径决定并由读回断言钉住
- 样本 pred/target 由桥深拷贝持有：v1 多槽按数据指针+元素数匹配键，若沿用调用方张量，TrainSession 每次前向重建值槽会复用地址，不同样本键会相撞；桥持有独立缓冲后键唯一且跨两遍稳定
- 两遍协议与 TrainSession 的节拍组合为 A 段逐样本前向+pass1、B 段收尾、C 段逐样本重新前向+inject+backward：pass2 的批分母要等全批 pass1 集齐，而 TrainSession 一次 forward 只配一次 backward，无法在同一次前向里同时满足；重新前向是确定性复算，代价是前向算两次（T3 批量栈化后再优化）
- 错误码分工：桥自身违例用 V3TR1015-1018；损失自身 compute/gradient 失败原样透传 v1 错误码与消息（与 v1 DAGTrainer 处理一致），不把 v1 失败原因压成桥的编号
- inject_dpred 尺寸校验只对静态轴槽生效（要求精确等于槽容量）：动态轴槽首次写入按需分配、容量随用量增长，若一并要求等长会把动态槽路径打死；两分支各有用例覆盖

## 验证方式与结果
真实命令与真实读数（本机 2026-12-12 10:50-11:20）：
1) 构建（单目标串行，每步先 Get-Process msbuild,cl,link,cmake 确认清空；期间等待他人构建 3 次）：
   - cmake --build build --config Release --target mylib_ai_neural_network_v3_train → 成功，loss_bridge.cpp 编入 mylib_ai_neural_network_v3_train.lib（首次失败于头文件 loss::LossBase/LossBase 命名空间限定，修正后通过）
   - cmake --build build --config Release --target test_train_loss_bridge → 成功，build/tests/Release/neural_network/test_train_loss_bridge.exe
   - cmake --build build --config Release --target test_train_session / test_train_plan / test_dag_trainer / test_yolov8_loss → 均成功
2) 新用例：直接跑 test_train_loss_bridge.exe → [==========] 5 tests ran / [ PASSED ] 5 / exit 0。用例内真实读数：
   - config_keys_from_same_source：[bridge] nc=4 reg_max=16 block_order=cls_first scale_sizes=4x4,2x2,1x1 denom_scope=batch assigner_type=cqglw_taa pred_size=1428 weights=7.5/0.5/1.5（派生表逐键等于手写表，无 config_notes）
   - synthetic_batch_bitwise_parity（nb=3 合成小图）：loss bit-diff=0、dPred bit-diff=0、batch_wsum_sum=6（与参照侧 bit-diff=0）、batch_num_pos_sum=6（bit-diff=0）、assign=3/3（每样本恰 1 次，pass2 后计数不变）、经 TrainSession::backward 的参数梯度 bit-diff=0（params=4）、total_loss=115.261
   - real_det_sample_parity（真实 det 图 examples/model/res/datasets/weeds-and-crop-detection-v20v1iyolov8.ndjson 第 0 张，3 框）：loss=33.7867、loss bit-diff=0、dPred bit-diff=0、max_abs=0、max_rel=0、batch_wsum_sum=3、batch_num_pos_sum=3、assign=1、参数梯度 bit-diff=0
   - inject_dpred_size_guard：[bridge] 欠尺寸注入 ⇒ V3TR1014 dPred 尺寸与梯度槽容量不符: v_det 期望 1428 实际 1427；[bridge] 超尺寸注入 ⇒ V3TR1014 ... 期望 1428 实际 1429；正确尺寸接受
   - protocol_state_and_error_codes：未开批就提交 / pass1 未收尾就取梯度 / 重复取同一样本梯度 / 样本梯度未取完就关批 ⇒ V3TR1017；pred 尺寸不符（1407 vs 1428）与 target 非 [N,5] ⇒ V3TR1018；损失类型为空与 mse ⇒ V3TR1015；det value 名为空 ⇒ V3TR1016
3) CTest 注册与回归：ctest --test-dir build -C Release -R "^(test_train_loss_bridge|test_train_session|test_train_plan|test_yolov8_loss)$" → 4/4 Passed（#67 test_yolov8_loss 1.60s、#179 test_train_plan 0.15s、#196 test_train_session 0.17s、#197 test_train_loss_bridge 0.42s），0 failed，总 2.33s。test_train_loss_bridge 由 ctest -N 确认为 #197 已注册。
4) test_dag_trainer：ctest 默认环境 8 passed / 3 failed（scoped_temp_dir 守卫在 621/907 行 + loss_y==loss_z 在 806 行）；把 TMP/TEMP 指向 workdir 的 build/tmp_probe 后 10 passed / 1 failed（仅 run_injects_assigner_only_when_explicit，读数 X(task_aligned)=26.0384 Z(cqglw)=26.7288 Y=25.986）⇒ 3 项中 2 项确证为环境（TEMP 重定向）问题，余 1 项判定为基线既有；该目标 DEPENDS 只有 ai_neural_network/debug_test/parser（不链 v3 train 库），test_dag_trainer.cpp mtime 2026-10-18 且 git diff 空。
5) v1 冻结零改动取证：对 dag_trainer.cpp/.h、yolov8_loss.h/.cpp、checkpoint_io.cpp/.h、detect_dataset.cpp/.h 的 git diff 拼串 SHA256 = 08CB3AC25A5018073DD6FA3B027CD8D980AE2FD884970CE3AC49B7EAFCBA871B，与本轮开工前（10:51）记录逐字节相同；其中 dag_trainer.cpp 的 29/22 为本轮之前基线既有的 C11 可视化解耦改动（diff 内容为 per_sample_dump 开关），非本轮所为。
6) 禁区与追加口径：src/AI/neural_network/CMakeLists.txt numstat 15/0（删除行 0，纯追加）；tests/ai/neural_network/CMakeLists.txt numstat 367/129，其中 125 条非空删除行 100% 在同 diff 内重新加回（missing_in_add=0，属基线块重排），本轮只在文件末尾追加 25 行；顶层 CMakeLists.txt mtime 2026-11-28（早于本会话，未触碰）、cmake/ 无本轮条目。
7) 注释 token 自查：三个新文件反引号 0、代码围栏 0、emoji 0、注释内 ** 0（唯一 ** 为 main 的 char** argv 指针声明，属代码非注释）；注释内 ⇒ 等符号 0（⇒ 仅出现在 std::cout 字符串字面量，与 T1 既有用例同款，规范只约束注释内容）；throw 0 命中，全部走 mylib::result。
8) 手册同步：docs/开发手册/ai/neural_network/v3/train.md 末尾追加 §12（12.1 职责边界 / 12.2 两遍协议节拍 / 12.3 批均值化口径 / 12.4 配置键来源 / 12.5 与 TrainSession 的 A-B-C 段配合 / 12.6 错误码 / 12.7 不得自造 loss 分配器的结构性保证 / 12.8 取证含实测读数），并把 §11.4 的 V3TR1014 行同步为含静态槽尺寸不符（超/欠同码）。

## 未完成项
- test_dag_trainer 仍有 1 项失败（run_injects_assigner_only_when_explicit，loss_y(25.986)!=loss_z(26.7288)）：判定为基线既有、非 T2 引入（目标不链 v3 train 库、测试文件 mtime 2026-10-18 且零 diff、v1 冻结路径 diff 哈希未变），但 T2 无权修改 v1 训练代码（C1），故未处置，交由质量轮/父会话裁定归属
- 真实 det 图只取了 1 个样本、未覆盖多批与多尺度真实几何；正样本数依赖随机权重解码（本机 batch_num_pos_sum=3 即每样本 3 个正锚）
- detect_head 的 num_classes="auto"（v1 预设写法）没有专门用例钉住 V3TR1016 分支；T3 构造 NetworkConfig 时必须先解析出 nc
- 两遍协议的前向双算成本未做性能测量（T2 不做性能门）

## 遗留风险
- test_dag_trainer 在本机不为绿：11 用例中 run_injects_assigner_only_when_explicit 失败（打印 [R2-C] run() 注入: X(task_aligned)=26.0384 Z(cqglw)=26.7288 Y(显式覆盖→cqglw)=25.986，断言 loss_y==loss_z 为 false），另 3 项 scoped_temp_dir 守卫失败在把 TMP/TEMP 指向工作区目录后自行消失（10/11）——判定为基线/环境既有问题，非 T2 引入：该目标 DEPENDS 仅 ai_neural_network/debug_test/parser（不链 v3 train 库），test_dag_trainer.cpp mtime 2026-10-18 且 git diff 为空，v1 冻结路径 diff 哈希与本轮开工前逐字节相同
- 真实 det 图用例只取 1 个样本（ndjson 第 0 张，3 框），且该样本的正样本数依赖随机权重的 DFL 解码；位级对拍虽为 0，但样本覆盖面窄，未做多样本/多批的真实几何取证
- 两遍协议下每个样本前向两次（A/C 段），真实网络上的性能成本未测；T3 若直接照搬会拿到约 2 倍前向开销，需要靠批量栈化或保留 pred 缓冲优化
- 真实数据集图片目录为空（examples/model/res/datasets/weeds-.../ 下 0 个文件），DetectDataset 走占位噪声生成输入图；target 来自真实标注不受影响，但输入图像是占位噪声，本用例不能当作真实图像前向的取证
- 桥的 num_classes 解析不接受 detect_head 的 "auto" 字符串：T3 必须先由数据集推断 nc 再构造 NetworkConfig，否则构造期 V3TR1016；这一点已在手册 §12.4 写明但未加用例钉住 auto 分支
- 工作区仍有 500+ 条他人并行未提交改动（含 v3 run/ 下 executor/gpu_executor/processors 的 M 条目）；本轮只新增 3 文件 + 两处 CMake 纯追加 + train_session 一处最小校验 + 手册追加，未 git add/revert/checkout
- 并发构建风险实测存在：本机另一会话持续占用 build/（cmake/MSBuild/cl），本轮共等待 3 次、累计约 12 分钟后才拿到构建锁；后续轮次须继续先查 msbuild/cl/link/cmake 再构建

## 下一步建议
T3：按手册 §12.5 的 A/B/C 段节拍编排 Trainer（epoch/batch/LR/验证/检查点）：A 段逐样本 ses.forward 取 det 输出后 br.submit_sample，B 段 br.finish_pass1，C 段逐样本重新 forward → ses.inject_dpred(br.det_value(), br.last_dpred()) → ses.backward() 并按样本累加参数梯度（dPred 已含 1/nb），然后用 parameters()/param_grad_snapshot() 接 training::Optimizer/LRScheduler；NetworkConfig 的 nc 需先由数据集解析（桥不接受 auto）。质量轮建议：① 独立复跑 test_train_loss_bridge 并核对 max_abs=0/max_rel=0 与 assign=3/3 读数；② 判定 test_dag_trainer 的 run_injects_assigner_only_when_explicit 归属（基线既有还是他人并行改动引入）；③ 真实 det 图扩到多样本/多批取证；④ 复核手册 §12.4 的键名与 yolov8_loss.cpp 实际读取者逐字一致。
