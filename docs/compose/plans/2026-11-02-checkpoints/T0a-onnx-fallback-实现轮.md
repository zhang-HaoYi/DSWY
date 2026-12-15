# T0a-onnx-fallback-实现轮

生成时间：2026-11-02T10:28:53.412Z

## 本轮目标
把 run_yolov8.cpp 中已实跑验证的「官方 onnx 直读回退」单列入库，并修掉临时文件三隐患（固定文件名互相覆盖、无清理、temp_directory_path 的 ec 未检查）。

## 变更文件
- examples/yolov8_demo/run_yolov8.cpp — 新增 `TempFusedOnnx` RAII 类（约 L219-298）：临时文件名唯一化（pid + system_clock + 进程内原子单调计数器），并放进独立临时子目录 `mylib_yolov8_fused_<pid>_<stamp>_<seq>/<model>_mylib_fused.onnx`；析构清理文件与空子目录，删除失败只 LOG_WARN 不抛；`create()` 检查 `temp_directory_path(tmp_ec)` 与 `create_directories` 的 error_code，失败返回 false 并写明原因。
- examples/yolov8_demo/run_yolov8.cpp — `run_inference()` 顶部声明 `TempFusedOnnx fused_tmp;`，使正常/异常/早退（任何 return）路径都经析构清理；声明顺序早于 AsyncInferenceEngine，故引擎先销毁再删临时文件。
- examples/yolov8_demo/run_yolov8.cpp — 回退分支改为：临时目录不可用 → LOG_ERROR（明确原因）+ return（已有失败出口），不再把空/无效路径交给 save_recognized_onnx；写出成功后才置 have_config=true 并记录 recognized_fused，写出失败仍回落原失败出口。原有「有 _config.json」「mylib_config 重建」「engine->load / 日志文案」路径未改动。
- 入库用户既有未提交改动：`#include ultralytics_recognizer.h`、`recognized_fused` 权重路径切换、weights_path 写入日志与失败日志。这些属于 T0a 的入库对象本体。
- 未改 include/rhi/**、NvOptimusEnablement 等选卡全局变量、res/ 资产与 docs/compose/plans/**；未引入第三方依赖。

## 关键决策
- 临时路径：用 pid + system_clock 计数 + 进程内原子计数器组成唯一标签，并把文件放进以该标签命名的独立临时子目录；文件名仍保持 <model>_mylib_fused.onnx 以便日志可读。
- 清理：用 RAII（析构）而非在每个 return 前手动删，覆盖正常/异常/早退；删除失败只 LOG_WARN，不改变推理结论。
- 临时目录失败的处理：`LOG_ERROR` 写明 ec/目录，然后直接 return（与 build_dag/load 失败同款既有失败出口），不进入 save_recognized_onnx。
- have_config 语义收紧：只有临时文件写出成功才置 true；写出失败仍走原有「无法还原算子拓扑」失败出口。
- 文档：通读 docs/开发手册/ai/neural_network/ultralytics_model_loading.md 未发现与本回退冲突的「必须用转换脚本」表述（§10 已记录库内直读），故本任务未改任何手册/README。

## 验证方式与结果
【未完成：构建与 demo 运行均被环境权限阻断，本轮没有编译/运行证据】
失败命令与完整错误（按纪律原文记录）：
1) `cmake --build build --config Release --target run_yolov8`（无 sandbox_permissions）
   → `Error: [BUILD-EXEC-GUARD] BLOCKED for pre-approval: this is an explicit build-class command ... Denied command: cd E:\文档\work_space\C++\My_lib; cmake --build build --config Release --target run_yolov8 ...`
2) 同命令带 `sandbox_permissions:"workspace-write"`（被接受并执行）→
   `CMake Error: Could not open file for write in copy operation E:/文档/work_space/C++/My_lib/build/_deps/googlebenchmark-build/benchmarkConfig.cmake.tmp`
   `CMake Error: : System Error: Permission denied`
   `CMake Error: Cannot open file for write: E:/文档/work_space/C++/My_lib/build/CMakeCache.txt.tmpd5bbf` / `System Error: Permission denied`
3) 同命令带 `sandbox_permissions:"danger-full-access"` → `Error: the user rejected escalating this command to "danger-full-access"; it stays denied`
根因实测：本 pwsh 进程为 `Mandatory Label\Low Mandatory Level`；`Set-Content build\*.txt`、`Set-Content examples\*.txt`、`git add/commit`（`.git/index.lock`）全部 `Permission denied`，仅仓库根与 $env:TEMP 可写。git 提交亦因此失败，**本轮没有产生 T0a commit**。
已完成的可核对项：源码改动已落盘并经人工逐段核对（RAII 类声明/析构顺序、ec 检查、失败出口、日志格式参数）；`git status --porcelain` 显示 ` M examples/yolov8_demo/run_yolov8.cpp` 未暂存。
待补验证（交父会话或全权限子代理）：Release 构建 run_yolov8；① 无 _config.json 的 yolov8n-office/ ② 有 _config.json 的 yolov8n-office-old/ 各跑 1 次，确认「T3 识别成功 + 库内融合形态已写出 <唯一子目录> + 模型加载成功」；退出后检查 `%TEMP%\mylib_yolov8_fused_*` 已消失（清理证据）。

## 未完成项
- Release 定向构建 run_yolov8（被 BUILD-EXEC-GUARD / 低完整性沙箱阻断）
- demo 两次实跑（无 config / 有 config）与临时文件清理证据（依赖构建）
- T0a 独立 commit（.git/index.lock 被 Permission denied 阻断）

## 遗留风险
- 代码未编译：TempFusedOnnx 与回退分支改动只有人工核对，若存在编译错误需在拿到构建权限后修。
- 未实跑：临时目录唯一化/清理只有代码级证据，没有 `%TEMP%` 前后对照。
- 若父会话直接 commit：需确认未编译改动可以接受，或先构建再提交。

## 下一步建议
父会话（或重派的 danger-full-access 子代理）先执行 `cmake --build build --config Release --target run_yolov8`，再按 ①② 各跑 1 次 demo（5 分钟超时、只跑 1 次），记录「T3 识别成功 / 库内融合形态已写出 唯一路径 / 模型加载成功」与 `%TEMP%\mylib_yolov8_fused_*` 清理证据，最后只暂存 examples/yolov8_demo/run_yolov8.cpp 提交 fix(yolov8-demo)。
