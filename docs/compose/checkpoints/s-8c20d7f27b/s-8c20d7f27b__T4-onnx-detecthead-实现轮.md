# T4-onnx-detecthead-实现轮

生成时间：2026-12-12T07:52:18.557Z
> 会话：s-8c20d7f27b

## 本轮目标
把 detect_head 从 com.mylib.v3 自定义域导出改为 opset 13 标准域子图，导出图自定义域计数归零，并用「导出→lower_onnx_file→compile→bind_frontend_weights→前向」对拍原 plan 完整张量 max_abs。

## 变更文件
- src/AI/neural_network/v3/frontend/onnx/export_ir.cpp — 新增 detect_head 标准域分解（逐尺度 cls/reg 分支：depth=1 单层 1x1 Conv+conv bias；depth=3 CBS(3x3,pad1)->CBS(3x3)->Conv1x1；逐尺度展平 Reshape [0,4*reg_max,-1]/[0,nc,-1]；跨尺度 Concat(axis=2)；单份 DFL：Reshape[0,4,reg_max,-1]->Transpose[0,2,1,3]->Softmax(axis=1)->Conv(1x1, 权重 arange(reg_max), 无 bias)->Reshape[0,4,-1]；cls Concat+Sigmoid；出口 Concat([dbox,cls],axis=1)）。权重槽按 CompositeOperator::parameters() 递归序（scale-major、每尺度先 cls 再 reg）逐槽取，元素数不符即 V3C1032。删除自定义域发射分支与 custom_op_type/is_custom_op；unsupported 报文更新。新增 add_int64_initializer 与 emit_std_conv_bias 两个辅助；include graph_ir.h 复用 detect_*_flat_shape / dfl_reshape_* / dfl_anchor（与 matcher 同源）。
- include/AI/neural_network/v3/frontend/onnx/export_ir.h — 头注释把 detect_head 从「自定义 domain 节点」改为标准产出，并写清 block_order 边界；OnnxExportReport 的 initializers/elements/custom_nodes 口径注释更新（elements 只算 float 载荷）。
- tests/ai/neural_network/v3/test_onnx_roundtrip.cpp — 新增 make_detect_head_ir（三尺度 CBS 特征图链 + 单 detect_head 节点）与 expect_detect_head_standard（三路 custom 统计 + 算子集合 + 导出节点数 + 回吸节点数 + ir_hash/plan_hash + max_abs），新增 RuntripFacts::export_nodes/export_init；新增用例 detect_head_standard_decomposition_parity_depth1 / _depth3。
- tests/ai/neural_network/v3/test_onnx_export_multitask.cpp — 更新既有导出形态断言：office 与合成 multitask 的 custom_nodes/custom 改 0、has_custom_opset 改 false、initializer/elements 期望值按 4 条整型形状常量 + 1 条 DFL anchor 修正、inspect_export 增加 init_int64 分类（整型形状常量不算 dtype 违规、不进 elements）、删除已不存在的 head_spec_json/mylib_op_key 属性断言、custom_ir_nodes 改为恒 0。
- docs/开发手册/ai/neural_network/v3/frontend_onnx.md — §6.1/§7/§8/§9/§11 全面更新：导出支持面一节新增「自定义域计数已归零」与三路取证口径，§11.1 重写 detect_head 分解结构/权重槽序/三条边界（同源判据、block_order、解码段吸收），round-trip 实测数值与外部脚本残留说明。
- docs/开发手册/ai/neural_network/v3/acceptance.md — §4 单 ONNX 数字表按 T4-B2 实测更新（281 节点 / 361 init / 3,173,096 elements / 0 自定义域；合成 26 节点 / 27 init / 3,990 元素 / 22,374 B），§7 残留 1 标记关闭。
- docs/开发手册/ai/neural_network/v3/multitask.md、compile.md — 图形态/无 task 声明/已知缺口/双任务表与 V3C1030 行去掉「自定义域导出」说法，改为标准域分解 + 0 自定义域。

## 关键决策
- detect_head 的标准域形态取「闭合出口 Concat(dbox, cls)」而不是 raw 拼接：只有前者能被既有 matcher::recognize_detect_head 回吸（注册表 onnx_detect_head 规则即此形态），也才能满足本题「导出→lower_onnx_file→compile→前向」的强制路径。
- 形状常量与 DFL anchor 不复写，直接 include graph_ir.h 复用 detect_reg_flat_shape / detect_cls_flat_shape / dfl_reshape_in_shape / dfl_reshape_out_shape / dfl_anchor —— 与 matcher 判据同源，避免导出/识别各写一套。
- weight 槽缺失/元素数不符一律 V3C1032 确定性拒绝，不静默补零或截断（沿用 c2f/sppf 的既有纪律）。
- block_order=reg_first 选择确定性拒绝而非静默忽略，也不新增自定义域例外。
- OnnxExportReport::elements 只统计 float 载荷（权重 + Resize scales + DFL anchor），整型形状常量只进 initializers。
- detect_head 用例的特征图走标准 CBS 三连：裸 Conv 顶层会被前端按「不属于任何已登记形态」拒绝，这是识别侧既有支持面，不是本轮改动。

