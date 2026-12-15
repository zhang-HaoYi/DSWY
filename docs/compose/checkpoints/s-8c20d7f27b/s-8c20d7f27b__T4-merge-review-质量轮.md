# T4-merge-review-质量轮

生成时间：2026-12-12T08:02:19.069Z
> 会话：s-8c20d7f27b

## 本轮目标
独立只读验收 T4：c2f/sppf/detect_head 标准 ONNX 导出（无自定义域）与 v3 lower_onnx_file→compile→bind_frontend_weights 闭环、plan_hash 未漂移、reg_first 拒绝、断言未放松、回归与禁区。

## 变更文件
- build\t4q_roundtrip.log、build\t4q_export_multitask.log、build\t4q_plan_repro.log、build\t4q_acceptance.log、build\t4q_ctest.log、build\t4q_testdiff.log（仅构建/运行证据，未改源码/测试/CMake/手册）

## 关键决策
- 结论=通过：六项核心目标均有独立实跑证据；下列为非阻断注记
- custom=0 的打印值来自 OnnxExportReport.custom_nodes（export_ir.cpp:628/1591，custom_count 从不递增=死常量）；但测试另有 parsed_custom（逐节点 domain 非空）与 inspect_export（逐节点 domain==com.mylib.v3）真解析统计，均=0，独立证据成立
- max_abs 比较函数 compare_full_tensor 先比长度再逐元素；c2f/sppf/detect_head 三例均 max_abs=0 且断言 len1==len2；但只比较 out[0]，多输出用例（primitive multi 与 det+kpt 2 输出件）无前向对拍
- test_onnx_export_multitask 的 custom_ir_nodes() 恒返回 0，属硬编码预期；但 office/synthetic 同时用 f.custom（读回文件 domain==com.mylib.v3）断言 0，故不是纯常量自证
- 删除的 head_spec_json/mylib_op_key 属性断言已随自定义节点消失而失效；导出器源码无 head_spec_json 写入，head spec 唯一载体为 metadata mylib_tasks_json，测试逐键断言仍在
- block_order=reg_first 在 export_ir.cpp:1114-1121 返回 V3C1032 且无自定义域回退；手册 frontend_onnx.md:256 写明限制与最小替代方案
- src/parser/ 的 numstat 非空（4/0 json_value.cpp），但基线 10:16 已为 M、mtime 2026-11-22，非 T4 引入；compile.cpp mtime 2026-12-05 16:09:34 未变、numstat 38/1 为既有

## 验证方式与结果
构建 8 目标全绿。test_onnx_roundtrip 10/10：c2f-s nodes=28 custom/parsed/opset=0/0/false max_abs=0 len=512；c2f-p nodes=18 max_abs=0；sppf nodes=12 init=12 max_abs=0 len=2048；dh-d1 nodes=33 max_abs=0 len=6720；dh-d3 nodes=81 max_abs=0。test_onnx_export_multitask 3/3：office nodes=281 custom=0 init=361 elems=3173096 output 1x84x8400 ir_hash=ae23ba85600eea4a plan_hash=bb0067336ec62d80 bitmap=00d2fec441a14819；synthetic 26 nodes/27 init/3990 elems/2 outputs/22,374B 字节一致。test_plan_repro 4/4 dc1972e3b1876bbb。test_v3_acceptance --threads 4 ALL PASSED failures=0：f8efbc7059e7284a、rule=a2065fe544f6ef8f、bitmap=35fc1a0fc5b372a8、nodes=23、ir=ae23ba85600eea4a。ctest 锚定 6/6（acceptance 按 CMakeLists:2895-2912 设计不进 ctest），直接跑 acceptance 1/1。git diff --numstat src/parser/ = 4/0 json_value.cpp（基线既有，mtime 11-22）；compile.cpp mtime 未变。

## 未完成项
（无）

## 遗留风险
- 多输出训练产物（det+kpt 2 输出）只做导出/读回/元数据/确定性校验，未走 lower_onnx_file→compile→bind_frontend_weights→逐输出前向；T4 的加载闭环证据仅覆盖单输出 c2f/sppf/detect_head
- OnnxExportReport.custom_nodes 恒 0（custom_count 从不递增），打印的 custom= 不构成独立统计；真实证据是测试的 parsed_custom/inspect_export 解析腿
- src/parser/json_value.cpp 的 4 行未提交浮点精度改动属基线既有，字面禁区检查非空；若父会话按绝对空值验收需先剥离该历史改动

## 下一步建议
父会话据此决定 T4 合并；建议后续补多输出导出件的前向/加载对拍，并把 OnnxExportReport.custom_nodes 改为真实计数（当前恒 0 死常量）。
