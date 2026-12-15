# T4-onnx-a-dynamic-质量轮

生成时间：2026-12-12T07:12:39.685Z
> 会话：s-8c20d7f27b

## 本轮目标
在默认 %TEMP% 下独立取证：c2f 标准拆解导出/回读一致性、锚定 7 目标回归、plan_hash 复现、源码零改动。

## 变更文件
- build/：仅重编译并链接 7 个测试目标，未改源码/测试/CMake/手册
- src/parser/onnx_writer.cpp：未改动（LastWriteTime 2026-11-01 14:13:37）

## 关键决策
- 直跑 test_onnx_roundtrip.exe 取证 c2f 两用例外加 ctest 交叉验证，两条独立路径互相印证
- plan_hash 台账用 test_plan_repro 单目标复跑；test_ir_hash/test_cv_hash 本轮未在构建目标内（exe 缺失），不计入失败

## 验证方式与结果
直跑 exe：7/7 PASSED。c2f 两用例 custom=0、max_abs=0、ir_hash_eq=1、plan_hash_eq=1（shortcut 9566b3e485624913 / plain 717cfa7bf91e74e7）。ctest 锚定回归 100% tests passed, 0 failed out of 7。test_plan_repro 1/1 Passed。git status --porcelain 571 行（既有脏状态，本轮未新增）；onnx_writer.cpp 仍为旧时间戳。

## 未完成项
（无）

## 遗留风险
- 571 行未提交改动为历史遗留，非本轮引入，需在父会话确认基线归属

## 下一步建议
由父会话汇总 T4 质量轮结论并决定是否关闭动态形状导出项。
