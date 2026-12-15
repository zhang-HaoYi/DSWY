# T4-onnx-pathfix-修复轮

生成时间：2026-12-12T06:43:51.987Z
> 会话：s-8c20d7f27b

## 本轮目标
修 V3 导出写盘（V3C1033）：export_ir.cpp 改为 to_buffer + 宽字符入口落盘，取得 test_onnx_roundtrip 与锚定回归的真实读数，并定性失败根因。

## 变更文件
- src/AI/neural_network/v3/frontend/onnx/export_ir.cpp — 导出落盘不再调用 pnn::to_file：先 pnn::to_buffer(*model) 取 protobuf 字节，再用 Windows 宽字符入口 _wfopen(path.c_str(), L"wb") + fwrite/fclose 落盘（非 Windows 退回 fopen）。失败信息保留 V3C1033 与 UTF-8 路径文本，并追加 errno/_doserrno 读数；新增 <cerrno> <cstdio> <cstdlib> <cstring> <filesystem>，移除 <fstream>。共享解析器 onnx_writer.cpp/.h 未改。
- include/AI/neural_network/v3/frontend/onnx/export_ir.h — 只改 path 口径注释（to_buffer + 宽字符入口），语义与签名不变。

## 关键决策
- 只改 v3 导出端，不碰共享序列化器 onnx_writer（避免连带 v1/oracle 面）
- 用 _wfopen 而非 std::ofstream(filesystem::path)：同为宽字符入口，但错误读数（errno + dos errno）更直接
- 不改测试断言、不加自定义域例外；环境性红如实归因

## 验证方式与结果
构建：cmake --build build --config Release --target test_onnx_roundtrip（及另 6 个锚定目标）全部成功。直跑：默认 TEMP 下 test_onnx_roundtrip 为 0/7 通过，7 条全部 V3C1033（errno=13, dos=5）；TMP 指向 build 子树（Low 标签且可写、路径含中文）时为 7/7 通过，c2f shortcut 导出 nodes=28 custom=0 max_abs=0、c2f plain nodes=18 custom=0 max_abs=0。锚定回归（同一可写 TMP）：test_onnx_roundtrip 7、test_frontend_onnx_parity 4、test_v3_trainer 12、test_train_loss_bridge 7、test_train_session 6、test_train_plan 5、test_yolov8_loss 36，全绿；默认 TEMP 下只有 test_onnx_roundtrip 7 条与 test_frontend_onnx_parity 的 export_import_weight_roundtrip_bitwise（v1 save_recognized_onnx 写 TEMP）红。取证：GetNamedSecurityInfo 读出 E:\文档\work_space\C++\My_lib 及其 build 子树、测试 exe 均为 Low 完整性标签；%TEMP% 无标签（Medium）。

## 未完成项
- 未能证明（也未证伪）改前 pnn::to_file 窄字符路径的 A/B：A/B 需回滚文件再编译，多代理共享工作树存在污染风险，改为用「宽字符入口解析含中文路径实测成功」间接取证
- 未运行 test_frontend_onnx_matcher（按分工属别的轮次改动，且不在锚定集）

## 遗留风险
- 工作区根与 build 目录带 Low 完整性标签（违反全局硬性约束），使所有测试 exe 以 Low 进程运行，写 %TEMP%（Medium）一律 ERROR_ACCESS_DENIED；这是默认跑法的红灯根因，属目录完整性级别问题，按约束不得由本会话改 (icacls /setintegritylevel 等)，需用户提权处理
- test_frontend_onnx_parity 的 export_import_weight_roundtrip_bitwise 红来自 v1 save_recognized_onnx 的窄字符写 TEMP，属同一环境根因，不是本轮改动引入
- 低完整性场景下任何写 Medium 目录的既有测试（含 plan_hash 跨进程台账用例 test_plan_repro）都可能被误判为失败

## 下一步建议
请用户/宿主把工作区根与 build 目录的完整性标签恢复为 Medium（或确认以 Medium 权限运行构建与测试），再做默认 TEMP 全绿复跑；随后把 T4 的 c2f/detect_head 缺口继续按 T4-B 推进。
