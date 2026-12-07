# T1-py-node-migrate-cmake-实现轮

生成时间：2026-12-06T14:12:20.215Z
> 会话：s-44fa8b5bcb

## 本轮目标
迁移 examples/python_sidecar 5 交付文件到 examples/Robot Control Python Node/python_sidecar/，新建 yolov8-pose 骨架（request.json+requirements.txt 占位），改 examples/Robot Control/CMakeLists.txt 三处复制（python_sidecar 新源路径、yolov8-pose 配置期 GLOB_RECURSE CONFIGURE_DEPENDS 逐文件 copy_if_different、res/bin/UV copy_directory 源缺失 STATUS 跳过），全仓清理旧路径引用，构建验证产物落位

## 变更文件
- examples/Robot Control Python Node/python_sidecar/{announce,publish,subscribe}.py+request.json+requirements.txt（自 examples/python_sidecar 迁入，git 显示 5 D + 新目录 ??，__pycache__ 留旧目录不搬）
- examples/Robot Control Python Node/yolov8-pose/request.json（type=python, entry=node_main.py, python=3.12, requirements=requirements.txt，D2 校验通过）
- examples/Robot Control Python Node/yolov8-pose/requirements.txt（零依赖行占位，注释写明 T4 必须补能解析 torch 2.9.1+cu128 的镜像 index 行）
- examples/Robot Control/CMakeLists.txt（:14-15 头注、:243 _PY_SIDECAR_SRC 新路径、:255-288 yolov8-pose glob 复制块、:290-303 UV 复制块）
- examples/Robot Control/README.md（产物表 2 行 + 输出树 1 行 + :219 源路径）
- docs/开发手册/message/07_sidecar_python.md（7 处路径 replace_all）
- README.md:38 与 docs/开发手册/message/README.md:214 旧路径同步改

## 关键决策
（无）

## 验证方式与结果
cmake --build build --target robot_control --config Release 成功（先轮询等待他人的 cmake/MSBuild 进程结束再启动，无并发构建）：重新配置 24 模块全过、rocore.exe 链接成功、POST_BUILD 四块全执行（python_sidecar/yolov8-pose/UV/模型样本）。产物取证：package/python_sidecar/ = announce.py+publish.py+subscribe.py+request.json+requirements.txt + models/cup.pmx+models/robot.stl；package/yolov8-pose/ = request.json+requirements.txt；bin/UV/ = uv.exe(51966464B)+uvx.exe(338944B)。rocore --list exit 0 输出 6 包含 yolov8-pose（D2 schema 通过）。全仓 grep examples/python_sidecar：CMake/docs/scripts 中活引用已清零（仅剩 old/** 与 logs/** 的历史 git status 快照记录，不改）

## 未完成项
- __pycache__/.pyc 无 .gitignore 规则（.gitignore 不在 T1 清单，仅报告：examples/python_sidecar/__pycache__ 现为 untracked）
- yolov8-pose/node_main.py 与真实依赖行按分工留给 T4
- old/**、examples/Robot Control/logs/** 内旧路径为历史快照记录未改
- 零库改动，未跑 examples 聚合目标全量回归（仅 robot_control 目标，符合 T1 质量门）

## 遗留风险
（无）

## 下一步建议
T4 写 node_main.py 与 requirements 依赖+镜像 index 行（CONFIGURE_DEPENDS 保证新增文件触发重新配置进包）；质量轮独立复验产物与旧路径清零
