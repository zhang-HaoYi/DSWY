# perception 开发手册

> 模块文件：`include/AI/agent/perception.hpp`（声明）+ `src/AI/agent/perception_cv.cpp`（默认适配器实现）
> 职责：屏幕与焦点窗口感知的纯抽象接口（`screen_grabber` / `foreground_prober`）与默认适配器——Windows 截屏委托 `CV::capture::ScreenCapture`，前台窗口查询当前恒返回空并只告警一次；宿主可注入实现替换。
> 交叉链接：[embedded_tools.md](./embedded_tools.md)、[agent.md](./agent.md)、[../../cv/capture/screen_capture.md](../../cv/capture/screen_capture.md)

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [旧版兼容接口](#6-旧版兼容接口)
7. [完整示例](#7-完整示例)
8. [常见问题](#8-常见问题)

## 1. 模块定位

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [embedded_tools.md](./embedded_tools.md) | 框架内置内嵌工具（`focus_window` / `screen_capture`） | 经 `probe()` / `grab()` 取感知数据，只依赖本模块的抽象接口 |
| [agent.md](./agent.md) | 自流转轮转引擎 | 感知结果拼进输入字段与多模态消息；失败按 `ok=false + error` 回灌，不中断轮转 |

设计要点：

1. 头文件纯抽象：只含两个纯虚类、三个数据结构与两个工厂函数声明，零 CV 头、零平台头、零 JSON 类型。
2. 默认适配器单文件隔离：全部 CV / OpenCV / 平台代码集中在 `perception_cv.cpp`，它是 `src/AI/agent/` 下唯一 `#include "CV/..."` 的翻译单元。
3. 失败语义统一：`grab()` / `probe()` 声明 `noexcept`，实现全路径捕获异常，失败折叠为 `ok=false` + `error` 文本，绝不抛异常；图像以 BGR 原始字节交接（布局同 `CV_8UC3`），base64 编码留给上层组装消息时处理。

## 2. 引入方式与依赖

```cpp
#include "AI/agent/perception.hpp"
```

```text
perception.hpp
├── <cstdint>（std::uint8_t、std::int32_t）
├── <memory>（std::shared_ptr）
├── <string>、<vector>
```

实现文件另加 `message/print.hpp`（一次性告警）、`<atomic>`、`<chrono>`、`<cstring>`、`<exception>`、`<thread>`；`_WIN32` 分支内 `#include "CV/capture/screen_capture.h"` 与 `<opencv2/core.hpp>`。头文件不依赖任何库目标；只注入自实现的调用方无需 CV 任何符号，使用默认屏幕适配器的可执行程序需额外链接 `mylib_CV` 与 OpenCV 库（实测组合见 §7 备注）。

## 3. 类型定义

### 3.1 ScreenImage

| 字段 | 类型 | 说明 |
|---|---|---|
| `ok` | `bool` | 是否取到画面；失败为 `false` |
| `width` / `height` | `int` | 像素宽高；失败恒 0 |
| `bgr` | `std::vector<std::uint8_t>` | 行优先 BGR 三通道字节，长度恒等于 `width * height * 3`，无行填充 |
| `error` | `std::string` | 失败原因文本；`ok=true` 时为空 |

### 3.2 ForegroundWindow

| 字段 | 类型 | 说明 |
|---|---|---|
| `ok` | `bool` | 是否查到前台窗口；默认适配器恒 `false` |
| `title` / `class_name` | `std::string` | 窗口标题与类名（UTF-8）；失败为空串 |
| `pid` | `std::int32_t` | 所属进程 id；失败为 0 |
| `rect` | `WindowRect` | `{left, top, right, bottom}` 屏幕坐标（右下开区间）；失败时四者全 0 |
| `error` | `std::string` | 失败原因文本；`ok=true` 时为空 |

## 4. API 参考

### 4.1 screen_grabber::grab

```cpp
virtual ScreenImage grab() noexcept = 0;   // screen_grabber 唯一纯虚成员，宿主可覆盖
```

| 调用情形 | 返回 |
|---|---|
| Windows 默认适配器取到帧 | `ok=true` + 宽高 + `bgr`（实测 1920x1080 → 6220800 字节） |
| Windows 默认适配器取不到帧 | `ok=false` + 含尝试次数的 `error`，不抛异常（非 Windows 降级见 §5 平台矩阵） |
| 宿主注入的实现 | 由实现决定，框架只按抽象指针调用 |

### 4.2 foreground_prober::probe

```cpp
virtual ForegroundWindow probe() noexcept = 0;   // foreground_prober 唯一纯虚成员，宿主可覆盖
```

| 调用情形 | 返回 |
|---|---|
| 默认适配器（任意平台） | `ok=false` + `error="前台窗口查询未实现：仓库内没有前台窗口 API"`；首调打一条 `_war`，此后静默 |
| 宿主注入的实现 | `ok=true` + title / class_name / pid / rect（字段见 §3.2） |

### 4.3 工厂函数

```cpp
std::shared_ptr<screen_grabber> make_default_screen_grabber();
std::shared_ptr<foreground_prober> make_default_foreground_prober();
```

每次调用返回新的默认实现对象。屏幕工厂在 `#ifdef _WIN32` 下返回 CV 委托实现，否则返回恒失败实现；前台工厂无平台分支，恒返回带一次性告警的实现。

## 5. 行为详解

| 步 | 动作 | 失败处理 |
|---|---|---|
| 1 | 新建 `ScreenCapture` 实例、`init(0, 30, false)` 后 `start()` | `start()` 返回 `false` → 记原因，进入下一尝试 |
| 2 | 轮询 `get_image()`：每 25ms 一次、最多 12 次（300ms） | 仍空 → 记「无画面帧」，进入下一尝试 |
| 3 | `stop()` 并校验 `CV_8UC3`、拷入 `bgr` 返回 | 类型异常 → 直接返回 `error`；3 次全新实例耗尽 → `ok=false` + 末次原因 |

已知缺陷与规避手段（缺陷均为 CV 手册与仓库现状的源码事实）：

| 已知缺陷 | 规避手段 |
|---|---|
| `start()` 先建线程后置 `m_running`，线程可能立即退出、`get_image()` 恒空（CV 手册登记的竞态）；`init()` 失败不回滚 `m_is_init`，同实例无法重试 | `start()` 后按 25ms×12 轮询等待再取图，空帧即视为该次尝试失败；每次尝试都新建实例，不二次 `init` |
| 仓库内没有前台窗口 API（全仓无 `GetForegroundWindow` 类调用） | 默认 `probe()` 恒返回空 + `error`，进程内只打一次 `_war`，不阻断轮转 |
| DXGI 每显示器复制会话上限 4 个；安全桌面 / RDP / 独占全屏拿不到帧 | 一律返回空 + `error` 交上层回灌，不做内部无限重试 |
| 用户增强 CV 截图或补上前台窗口 API 后 | **替换指引：只改 `src/AI/agent/perception_cv.cpp` 一个文件**（换 `grab_with_cv` 后端或改写 `default_foreground_prober::probe()`）；`perception.hpp`、上层工具与轮转引擎均不动 |

> ⚠️ 单次 `grab()` 是同步阻塞调用。现象：成功路径约几十毫秒，失败路径最坏约 4 秒（3 次尝试 × 300ms 轮询，且 `stop()` 要等捕获线程结束当前轮——重初始化失败时单轮含 1 秒 sleep）。规避：由 `screen_capture` 工具按需调用，不要放进高频循环。

> ⚠️ `_war` 的「一次性」是进程级静态状态。现象：多次工厂调用、多个实例共用同一条告警，进程重启后会再打一条。规避：判断是否调用过要看 `ok` / `error` 字段，不要数告警条数。

平台矩阵：

| 平台 | `make_default_screen_grabber()` | `make_default_foreground_prober()` | 依赖与实测 |
|---|---|---|---|
| Windows（MSVC x64） | 委托 `ScreenCapture` 抓整屏 | 恒空 + 一次性 `_war` | 链接需 `mylib_CV` + OpenCV；实测抓到 1920x1080 |
| 非 Windows | 恒空 + `error="屏幕抓取仅支持 Windows…"` | 恒空 + 一次性 `_war` | 无 CV / OpenCV 依赖；`_WIN32` 未定义编译实测通过 |
| 任意平台 | `perception.hpp` 可直接引入 | 同左 | 头文件零 CV、零平台、零 JSON |

## 6. 旧版兼容接口

无。

## 7. 完整示例

含全部所需 include，可直接编译（注入自实现只需 `mylib_ai_agent`；示例调了默认适配器，故另需 `mylib_CV` 与 OpenCV）：

```cpp
#include "AI/agent/perception.hpp"

#include <iostream>
#include <memory>

using namespace AI::agent;

// 宿主注入的假实现：接口是纯虚的，调用方只依赖抽象
class fake_grabber final : public screen_grabber {
public:
    ScreenImage grab() noexcept override {
        ScreenImage r;
        r.ok = true;
        r.width = r.height = 2;
        r.bgr.assign(2 * 2 * 3, 0x40); // 2x2 全 0x40 的 BGR 帧
        return r;
    }
};

class fake_prober final : public foreground_prober {
public:
    ForegroundWindow probe() noexcept override {
        ForegroundWindow r;
        r.ok = true;
        r.title = "记事本";
        r.pid = 1234;
        return r;
    }
};

int main() {
    // 1. 注入自实现：全程按抽象接口调用，可随时替换
    const auto a = std::make_shared<fake_grabber>()->grab();
    std::cout << "fake grab: ok=" << a.ok << " " << a.width << "x" << a.height
              << " bytes=" << a.bgr.size() << '\n';
    const auto b = std::make_shared<fake_prober>()->probe();
    std::cout << "fake probe: ok=" << b.ok << " title=" << b.title << " pid=" << b.pid << '\n';

    // 2. 默认前台适配器：恒空 + 一次性告警，重复调用不再打 _war
    const auto prober = make_default_foreground_prober();
    for (int i = 0; i < 3; ++i) {
        const auto f = prober->probe();
        std::cout << "default probe[" << i << "]: ok=" << f.ok << " error=" << f.error << '\n';
    }

    // 3. 默认屏幕适配器：Windows 委托 CV 截屏；失败返回空 + error，不抛异常
    const auto s = make_default_screen_grabber()->grab();
    std::cout << "default grab: ok=" << s.ok << " " << s.width << "x" << s.height
              << " bytes=" << s.bgr.size() << " error=" << s.error << '\n';
    return 0;
}
```

**实测输出**（方括号 ANSI 颜色码已剥除，`[51576]` / `[10156]` 为日志线程号，随运行变化）：

```text
fake grab: ok=1 2x2 bytes=12
fake probe: ok=1 title=记事本 pid=1234
[51576] |WAR|<AI_Agent_Perception>前台窗口查询未实现：仓库内没有前台窗口 API，焦点窗口恒为空；增强 CV 后替换 src/AI/agent/perception_cv.cpp 即可启用
default probe[0]: ok=0 error=前台窗口查询未实现：仓库内没有前台窗口 API
default probe[1]: ok=0 error=前台窗口查询未实现：仓库内没有前台窗口 API
default probe[2]: ok=0 error=前台窗口查询未实现：仓库内没有前台窗口 API
[51576] |INF|<CV_ScreenCapture> 初始化成功
[10156] |INF|<CV_ScreenCapture> 捕获线程启动
[10156] |INF|<CV_ScreenCapture> 捕获线程收到退出信息
[10156] |INF|<CV_ScreenCapture> 捕获线程退出
[51576] |INF|<CV_ScreenCapture> 捕获线程已停止
[51576] |INF|<CV_ScreenCapture> 未运行，不需要停止
default grab: ok=1 1920x1080 bytes=6220800 error=
```

> 示例已实测：本程序在 MSVC x64（`/std:c++20` `/EHsc` `/MD` `/utf-8`）下编译，链接 `mylib_ai_agent.lib`、`mylib_CV.lib`、`mylib_message.lib`、`mylib_file.lib` 与 `opencv_core4/opencv_imgproc4/opencv_highgui4` 后运行，输出与上方一致；三条 `default probe` 完全相同且告警仅一条，印证一次性 `_war`。同批另跑了一份断言程序，13 项全部通过：纯虚与 `noexcept` 编译期断言、fake 注入回传、默认 prober 三连调恒空 + 告警计数恒 1、默认 grabber 成功路径 `bgr.size()==w*h*3`（1920x1080 → 6220800 字节）、占满 4 个桌面复制会话强制出的失败路径（返回空 + 上方 `error` 文本且不抛异常）、释放会话后恢复成功；另以 `_WIN32` 未定义 + 桩头单独编译实现文件通过，预处理产物无 `screen_capture.h` / `cv::Mat` / `opencv2` 残留。

## 8. 常见问题

**宿主想用自己的截图或窗口查询实现怎么办？** 实现 `screen_grabber` / `foreground_prober` 后以 `std::shared_ptr` 交给上层，框架全程只认这两个抽象；不想改调用方时也可以直接改 `perception_cv.cpp` 里的默认实现。

**为什么默认拿不到焦点窗口？** 仓库内没有前台窗口 API，默认 `probe()` 恒返回 `ok=false` + `error` 并打一次 `_war`。这是能力缺口而非缺陷：增强 CV 之后只改 `perception_cv.cpp` 即可启用，此前上层拿到的焦点信息恒为空。

**`grab()` 会不会抛异常？** 不会。两个接口都声明 `noexcept`，实现对异常全路径捕获，失败统一折叠成 `ok=false` + `error` 文本，轮转不因感知失败中断。

**非 Windows 平台能编译吗？** 能。所有 CV / OpenCV 引用都在 `#ifdef _WIN32` 内，非 Windows 下默认屏幕适配器降级为恒失败实现，前台适配器行为与 Windows 一致。
