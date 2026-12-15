# T2-loss-bridge-质量轮

生成时间：2026-12-12T03:38:27.325Z
> 会话：s-8c20d7f27b

## 本轮目标
T2 质量轮 A：静态语义验收（只读，不构建不跑测试，禁改文件）——核 11 项判定：防假绿、断言强度、C2 denom_scope 生效、×1/nb 口径对照、每样本恰一次 assign、inject_dpred 尺寸校验、配置键同源、throw、注释 token、手册 §12 逐字、真实 det 图覆盖边界

## 变更文件
- 判定1 防假绿 PASS：参照侧手写参数表 tests/ai/neural_network/v3/test_train_loss_bridge.cpp:107-125；参照实例仅经注册表建出 test_train_loss_bridge.cpp:128-135；手写清洗 ref_clean test:296-309；对拍回环 test:488-513 只调 v1 非虚接口（begin_batch_denoms/compute/set_batch_denom_ready/gradient），未调任何 LossBridge 成员
- 判定2 断言强度 大部分 PASS + 1 处非阻塞缺陷：loss/dPred 为长度+逐 float memcmp（test:517-524, 545-546）；参数梯度 grad_bits_diff 长度+名称+逐 float（test:270-279, 557, 661, 670）。缺陷 P2-1：accum_param_grads 尺寸不等时静默 return（test:282-293），且 pg_bits==0 在两个空快照上恒真——无 !pgA.empty() 或累加次数断言
- 判定3 C2 denom_scope=batch 真生效 PASS：桥写 params_["denom_scope"]=batch（src/AI/neural_network/v3/train/loss_bridge.cpp:182）→ v1 setup 白名单累积读入（src/AI/neural_network/loss/yolov8_loss.cpp:148-154）→ 读回覆盖内部默认 denom_scope_=(v=="batch")?"batch":"sample"（yolov8_loss.cpp:226-233）→ 消费点 compute 1112-1119 / gradient 1390-1397 经 batch_denom_active()（include/AI/neural_network/loss/yolov8_loss.h:407-408）；活值回读断言 test:432。v1 预设默认 sample（include/AI/neural_network/config/yolov8_presets.h:71）不被桥消费
- 判定4 ×1/nb 逐字对照 PASS：v1 dag_trainer.cpp:2305 inv_nb=1.0f/float(nb)、2352-2353 p3b_clean(gv→grad_all+s*total_per, total_per, inv_nb, nb>1)，p3b_clean = taa_clean_grad_slot 包装（dag_trainer.cpp:2268-2272, 377-390）；桥 loss_bridge.cpp:266 inv_nb_=1.0f/float(nb)、385 clean_grad_slot(gv, out, gv.size(), inv_nb_, batch_size_>1)。乘的都是值梯度(dPred)不是参数梯度，位置都在反向之前，判据都是 nb>1
- 判定5 每样本恰一次 assign PASS：计数只在 assigner_->assign 周围自增（yolov8_loss.cpp:841 compute、1337 gradient 缓存未命中兜底）；pass2 多槽命中不 assign（1325-1330）；桥 pass2 只调 gradient（loss_bridge.cpp:371），无二次 assign 路径；delta 在 finish_pass1 取（346）基线在 begin_batch 取（283）；test:526-527、554 钉 delta==nb 且 pass2 不增
- 判定6 inject_dpred 尺寸校验 PASS：src/AI/neural_network/v3/run/train_session.cpp:500-509 非动态槽 grad.size()!=count ⇒ kErrBadDpred=V3TR1014（include/AI/neural_network/v3/run/train_session.h:84）；纯前置早退，在 add_value_grad（510）之前，未改槽容量/写入；动态轴槽豁免；test:690-708 欠/超/精确三例。手册 §11.4（docs/开发手册/ai/neural_network/v3/train.md:398）已登记该口径
- 判定7 配置键名同源 PASS：setup 实读键 yolov8_loss.cpp:58-60(box/cls/dfl_weight)、72(cls_loss_on_negatives)、74/78/82/88(num_classes/reg_max/scale_sizes/block_order)、102(assigner_type)、148-154(5 个 loss 侧键含 denom_scope)；桥写 loss_bridge.cpp:178-183 + 透传 net.loss.params(177)。无 nc 别名（setup 只认 num_classes），scale_sizes 类型匹配 vector<pair<int,int>>，三权重/pos_cls_denom/neg_cls_denom/cls_loss_on_negatives 由 loss.params 原样透传未丢
- 判定8 throw PASS：三新文件 grep throw = 0 命中
- 判定9 注释 token PASS：** 仅 test:824 char** argv（指针代码，排除）；反引号 0、围栏 0、emoji 0（含 \p{So} 检查，命中仅为 ─ 制表符与 ① 序号，二者均为既有约定：tracked 源 yolov8_loss.cpp 含 2 处 ①、intraop_scheduler.cpp 含 19 处 ──）
- 判定10 手册 §12 PASS（1 处文档瑕疵）：节拍表/×1/nb 出处/§12.6 四个错误码字符串与代码逐字一致；§12.7「v1 零改动」末行却称 training/dag_trainer.* git diff 为空——实际工作区 dag_trainer.cpp 有 29+/22-（2706/2918/3264/3556 处 per_sample_dump=C11 可视落盘开关，与 T2 两遍协议区 2279-2450 无关）。CTest 注册已核实 tests/ai/neural_network/CMakeLists.txt:3269-3286
- 判定11 覆盖边界说明：test:570-671 的 target 来自 DetectDataset::create(...).get(0)（572-585，真实标注），但输入图是 make_input(7) 合成噪声（618）喂合成 2-dense IR（159-202）——只覆盖 target 侧，未覆盖真实图像前向/真实 det 头