## 验证方式与结果
构建：cmake --build build --config Release --target test_onnx_roundtrip test_onnx_export_multitask test_v3_acceptance test_op_parity_fusion（全绿，无新增警告；只有本仓库既有的 C4530/C4244 模板告警）。运行：test_onnx_roundtrip PASSED 10/10，新增两条 detect_head 用例读数 [t4b2-dh-d1] export nodes=33 custom=0 init=35 elems=2392 | parsed_nodes=33 parsed_custom=0 custom_opset=0；forward len1=6720 len2=6720 max_abs=0；ir_nodes=10->10 ir_hash_eq=1 plan_hash_eq=1（ir_hash b5b74778f67b5949 / plan_hash d4aae6f65f7bfbb0 两侧相同）。[t4b2-dh-d3] export nodes=81 custom=0 init=107 elems=25576；max_abs=0；ir_hash 300a14f6c7e8e53d / plan_hash 0deb11e0f621d42b 两侧相同。test_onnx_export_multitask PASSED 3/3：office 真实资产 onnx_nodes=281 custom=0 init=361 elems=3173096 outputs=1 ir_hash=ae23ba85600eea4a，plan_hash=bb0067336ec62d80（与手册记录的分解前口径逐字相同）；合成 multitask onnx_nodes=26 custom=0 init=27 elems=3990，两次导出字节一致 22,374 B。test_v3_acceptance ALL PASSED failures=0（office_plan_hash 实测 f8efbc7059e7284a == 台账、ir_hash=ae23ba85600eea4a）；test_op_parity_fusion PASSED 7/7 rows=9 cases=15 failed=0。

## 未完成项
- block_order=reg_first 形态不可导出（标准出口固定 [dbox, cls]、识别侧不写该键）；已按纪律改为 V3C1032 确定性拒绝并在手册 §11.1 写明理由与最小替代方案，未加自定义域例外。
- detect_head 的尺度数：导出按 IR 发射任意尺度数，但识别侧只接受 3 尺度（matcher 硬判据）⇒ 库内可回吸的导出件为三尺度；已在手册 §11.1 写明，未改识别侧。
- t12_v3_logs/external_parse_check.py（外部非门禁脚本）仍按旧口径断言自定义域与 DetectHead 属性，本轮未改脚本；已在手册 §11.3 登记为证据残留并给出改法。
- 导出件与算子前向不是逐元素同值路径（导出是闭合形态：cls 已 Sigmoid、box 已 DFL 解码；IR 节点语义是未解码 raw 拼接）。数值对拍口径 = 同一份权重经导出件重导入后仍是同一复合算子（ir_hash/plan_hash 逐字相同 + max_abs=0），已在手册 §11.1 第 3 条如实写明，未把「闭合子图 == raw 输出」当作等价宣称。

## 遗留风险
- 既有断言改动需在质量轮复核等价性：office 资产 plan_hash=bb0067336ec62d80、ir_hash=ae23ba85600eea4a 与 test_v3_acceptance 台账 f8efbc7059e7284a 均未变（导出形态变化不触及 IR/compile），可作等价证据；但 test_onnx_export_multitask 里 initializer/elements 的期望值现在是「weights + 4 + 1」与「weights + 16」，若将来 detect_head 增减常量需同步。
- 图里出现 4 条 int64 initializer 后，任何新的「所有 initializer 必须 f32」类断言都会误报（本轮已改 inspect_export 分类，其它脚本/用例若有同款断言需同改）。
- detect_head 的闭合出口意味着导出件被外部 ONNX Runtime 加载时是已解码 output0；下游若按「raw 拼接」消费导出件会语义不符——这是既有注册表规则口径，非本轮引入，但对外交付说明需与手册 §11.1 第 3 条一致。
- 识别侧只接 3 尺度，导致「导出能写、库内读不回」的四尺度情形存在（当前注册表本来也拒绝四尺度 detect），已在手册登记。

## 下一步建议
质量轮独立复跑 test_onnx_roundtrip / test_onnx_export_multitask / test_v3_acceptance，并回读 export_ir.cpp 的 detect_head 块与 detect_head_operator.cpp setup/forward_multi 逐层核对（分支深度、通道、槽序、block_order 边界结论）；核对手册三份文档（frontend_onnx.md §6.1/§8/§9/§11、acceptance.md §4/§7、multitask.md、compile.md）与实测数字是否一致。
