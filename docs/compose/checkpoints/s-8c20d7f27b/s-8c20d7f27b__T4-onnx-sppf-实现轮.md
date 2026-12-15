# T4-onnx-sppf-实现轮

生成时间：2026-12-12T07:28:27.808Z
> 会话：s-8c20d7f27b

## 本轮目标
把 sppf 导出成标准域子图（照 c2f 成功套路），detect_head 不动；补 roundtrip 对拍用例与手册 sppf 表述。

## 变更文件
- src/AI/neural_network/v3/frontend/onnx/export_ir.cpp — 新增 sppf 标准域分解分支（:935 起）：cv1 CBS（Conv 1x1→BN→Sigmoid·Mul）→ 三个同参 MaxPool(kernel_size, strides=1, pads=kernel_size/2, ceil_mode=0) 串行 → Concat(axis=1, [x0,x1,x2,x3]) → cv2 CBS（Conv 4×mid→out）；权重按 WeightBundle 8 参数（cv1 4 + cv2 4）+ 2 running 逐槽取；shape 推导段原样复用；custom_op_type 去掉 sppf（只剩 DetectHead）；emit_std_cbs 增尾参 with_act（默认 true，cv1_act=false 时只发 Conv/BN），文件头与 V3C1030 报文措辞同步。
- tests/ai/neural_network/v3/test_onnx_roundtrip.cpp — 新增 make_sppf_ir + DEBUG_TEST sppf_standard_decomposition_parity（导出→lower_onnx_file→compile→bind_frontend_weights→前向，完整张量 max_abs，断言 custom=0 / 标准算子集合 / 重导入回吸 1 节点 / ir_hash+plan_hash 相同）。
- tests/ai/neural_network/v3/test_onnx_export_multitask.cpp — 修正 T4-A 起就已过期的 office 断言：新增 custom_ir_nodes（只数 detect_head），office 用例改断言 custom_nodes==custom_ir_nodes、自定义域算子集合只含 DetectHead（显式断言 C2f/Sppf 不再出现）；合成用例同步。
- docs/开发手册/ai/neural_network/v3/frontend_onnx.md — sppf 相关表述改写：职责行、§6.1 单 ONNX 导出复合算子段、§8 测试索引（新增 sppf/c2f 分解用例行、office 行）、§9 office 取证（37→213 节点、custom=1）、§11 头信息/initializer、§11.1 重写为「c2f/sppf 标准分解 + detect_head 自定义域（待 T4-B2）」、§11.3 round-trip 补分解件闭环。
- include/AI/neural_network/v3/frontend/onnx/export_ir.h — 模块头口径：sppf 改为标准分解、detect_head 保留自定义域（待 T4-B2）。

## 关键决策
- MaxPool 的 same padding 用 ONNX 原生 pads=[k/2]×4 表达（不前置 Pad 节点）：SPPFOperator::setup 以 (kernel_size, stride=1, kernel_size/2) 构造三个 MaxPool，ONNX MaxPool 的 pads 越界位置按 -inf 参与比较，与该算子 forward「窗口内越界位置跳过」在 p<k 时逐位等价；stride=1 + same padding ⇒ 输出 H/W 不变。matcher 的 emit_sppf 也以 pads==k/2、strides==1、ceil_mode==0 为形态判据，故导出属性与算子构造被同一判据钉死。
- Concat 顺序与 forward 的 cat([x0,x1,x2,x3]) 逐位一致；matcher 要求 cat->input[0]=cv1 输出、input[1..3] 为串行 MaxPool 链，正好反证顺序。
- cv1_act=false 变体：算子 setup 根本不建 silu 子算子、BN 已折进 Conv 权重，源图是裸 Conv；导出只发 Conv+w/b（不发恒等 BN/SiLU），否则重导入会被识别成 cv1_act=true 而改 params/plan_hash。
- BN epsilon 复用既有 kCompositeBnEps=1e-5（SPPF 内部 BN 同为缺省不可注入），注释扩为 c2f/sppf 共用。
- emit_std_cbs 加尾参 with_act（默认 true）而非复制一份发射函数：c2f 调用点零改动，sppf 只在 cv1 传 cv1_act。

## 验证方式与结果
构建：cmake --build build --config Release --target test_onnx_roundtrip（绿）。实跑 build/tests/Release/neural_network/test_onnx_roundtrip.exe：8/8 PASSED；新增 [t4b1-sppf] export nodes=12 custom=0 init=12 elems=220 | parsed_nodes=12 parsed_custom=0 custom_opset=0；forward len1=2048 len2=2048 max_abs=0 ir_nodes=1->1 ir_hash_eq=1 plan_hash_eq=1；ir_hash=51aca011699ecee5、plan_hash=6d8e0000318d79d7 两侧相同。另建并跑 test_onnx_export_multitask（3/3 PASSED）：office 真实资产 IR 37 → ONNX 213 节点、custom=1（仅 DetectHead）、init=356 / elems=3,173,080（= 权重 3,173,072 + 2×Resize scales×4，说明 sppf 8 槽权重全部写出）、ir_hash=ae23ba85600eea4a 与 plan_hash=bb0067336ec62d80 均未变；合成 det+kpt 用例 21109 B 字节一致不变。

## 未完成项
- 本用例的 max_abs 对拍对象是「导出件被 matcher 回吸后的 sppf 算子」：数值等价靠 matcher 的严格属性判据（pads=k/2、strides=1、ceil=0、kernel 相等奇数、Concat axis=1、4 路串联、cv1/cv2 1x1、BN ε=1e-5）+ 权重整包回读共同保证；若要直接执行「未回吸的标准子图」再比数值，需要一条不经过 matcher 的图执行路径（本轮不存在，属工具缺口，不是 sppf 缺口）。
- test_onnx_export_multitask.cpp 的 office 断言在本轮之前（T4-A 之后）就已是红：当时 custom 只剩 sppf+detect，断言仍要求 10 个 C2f/Sppf/DetectHead。本轮按真实导出面修正为 detect-only，属必要一致性修正（非 detect_head 行为改动）。
- 手册里 T12 时代的历史节点数/自定义域数只做了「已作废」标注，未回填 44 节点的分解前明细（无价值）；§9 已写本轮实测 213/1。

## 遗留风险
- cv1_act=false 变体只做了结构实现（发裸 Conv），没有数值用例：plan1 的 cv1 BN 若被填成非恒等（fill_plan_weights 随机填），重导入侧 matcher 补的是恒等四元组，max_abs 必不为 0 —— 该形态只有「源模型 cv1 无激活、BN 已折」时才数值自洽，故不加数值断言（结构上仍可 round-trip 回单节点）。
- SPPF 的 k 为偶数时 (H+2*(k/2)-k)+1 = H+1，算子与导出件用同一公式，故一致；但 matcher 要求核为奇数，偶数 k 的导出件不会回吸（会按标准算子叶子走，可能被拒）——本轮未加显式拒绝，属既有 matcher 口径。

## 下一步建议
质量轮：独立复跑 test_onnx_roundtrip + test_onnx_export_multitask，重点核 (a) sppf 的 12 节点/12 initializer/220 元素与逐层 padding 是否与 SPPFOperator::setup 逐字对应，(b) 导出件里是否真的一个 com.mylib.v3 节点都没有，(c) 手册 §11.1 表述与 export_ir.cpp 行为一致，(d) 新增注释行无 **/反引号/emoji。之后 T4-B2 再处理 detect_head。