## 关键决策
（无）

## 验证方式与结果
读过原文位置：全读 loss_bridge.h(198 行)、loss_bridge.cpp(427 行)、test_train_loss_bridge.cpp(827 行)；定向读 yolov8_loss.cpp:40-284,620-669,825-864,1295-1369；dag_trainer.cpp:2279-2358；train_session.cpp:455-514；train.md §12(423-540)；STANDARDS.md:114-213。判定依据：C2 链路由 setup 键表与读回行号可逐段追；×1/nb 两段代码并排可逐字比对；assign 计数自增点仅在 assigner_->assign 前后两处；注入校验为 add_value_grad 之前的纯早退。限制：train_session.cpp 在工作区为未跟踪文件（git status 显示 ??），无法用 git diff 做 hunk 级「只增校验」验证，已改为语义核对；未构建未跑测试（B 代理负责动态复跑）。总判定：通过，0 个阻塞问题，3 项非阻塞（P2-1 参数梯度累加静默跳过+空容器恒真；P2-2 数据集缺失时 DEBUG_EXPECT_TRUE(true) 真空绿，违反 STANDARDS §4.8 的 SKIP_RETURN_CODE 口径；P3-1 手册 §12.7「dag_trainer git diff 为空」与工作区实际不符，但该改动属 C11 per_sample_dump，非 T2 引入）

## 未完成项
- P2-1 非阻塞：tests/ai/neural_network/v3/test_train_loss_bridge.cpp:282-293 accum_param_grads 尺寸不等即静默 return/continue，且 test:557 与 670 的 pg_bits==0 在两个空快照上恒真——建议补 !pgA.empty() 与累加次数==nb 断言
- P2-2 非阻塞：test:574-577 数据集缺失分支 DEBUG_EXPECT_TRUE(true) 真空通过，未按 STANDARDS §4.8 用 CTest SKIP_RETURN_CODE 跳过
- P3-1 文档瑕疵：docs/开发手册/ai/neural_network/v3/train.md:523 末列「training/dag_trainer.* git diff 为空」与工作区不符（dag_trainer.cpp 29+/22-，per_sample_dump 改动，非 T2 引入）——建议改为限定「T2 未改动 dag_trainer 的两遍协议区」
- P3-2 覆盖边界（非缺陷）：真实 det 图门只覆盖 target 侧（test:618 输入为合成噪声），真实图像前向未覆盖；另 denom_scope/assigner_type 冲突诊断分支（loss_bridge.cpp:196-206）无测试用例
- 待 B 代理动态复跑确认：手册 §12.8 登记的实测读数（loss=33.7867、wsum=6、params=4、assign 3/3）与 5 个用例全绿

## 遗留风险
（无）

## 下一步建议
（未填写）
