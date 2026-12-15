# T0a-T0a-onnx-fallback-build-实现轮

生成时间：2026-11-02T12:03:40.699Z

## 本轮目标
编译 T0a demo 目标（examples/yolov8_demo/run_yolov8.cpp 官方直出 ONNX 的回退加载路径 + 临时融合文件 RAII 唯一化/清理），并逐条复核三条隐患与销毁顺序。用户口径：取消 demo 实跑，两条加载路径的库内正确性由库内单测间接覆盖。

## 变更文件
- 本轮子代理未改动任何源码（0 处最小修复）：build 一次通过，无需改代码
- 被复核的既有改动（未提交，git --no-optional-locks status 显示 ` M examples/yolov8_demo/run_yolov8.cpp`，diff --stat 为 152 行变更/含 219-301 新增类）：新增 TempFusedOnnx RAII 类 + T3 识别器回退分支 + weights_path 选择

## 关键决策
- 构建核对口径：test_yolov8_config.exe 在首轮 build（120s 超时被切断）后时间戳仍是 2026-11-01 19:18:54，判定未重编，单独补编该目标后时间戳变为 2026-11-02 20:01:34 ⇒ 四个目标全部按新源码重编成功
- T0a 复核以 read + git diff 双证据：diff 显示既有 `if (std::filesystem::exists(cfg_path))` 路径（run_yolov8.cpp:536-549）无任何修改，仅在其后追加 `if (!have_config)` 的 T3 回退块

## 验证方式与结果
构建（build 工具，Windows/VS18 生成器，Release）：
- 首轮 `cmake --build build --config Release --target run_yolov8 test_onnx_standard_export test_ultralytics_recognizer test_yolov8_config` 在 120s 默认超时被切断（exit 1 = 超时终止，非编译失败），已产出 run_yolov8.exe 19:59:34、test_onnx_standard_export.exe 20:00:07、test_ultralytics_recognizer.exe 20:00:37；
- 补编 `--target test_yolov8_config`（timeoutMs=600000）成功，0 error；产物 build\tests\Release\neural_network\test_yolov8_config.exe 2145280 B @ 2026-11-02 20:01:34。
- 四个产物：build\bin\Release\yolov8_demo\run_yolov8.exe 3398144 B @ 19:59:34；test_onnx_standard_export.exe 2619904 B @ 20:00:07；test_ultralytics_recognizer.exe 2685952 B @ 20:00:37。
- 编译诊断：全程 0 error；warning 全部是 C4244（xutility/vector 中 double/int→float，模板实例化上下文为 parser/onnx/onnx_proto.h:169/178 的 to_floats），属既有告警面，非本轮新源码引入；每个 target 各有一条 MSIL/LTCG 提示（mylib_debug_test/operator_base 等 lib 用 /GL 编译）。

T0a 代码复核（read 证据）：
① 临时文件名唯一化：唯一性来源 = pid（run_yolov8.cpp:222-228 current_process_id，_getpid/getpid）+ 系统时钟 count（:261）+ 进程内 std::atomic 单调计数器（:231-234 next_temp_seq，fetch_add relaxed）；拼接位置 :262-263 tag = "mylib_yolov8_fused_<pid>_<stamp>_<seq>"，最终文件 :272 dir / ("<model>_mylib_fused.onnx")。
② 正常/失败路径都清理：TempFusedOnnx 声明于 run_inference 栈上 :522，析构 :247 → cleanup() :278-297；删文件 :281，删目录用 remove_all :290（注释说明半成品/旁路文件兜底）；删除失败只 LOG_WARN（:283、:292）且用 error_code 重载，不抛。run_inference 内 :541/:560/:591/:620/:629/:636/:643/:698/:718/:727 等所有 return 都在 :522 之后 ⇒ RAII 覆盖全部出口。
③ temp_directory_path(tmp_ec) :256，ec 检查 :257-260 直接 return false 并写 err；create_directories :266 带 dir_ec，失败 :267-270 写 err 返回 false；调用方 :589-592 判 false 后 LOG_ERROR 并 return，绝不把空/无效路径交给 save_recognized_onnx(:593)。
销毁顺序：fused_tmp 声明于 :522，AsyncInferenceEngine async_engine 声明于 :708（更晚）⇒ 逆序析构时 async_engine 先销毁（内部持有从 unique_ptr 移交的 InferenceEngine，:708 之前 engine 唯一 owner），随后才销毁 fused_tmp 删临时文件 ⇒ 引擎先死、临时文件后删，顺序正确。
其他：既有「有 _config.json」路径（:536-549）零改动；无新第三方依赖（仅新增 <atomic>/<chrono> 与 _WIN32 下 <process.h>/<unistd.h>）；run_yolov8.cpp 全文无 NvOptimusEnablement 字样（Select-String 0 命中），未触碰。
用户口径：本轮**未跑 demo 实跑**（禁 run_yolov8.exe），两条加载路径（有 config / 官方直出回退 T3）的库内正确性由 test_onnx_standard_export（dual_form_keeps_fused_form_and_forward，7/7）与 test_ultralytics_recognizer（导出⇄识别往返，5/5）间接覆盖。

## 未完成项
- demo 实跑（含两条加载路径实跑出框）：按用户口径取消，未执行
- 缺失/严格场景 ctest（Skipped/Failed）：需临时改名 res 资产，子代理 Low IL 无法写工作区，交父会话

## 遗留风险
- 首轮 build 因 120s 默认超时被切断，若父会话只看首轮结果会误以为 test_yolov8_config 未编译；本轮已补编并核实时间戳
- T3 回退分支（:574-616）在 demo 内无自动测试直跑，只由库内识别器/双形态单测间接覆盖；demo 侧实际的 fused 落盘→engine->load 串联仍缺一次真机验证（需 GPU/相机或至少非交互入口）
- build/ 与用户并行构建共享，后续增量构建仍可能遇到 LNK1104/文件锁，需重试

## 下一步建议
父会话：① 执行两笔 git 提交（T0a demo 改动 + T0b 测试/CMake 改动），② 临时改名 res 资产跑缺失场景（期望 CTest Skipped，exe 返回 77）与 MYLIB_REQUIRE_ASSETS 严格场景（期望 Failed，返回 1，打印 [REQUIRE-ASSETS]），再恢复资产名，③ 删除 examples/dsh_probe_tool.txt。质量轮可独立复核：T0a 的 3 条隐患 + 销毁顺序已给出 file:line，T0b 的在位场景 3/3 全绿数据已实测。
