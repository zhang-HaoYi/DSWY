# T0a-onnx-fallback-done-实现轮

生成时间：2026-11-02T12:05:41.338Z

## 本轮目标
把 run_yolov8.cpp 中已实跑验证过的官方 onnx 直读回退单列一笔提交入库，并修掉临时融合图文件的三隐患（固定文件名互相覆盖 / 无清理 / temp_directory_path 的 ec 未检查）。

## 变更文件
- examples/yolov8_demo/run_yolov8.cpp — 提交 8ed44e81（+148/-4）：新增 TempFusedOnnx RAII（:244 类 / :247 析构→cleanup :278-297 / :249-250 拷贝 delete）；唯一化 tag = pid(:222-228) + system_clock(:261) + 进程内 atomic 计数(:231-234)，拼接 :262-263，独立临时子目录 :265-266，落点 :272；temp_directory_path(tmp_ec) :256 且 :257-260 检查 ec、create_directories :266 且 :267-270 检查 dir_ec；调用方 :589-592 判 false → LOG_ERROR + return，不把无效路径交给 save_recognized_onnx(:593)；写出成功才置 have_config(:595-602)；run_inference 顶部 :522 声明 fused_tmp，声明晚于它的 AsyncInferenceEngine(:708) 先销毁 ⇒ 逆序析构保证引擎先死、临时文件后删。
- 入库本体：官方直出（既无 _config.json 也无内嵌 mylib_config）时走 T3 识别器 load_ultralytics_onnx → save_recognized_onnx 写临时 <model>_mylib_fused.onnx → engine->load；既有「有 _config.json」段(:536-549)零改动，只在其后追加 if (!have_config) 回退块。
- 无新第三方依赖（新增 <atomic>/<chrono>、_WIN32 下 <process.h>）；run_yolov8.cpp 全文无 NvOptimusEnablement。
- 父会话侧：删除 examples/dsh_probe_tool.txt 与 build/dsh_probe_tool.txt 两份上一轮写权限探测垃圾（未入库）。

## 关键决策
- 清理用 RAII 而非逐个 return 前手删：run_inference 内 10 处 return（:540/:560/:591/:620/:629/:636/:643/:698/:718/:727）全部覆盖。
- 临时文件放进以唯一 tag 命名的独立临时子目录，文件名仍保持 <model>_mylib_fused.onnx 便于日志可读；cleanup 先 Remove-Item 文件再 remove_all 目录（:281/:290），失败只 LOG_WARN（:283/:292，error_code 重载不抛）。
- 按用户 2026-11-02 口径：实现轮只跑对应单元测试，不跑探针 ⇒ 取消「两次跑 run_yolov8 demo」的验收方式（该程序是交互式菜单 + 相机 + GUI 窗口，属探针），改为「目标级编译通过 + 库内既有单测间接覆盖 + 代码审查」。

## 验证方式与结果
"构建：cmake --build build --config Release --target run_yolov8 test_onnx_standard_export test_ultralytics_recognizer test_yolov8_config —— 0 error。首轮在默认 120s 超时被切断（非编译失败，产出 3/4），核实 test_yolov8_config.exe 仍为 2026-11-01 19:18 旧时间戳后单独补编成功。产物：build\\bin\\Release\\yolov8_demo\\run_yolov8.exe 3398144 B @2026-11-02 19:59:34。warning 仅既有 C4244（include/parser/onnx/onnx_proto.h:169/178 的 to_floats 模板实例化）+ 每 target 一条 LTCG 提示，与本次改动无关。", "两条加载路径的库内正确性由既有单测间接覆盖（资产在位，ASCII CWD %TEMP%\\t0b_present 实测）：test_onnx_standard_export 7/7 EXIT=0（含双形态导出保融合形态并前向）、test_ultralytics_recognizer 5/5 EXIT=0（含导出⇄识别往返），见同轮 T0b 检查点。", "三隐患逐条 file:line 核实（见 changes 字段）；销毁顺序正确；既有 config 路径 diff 零改动（git --no-optional-locks diff 证明只追加 +574,42 回退块）。"]

## 未完成项
- demo 侧「T3 识别 → fused 落盘 → engine->load」的真实串联未做非交互实跑——按用户口径（只跑对应单测、不跑探针）取消，且 run_yolov8.exe 是菜单+相机+GUI 程序无法自动驱动。该串联目前仅由库内单测间接覆盖。

## 遗留风险
- demo 的 fused 落盘→load 串联若在真实运行时出错（如 save_recognized_onnx 与 engine->load 的校验路径不一致），当前无自动用例可抓；建议最终质量轮或用户手工运行时补一次观察。
- build/ 与用户并行构建共享，增量编译可能再遇文件锁（LNK1104 / resource busy），需重试。
- 首轮 build 超时被切断时若只看首轮输出，会误判 test_yolov8_config 未编译——判编译状态必须以产物时间戳为准。

## 下一步建议
派只读质量轮独立复算：提交 8ed44e81 的文件集合与规模、四个产物时间戳、T0a 三隐患 file:line、以及在位场景三测试数字。
