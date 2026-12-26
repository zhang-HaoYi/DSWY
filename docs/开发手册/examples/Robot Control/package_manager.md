# examples/Robot Control package_manager 开发手册

> 适用范围：examples/Robot Control/src/package_manager.h（robot_control 命名空间，header-only，Windows 下含启动器实现）
> 职责：request.json 解析与链式展开、venv 四段只读探测、关键依赖实测导入与自动补装、uv stderr 落盘、每包独立可见控制台与日志双写中继、存活探测与 Job Object 回收。
> 交叉：[README.md](./README.md)、[../../communication/python/uv.md](../../communication/python/uv.md)、[../../communication/python/process_capture.md](../../communication/python/process_capture.md)、[tests/communication/test_robot_package_deps.cpp](../../../../tests/communication/test_robot_package_deps.cpp)。

## 目录

- [1 模块定位](#1-模块定位)
- [2 依赖判定口径](#2-依赖判定口径)
- [3 日志与退出码落盘](#3-日志与退出码落盘)
- [4 存活探测窗口](#4-存活探测窗口)
- [5 最小开始](#5-最小开始)
- [6 Python 入口配合](#6-python-入口配合)
- [7 易错点](#7-易错点)
- [8 验收测试](#8-验收测试)

## 1 模块定位

包启动器由 main.cpp 的 --run 调用，按 request.json 声明顺序 DFS 展开（子先父后、检环、跨根去重），逐包执行：exe 直启；python 包先做 venv 四段只读探测（uv 可调用 / python 可执行 / 版本匹配 / uv pip list 可用），再按 requirements 实测导入并按需安装，最后以 venv python -u 启动 entry。

## 2 依赖判定口径

2026-12-25 T2 把 install_requirements 从「名称集合子集 + uv pip check」升级为「关键模块实测导入 + 版本约束校验」。

| 环节 | 实现 | 作用 |
|---|---|---|
| 需求解析 | parse_requirements_modules | 忽略 # 注释与 --find-links/--extra-index-url 选项行，产出 (发行名, 导入模块名, 版本约束) |
| 导入名映射 | module_name_for_distribution | opencv-python→cv2、pillow→PIL、pyyaml→yaml，其余按 -/.→_ 归一 |
| 实测导入 | probe_key_modules / build_import_probe_script | venv python -X utf8 -c 逐项 importlib.import_module + importlib.metadata.version 校验 ==/>=/<=/>/</!=/~= |
| 噪音过滤 | parse_installed_packages | 仅接受「合法发行名 + 含点号版本号」两列行，拒绝 Resolved/Using/warning 等噪音 |
| 快速跳过 | install_requirements | 实测导入全 PASS 且非 --reinstall-deps → 跳过 uv pip install（uv pip check 仅辅助日志） |
| 失败回退 | install_requirements | 任一模块缺失/版本不符/DLL 加载失败 → uv pip install -r requirements.txt，装后再实测 |

## 3 独立控制台、日志双写与退出码落盘

| 文件 | 内容 |
|---|---|
| <日志目录>/<安全包名>_<序号>.log | 包 entry stdout/stderr，由控制台中继常驻排空线程先写日志、再写其独立控制台窗口（双写；T1 默认口径，--log-dir 可覆盖） |
| <日志目录>/deps_<安全包名>.log | 探测④ stderr、关键依赖 FAIL 明细、uv stdout/stderr 与真实 exit_code |

2026-12-26 T1/T2 控制台回归修复：Windows 下 CREATE_NEW_CONSOLE 与 STARTF_USESTDHANDLES 互斥，故每包由 rocore.exe 以 CREATE_NEW_CONSOLE | CREATE_SUSPENDED 拉起控制台中继进程（--child-console-relay，窗口标题 rocore - <包名>），中继再以 STARTF_USESTDHANDLES + CREATE_SUSPENDED 拉起真实包 entry、收进同一 Job Object 后 ResumeThread；匿名管道由常驻排空线程持续读取并双写到日志与控制台，避免管道写满挂死。中继与 entry 同受 KILL_ON_JOB_CLOSE 收管，rocore 退出一并回收，无孤儿进程或窗口。

库侧 [uv_run](../../communication/python/uv.md) 经 powershell.exe -EncodedCommand 追加 `exit $LASTEXITCODE`，由 [process_capture.hpp](../../communication/python/process_capture.md) 的 run_capture_detailed 捕获 stderr 与退出码，不再仅解析 stdout 的 UV_EXIT marker。

## 4 存活探测窗口

| 场景 | 窗口 | 说明 |
|---|---|---|
| 未显式 --ready-ms，exe 包 | 200ms | 4 期 T8 既定快速窗口 |
| 未显式 --ready-ms，python 包 | 3000ms | 2026-12-25 T2 给 torch/ultralytics/cv2 冷启动与导入崩溃取证留窗口 |
| 显式 --ready-ms <n> | <n>ms | 对所有包通用，0 = 跳过存活探测 |

存活探测由控制台中继对真实包 entry 执行，经控制管道回报 rocore：WAIT_TIMEOUT = READY；WAIT_OBJECT_0 = 提前退出，取 GetExitCodeProcess 退出码并附子进程日志路径后中止启动链。

## 5 最小开始

```cpp
#include "package_manager.h"

int main() {
    robot_control::package_launcher launcher;
    launcher.set_child_log_dir("build/logs");   // 可选，默认落 <包目录>/log；独立控制台始终创建
    return launcher.start({"yolov8-pose"}) ? 0 : 1;
}
```

预期输出：`[run] 关键依赖实测导入（N 项）: PASS` 且 `[run] 依赖已满足，跳过安装`；缺依赖时输出 `FAIL | dist=... module=... reason=...` 并执行 `uv pip install -r`，失败时 `err` 含 exit_code 与 uv stderr。

## 6 Python 入口配合

examples/Robot Control Python Node/yolov8-pose/node_main.py 顶层第三方导入在 main() 与 try/except 之外，2026-12-25 T2 在引导期加 try/except BaseException：把「启动依赖导入失败」与完整 traceback.format_exc() 同时写 stdout 与 stderr 后 sys.exit(1)，使 T1 的默认文件重定向必能落盘完整 Traceback 与缺失模块名。

## 7 易错点

- 名称集合满足不等于能导入：发行名与导入名不同（opencv-python→cv2），且 CPU 版 torch 可满足名称却违反 +cu128 版本约束或缺少 DLL。
- uv pip list 的输出可能夹带解析进度/告警行，不可把任意字母开头首列当包名。
- --reinstall-deps 强制重装后仍会做安装后实测导入，避免把「安装命令 exit 0」误当「节点可启动」。
- 独立控制台窗口由中继进程持有（CREATE_NEW_CONSOLE），真实 entry 的 stdout/stderr 经管道双写；直接把 entry 设为 STARTF_USESTDHANDLES 会令系统不分配新控制台窗口。
- 排空线程必须在 ResumeThread 之前启动并持续读取管道，否则大块输出会写满管道导致子进程挂死。

## 8 验收测试

| 测试文件 | 覆盖点 |
|---|---|
| [tests/communication/test_robot_package_deps.cpp](../../../../tests/communication/test_robot_package_deps.cpp) | 导入名映射与版本约束、噪音行拒绝、stderr+退出码捕获、uv_run 真实失败、缺模块/版本不符 FAIL、node_main.py 顶层导入 Traceback |
| [tests/communication/test_robot_console_relay.cpp](../../../../tests/communication/test_robot_console_relay.cpp) | 中继参数编解码、CREATE_NEW_CONSOLE+CREATE_SUSPENDED 标志、大块 stdout/stderr 常驻排空双写日志、Job Object 关闭回收中继与 entry |
