# T1-py-node-migrate-cmake-质量轮

生成时间：2026-12-06T15:05:30.113Z
> 会话：s-44fa8b5bcb

## 本轮目标
T1 质量轮独立验收：examples/python_sidecar 迁移、examples/Robot Control/CMakeLists.txt 复制块、构建产物、文档同步、git 归属、STANDARDS §5/§7（方案 C1/C8 + T1 四条质量门）。

## 变更文件
- git 归属仅限 T1 清单：D examples/python_sidecar/{announce,publish,subscribe}.py、request.json、requirements.txt（5 源文件迁走）；?? examples/Robot Control Python Node/（python_sidecar 5 文件+models、yolov8-pose request.json+requirements.txt）；M examples/Robot Control/CMakeLists.txt；M examples/Robot Control/README.md、docs/开发手册/message/07_sidecar_python.md、docs/开发手册/message/README.md、README.md；?? examples/python_sidecar/__pycache__/（残留）

## 关键决策
（无）

## 验证方式与结果
全部回读原文、不采信实现轮自述：① 方案 C1/C8 与 T1 四条质量门、STANDARDS §5/§7 原文（m00004/m00005 读入，本轮再次全文回读 154 行方案+271 行 STANDARDS）；② 逐行读 examples/Robot Control/CMakeLists.txt：:14-16 头注、:243 _PY_SIDECAR_SRC 指向新路径、:245-253 逐文件 copy_if_different 恰 5 文件+make_directory、:262-288 yolov8-pose file(GLOB_RECURSE ... CONFIGURE_DEPENDS)+foreach 展开+滤 __pycache__/.pyc+IS_DIRECTORY+源缺失 message(STATUS 跳过)、:293-303 UV if(IS_DIRECTORY)→copy_directory 否则 message(STATUS 跳过)——全部符合；旧路径全仓 grep 仅 old/ 与 logs 历史快照，CMake 零活引用；③ D2 schema 对照 src/package_manager.h:28-37 亲读：两 request.json type=python 必填字段齐全=合法（七字段 name/type/entry/python/requirements/models/packages）；yolov8-pose requirements.txt 为 6 行纯注释占位、无 pyside6（C8）；新目录仅 7 文件，无 train.py/labeler/scripts/data/docs/logs（C8）；④ 构建前进程检测：首查（22:40）发现 T4 活跃 MSBuild/Link（PID 2924 build\\t4\\qa_probe）未抢占，轮询归零后独立执行 cmake --build build --target robot_control realsense_camera_node stereo_camera_node --config Release 全过、POST_BUILD 七块含 python_sidecar/yolov8-pose/UV 复制输出在案；⑤ 独立列目录两次（重建前 22:41 + 重建 POST_BUILD 输出）：package/python_sidecar={announce.py 6828B,publish.py 3040B,subscribe.py 4247B,request.json 185B,requirements.txt 190B,models/cup.pmx,robot.stl}、package/yolov8-pose={request.json 151B,requirements.txt 480B}、bin/UV/{uv.exe 51966464B,uvx.exe 338944B} 与 res/bin/UV 同尺寸，request.json/requirements SHA256 源==包（0AB3F324BE…/B4154F18A8…）；⑥ 文档抽查回读原文：07_sidecar_python.md 7 处（:6,53,115,132,217,241,353）均新路径、根 README.md:38、examples README.md:19-21/:133-135/:219、message README.md:214 与实际一致；⑦ git status --porcelain 全量 456 行逐条归属，T1 仅命中清单路径，基线并行改动（AI/neural_network、灵枢、rhi、tests、src/AI/tool/venv.cpp、src/communication/python/uv.cpp 等）未触碰（C9）；⑧ §5 交付物集结构 examples/Robot Control Python Node/{python_sidecar,yolov8-pose}、产物落 build/bin/Release/Robot Control/ ✓；§3 注释禁令不适用于 CMakeLists/py/json（非 .h/.hpp/.cpp）；§7 逐条过（蛇形命名、examples 交付物口径、无新测试需求——未改库行为）。

## 未完成项
（无）

## 遗留风险
- T4 将创建 yolov8-pose/node_main.py 并填充 requirements 依赖行——届时 request.json 指向的 entry 才存在，rocore --run 在 T4 前会失败属预期
- __pycache__ 残留若被误提交会污染基线（当前 untracked 未提交）

## 下一步建议
T4/T5 关注：rocore --run yolov8-pose 拉起前确认 node_main.py 与镜像 index 行已就位（C7）
