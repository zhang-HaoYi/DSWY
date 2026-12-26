# examples/Robot Control 开发手册

> 适用范围：examples/Robot Control/ 与 examples/Robot Control Python Node/（rocore 包启动器与 Python 节点交付物）
> 模块文件：examples/Robot Control/src/package_manager.h、examples/Robot Control Python Node/yolov8-pose/node_main.py、examples/Robot Control Python Node/yolov8-pose/dual_rgb.py、examples/Robot Control/stereo_camera_node.cpp
> 职责：包清单解析、venv 探测与创建、关键依赖实测导入与自动补装、子进程日志落盘与存活探测、双路 RGB 择一与双目 JPEG 压缩。
> 交叉：[STANDARDS.md](../../../../STANDARDS.md)、[package_manager.md](./package_manager.md)、[../communication/python/uv.md](../../communication/python/uv.md)。

## 目录

- [1 这个分支是什么](#1-这个分支是什么)
- [2 最小开始](#2-最小开始)
- [3 分册索引](#3-分册索引)
- [4 公共约定](#4-公共约定)

另见分册：[dual_rgb_pipeline.md](./dual_rgb_pipeline.md)（双路 RGB 择一与 JPEG 压缩口径）、[dynamic_view_binding.md](./dynamic_view_binding.md)（节点发现与视图人工绑定）

## 1 这个分支是什么

examples/Robot Control 是以 rocore 为主程序、以 package/ 下独立包（exe 或 python 节点）为交付物的机器人控制示例。包启动器按 request.json 链式展开并逐包拉起；Python 包共享 package/.venv/python-<版本> 环境，启动前做四段只读预检、关键依赖实测导入与自动补装，子进程 stdout/stderr 默认落包目录/log。

## 2 最小开始

1. 构建 rocore：`cmake --build build --config Release --target robot_control`。
2. 列举有效包：`build/bin/Release/Robot Control/rocore.exe --list`。
3. 启动单包并看落盘日志：`rocore.exe --run yolov8-pose`，子进程日志在 `package/yolov8-pose/log/`，依赖诊断在 `deps_<包名>.log`。
4. 覆盖日志目录：`--log-dir <目录>`；强制重装依赖：`--reinstall-deps`；覆盖存活探测窗口：`--ready-ms <毫秒>`。

## 3 分册索引

| 分册 | 对应源文件 | 职责 |
|---|---|---|
| [package_manager.md](./package_manager.md) | examples/Robot Control/src/package_manager.h | 包解析与链式展开、env 四段探测、关键依赖实测导入、uv stderr 落盘、存活探测窗口 |
| [dual_rgb_pipeline.md](./dual_rgb_pipeline.md) | examples/Robot Control Python Node/yolov8-pose/dual_rgb.py、node_main.py、examples/Robot Control/stereo_camera_node.cpp | 两路 image 白名单与分槽择一、来源内参匹配、stereo JPEG q90 编码与失败回退 |
| [dynamic_view_binding.md](./dynamic_view_binding.md) | examples/Robot Control/src/net/data_bridge.h、node_registry.h、src/view/view_format.h、image_view_renderer.h、main.cpp | 节点发现清单、默认无 image/depth 订阅、按视图人工绑定动态订阅、3D/Depth/RGB 单视图、格式不匹配弹窗 |

## 4 公共约定

| 约定 | 说明 |
|---|---|
| 包根 | exe 旁 package/；单包由 request.json 声明 type/entry/python/requirements |
| 日志可见 | 子进程 stdout/stderr 恒重定向到逐包独立日志，默认 <包目录>/log，--log-dir 覆盖 |
| 依赖口径 | 发行名→导入模块名映射 + venv python 实测 import + 版本约束校验，代替旧名称集合与 uv pip check |
| 手册样式 | 按 docs/开发手册/engine/ 样式：引言、目录、编号章节、表格化、路径自仓库根 |
| 图像载荷 | image_msg 24 B 头（6 个 u32，末位 codec）；codec=1 为 JPEG q90 码流，失败回退 codec=0 raw；两路 RGB 择一与来源内参匹配见 [dual_rgb_pipeline.md](./dual_rgb_pipeline.md) |
