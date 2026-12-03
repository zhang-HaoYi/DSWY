# depth_backproject_cv 模块手册

> 模块文件：include/engine/core/depth_backproject_cv.h（header-only）
> 职责：CV 相机内参 CV::CameraIntrinsics 与 engine 反投影内参 engine::core::camera_intrinsics 的互转，以及用 CV 内参直接反投影的便捷重载
> 交叉链接：[depth_backproject.md](depth_backproject.md)（本适配的目标接口与坐标口径）、[../cv/camera/camera_base.md](../../cv/camera/camera_base.md)（CV 侧 CameraIntrinsics 的定义与深度单位）、验收测试 `tests/engine/test_depth_backproject_cv.cpp`（5 用例，见 §6.2）
> 引入任务：T7（方案 §6 T7「engine 适配头：depth_backproject_cv.h 与内参互转」；C8「engine 对 CV 零依赖」）

## 目录

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 完整示例](#6-完整示例)
- [7 常见问题](#7-常见问题)

## 1 模块定位

CV 分支的相机（双目 StereoCamera、RealSenseCamera）把内参暴露成 `CV::CameraIntrinsics`；engine 侧的点云反投影只认自己存量的 `engine::core::camera_intrinsics`。两者字段同构但类型完全不同名，直接把一个传给另一个编译不过。

本头就是这两者之间的转换层，只做三件事：

| 提供物 | 作用 |
|---|---|
| `to_engine_intrinsics` | CV 内参 → engine 内参 |
| `to_cv_intrinsics` | engine 内参 → CV 内参 |
| `backproject_depth`（CV 重载） | 直接用 CV 内参反投影，内部转一次后转调 [depth_backproject.md](depth_backproject.md) 的同名函数 |

**纯转换 + 纯转发**：不引入新状态、不做标定、不做单位换算。深度值的单位口径仍由 CV 侧相机决定（见 [../cv/camera/camera_base.md](../../cv/camera/camera_base.md) 的 `DepthUnit`），本头只搬内参。

## 2 引入方式与依赖

```cpp
#include "engine/core/depth_backproject_cv.h"   // 需要 glm 头路径；CV 在场时还需 opencv 头路径
```

| 情形 | 实际引入的依赖 | 可用接口 |
|---|---|---|
| CV 分支在场 | `depth_backproject.h` + `<CV/camera/camera_base.h>`（连带 opencv、windows.h 等） | 全部三个接口 |
| CV 分支缺席 | 仅 `depth_backproject.h` | 无转换函数；`camera_intrinsics` / `backproject_pixel` / `backproject_depth` 等 engine 基础接口照常可用 |

**header-only**，无链接产物。整个头的内容包在 `__has_include` 守卫里，CV 缺席时被完整裁掉，只剩第一行 include 的 `depth_backproject.h` 生效。

### 2.1 为什么用 `__has_include` 而不是 CMake 宏

C8 硬约束要求 engine 对 CV 零依赖。两种做法的差别：

| 做法 | 后果 |
|---|---|
| CMake 宏（如 `MYLIB_ENGINE_HAS_CV`） | engine 的构建脚本必须先探测 CV、再把宏 PUBLIC 传出去 ⇒ 构建期引入 engine → CV 的耦合，engine 单独构建时探测逻辑也要跟着跑 |
| `__has_include`（本头采用） | 判断发生在**编译到这一行时**，只看头文件搜索路径里有没有那个头。engine 的 CMake 一行不改，`DEPENDS` 列表里没有 CV；CV 在不在场完全由使用方的 include 路径决定 |

也就是说：宏方案把耦合放在构建期，`__has_include` 把它放在编译期且是**使用方**的选择。engine 库自身编出来的产物与 CV 是否存在无关。

### 2.2 为什么守卫目标是 `camera_base.h` 而不是 `realsense_camera.h`

守卫判据必须选「内参类型的准确归属地」。`CV::CameraIntrinsics` 定义在 `CV/camera/camera_base.h`，两个相机头都只是使用它：

| 候选守卫目标 | 评价 |
|---|---|
| `<CV/camera/camera_base.h>` | **采用**。内参类型的定义处，判据与所需类型一一对应 |
| `<CV/camera/realsense_camera.h>` | 不用。它不是内参类型的归属地，拿它当判据会让「只用到内参」的场景多拉一整包与内参无关的相机依赖 |

方案原稿曾写 `realsense_camera.h`，已在关键决策中改为 `camera_base.h`。

### 2.3 为什么不是 `operator=`

方案原稿写的是双向 `operator=`，**非成员形式实际不可行**，本轮已改为具名转换函数。原因是 C++ 标准的硬性规定：

> 赋值运算符必须是非静态成员函数（[over.ass]/1）。

非成员 `operator=` 一律非法。T7 质量轮实测（四种写法逐个试过）：在命名空间内定义 → `error C2801: "operator =" 必须是非静态成员`；挪到全局作用域 → 同样 C2801；写成类内 friend 定义 → 仍 C2801；从适配头给已闭合的类补成员 `operator=` → `error C2511`（成员函数未声明），物理上不可能。mingw g++ `-std=c++20` 同样报 must be a non-static member function，证明这是 [over.ass]/1 的标准行为而非 MSVC 特性。**MSVC 与 GCC 已实测同样拒绝；Clang 预期相同（本机未安装，未验证）。**

但要说清楚：`dst = src` 这个**语法**本身并非无解。质量轮实测确认存在三条合法路径，代价是三者**都必须修改存量 `include/engine/core/depth_backproject.h`**：

| 方案 | 是否可行 | 代价 |
|---|---|---|
| (a) engine 侧加转换构造函数 `camera_intrinsics(const CV::CameraIntrinsics&)` | 可行，`dst = src` 语法可用 | 必须改存量 `depth_backproject.h`，且该头必须看见 CV 类型 ⇒ 引入 CV 依赖；破坏聚合初始化（`{1000, 1002, ...}` 报 `error C2440`），与 (b) 同 |
| (b) 无约束模板转换构造函数 `template<class T> camera_intrinsics(const T&)` | 可编译，engine 头无需看见 CV 类型 | 破坏聚合初始化（`{1000, 1002, ...}` 报 `error C2440`） |
| (c) 成员模板 `operator=`：`template<class T> camera_intrinsics& operator=(const T&)` | 可行，聚合初始化保留 | 对任意含同名字段的类型静默接受（实测 `RobotArmPose` 被静默赋值，无任何诊断），失去约束力 |

三条路径的共同前提都是改动存量头，而本任务有两条硬约束：**不动存量**（`depth_backproject.h` 已被 `examples/Robot Control` 使用）与 **零依赖**（C8：engine 对 CV 零依赖，方案 (a) 会直接把 CV 头拉进 engine 存量头）。在两条硬约束同时成立的前提下，具名转换函数是唯一可行且正确的选择；它也比方案 (c) 更安全——显式调用、不存在对任意同构类型的静默劫持。

`to_engine_intrinsics` / `to_cv_intrinsics` 的逐字段拷贝语义与双向 `operator=` 完全等价，调用方写法从 `dst = src` 变成 `dst = to_engine_intrinsics(src)`。

## 3 类型定义

本头**不定义任何新类型**，只是两个既有类型之间的转换层：

```cpp
namespace CV {
struct CameraIntrinsics {           // 定义于 CV/camera/camera_base.h
    float fx = 0.0f;   // 焦距 x（像素）
    float fy = 0.0f;   // 焦距 y（像素）
    float cx = 0.0f;   // 主点 x（像素）
    float cy = 0.0f;   // 主点 y（像素）
    int   width = 0;   // 图像宽（像素）
    int   height = 0;  // 图像高（像素）
    bool valid() const;
};
}

namespace engine::core {
struct camera_intrinsics {          // 定义于 engine/core/depth_backproject.h
    float fx, fy, cx, cy;           // 同上，字段名与类型逐项一致
    int   width, height;
    bool valid() const;
};
}
```

### 3.1 两侧类型名不同是刻意的

| 侧 | 类型名 | 命名风格 | 依据 |
|---|---|---|---|
| CV | `CV::CameraIntrinsics` | 大驼峰 | 新建类型，按 STANDARDS §1.1 新增类型规范 |
| engine | `engine::core::camera_intrinsics` | 蛇形 | 存量类型，已被 `examples/Robot Control` 使用，按存量容忍原则不动 |

**不要为了对齐字段而把两个名字改成一致。** 改名 engine 侧会波及存量调用方，改名 CV 侧会违反新建类型的命名规范。

### 3.2 两侧字段契约

两个类型之间**没有共享声明**，字段一致性完全靠本头的转换函数与本节契约约束：

| 契约项 | 要求 |
|---|---|
| 字段名 | `fx` / `fy` / `cx` / `cy` / `width` / `height` 六项必须同名 |
| 字段类型 | 前四个 `float`，后两个 `int` |
| 字段顺序 | 必须一致（虽然逐字段拷贝不依赖顺序，但 memcpy 会） |
| 默认值 | 全部 0（`float` 为 `0.0f`） |
| `valid()` 语义 | `width > 0 && height > 0 && fx > 0.0f && fy > 0.0f` |

改动任一侧的结构体时必须同轮改另一侧，并跑 §6.2 的常驻测试（`test_depth_backproject_cv`，双向转换与往返用例会暴露漏拷的字段——前提是测试本身也同步补了断言）。

注意这条纪律**没有编译器兜底**：改结构体本身不会报错，只有「重命名」会让转换函数在下次编译时报 `error C2039`；**新增字段时必须手工补拷贝语句，否则目标侧静默为默认值 0**（见 §5.1 实测表与 §7）。

## 4 API 参考

全部接口在 `namespace engine::core` 内，且只在 CV 分支在场时存在。

| 函数 | 说明 |
|---|---|
| `camera_intrinsics to_engine_intrinsics(const CV::CameraIntrinsics& src)` | CV 内参 → engine 内参，逐字段拷贝 |
| `CV::CameraIntrinsics to_cv_intrinsics(const camera_intrinsics& src)` | engine 内参 → CV 内参，逐字段拷贝 |
| `std::vector<glm::vec3> backproject_depth(const CV::CameraIntrinsics& k, const float* depth, size_t count, float max_range = 0.0f, int stride_px = 1)` | 用 CV 内参直接反投影，内部转成 engine 内参后转调原重载 |

三个都是 `inline`，无 ODR 问题。

### 4.1 便捷重载与既有重载的关系

`backproject_depth` 有两个重载，靠第一个参数的类型区分：

| 重载 | 第一个参数 | 来源 |
|---|---|---|
| 原重载 | `const camera_intrinsics&` | [depth_backproject.md](depth_backproject.md) |
| 本头重载 | `const CV::CameraIntrinsics&` | 本页 |

两个类型之间**没有隐式转换**（转换只经具名函数，不是构造函数或转换运算符），所以重载解析不会歧义：传 `CV::CameraIntrinsics` 必定选中本头版本，传 `camera_intrinsics` 必定选中原版本。

本头重载的参数语义（`count` / `max_range` / `stride_px` 与无效值口径）与原重载**逐项相同**，因为它就是把参数原样转发。

## 5 行为详解

### 5.1 逐字段拷贝，不用 memcpy

```cpp
inline camera_intrinsics to_engine_intrinsics(const CV::CameraIntrinsics& src) {
    camera_intrinsics dst;
    dst.fx = src.fx;
    dst.fy = src.fy;
    dst.cx = src.cx;
    dst.cy = src.cy;
    dst.width = src.width;
    dst.height = src.height;
    return dst;
}
```

两侧是各自独立的类型，编译器不知道它们「同构」。如果改用 `memcpy`，两侧一旦漂移就是静默脏数据。至于「逐字段拷贝到底能拦住哪些漂移」，T7 质量轮用实测逐项钉死（MSVC 14.44 / C++20，改一侧结构体后重新编译转换函数）：

| 只改一侧的改动类型 | 逐字段拷贝的表现 | memcpy 的表现 |
|---|---|---|
| 字段重命名 | `error C2039` 硬失败（**唯一**能被编译器拦住的场景） | 布局不变，memcpy 仍正确；但字段名与语义脱钩，后续任何布局变动即静默错位 |
| 字段改类型（如 `float` → `int`） | 仅 `warning C4244`，随后静默截断（需 `/WX` 才拦） | 静默错位，产出脏数据 |
| 字段插入 | **编译通过，新字段被静默丢弃**：转换函数里没有对应赋值语句，目标侧保持默认值 0，无任何诊断 | 静默错位，产出脏数据 |
| 字段重排 | 不影响正确性（按名赋值，不依赖顺序；只有 memcpy 才依赖偏移） | 静默错位，产出脏数据 |

结论必须看清：**逐字段拷贝只在「重命名」时能硬失败**。插入字段时编译器不会提示——新字段没有拷贝语句，目标侧静默为默认值；类型变更只有告警，不开 `/WX` 就静默截断。这是本方案最实质的长期风险，只能靠「改结构体时同步改转换函数」的人工纪律兜住（见 §3.2 与 §7 的两条纪律）。

即便如此，逐字段拷贝仍明显优于 `memcpy`：插入 / 重排 / 改类型三条路径下 memcpy 静默错位，逐字段拷贝至少把重命名变成编译错误，且不存在类型双关、字节对齐与填充字节问题。性能上六个标量赋值，编译器会优化成与 memcpy 等价的几条 mov，没有实际代价。

### 5.2 缺席时的裁剪范围

`#if __has_include(<CV/camera/camera_base.h>)` 覆盖了从 `#include <CV/...>` 到命名空间结束的全部内容。CV 缺席时：

- 不会去 include 那个不存在的头（`__has_include` 为假，整块被预处理裁掉）；
- 不会引用 `CV::CameraIntrinsics`（未定义的名字不会出现在被保留的代码里）；
- 本头仍然可被 include，`depth_backproject.h` 的基础接口照常可用。

外层的 `#if defined(__has_include)` 是给不支持该运算符的老编译器的兜底：那种工具链下整个适配层直接裁掉，而不是编译报错。

### 5.3 依赖方向

```text
使用方 TU
└── engine/core/depth_backproject_cv.h
    ├── engine/core/depth_backproject.h   （无条件，engine 自己的头）
    └── CV/camera/camera_base.h           （有条件，仅在 __has_include 为真时）
```

反方向**不存在**：`depth_backproject.h` 不知道本头的存在，CV 侧任何头都不引用 engine。engine 库目标（`mylib_engine`）不编译本头也不需要它——它纯粹是使用方 TU 里的头文件。

## 6 完整示例

```cpp
#include "engine/core/depth_backproject_cv.h"

#include <cstdio>
#include <vector>

int main() {
    // ① CV 相机取到的内参（实际来自 StereoCamera::calibration() 或 RealSenseCamera::get_depth_intrinsics()）
    CV::CameraIntrinsics cv_k;
    cv_k.fx = 1000.0f;
    cv_k.fy = 1002.0f;
    cv_k.cx = 640.0f;
    cv_k.cy = 360.0f;
    cv_k.width = 1280;
    cv_k.height = 720;

    // ② 转成 engine 内参
    engine::core::camera_intrinsics ek = engine::core::to_engine_intrinsics(cv_k);
    std::printf("engine 内参：%.1f %.1f %.1f %.1f %dx%d\n",
                ek.fx, ek.fy, ek.cx, ek.cy, ek.width, ek.height);

    // ③ 反投影（可以直接用 CV 内参，不必先转）
    std::vector<float> depth(1280 * 720, 2.0f);          // 全 2 米
    const auto cloud = engine::core::backproject_depth(
        cv_k, depth.data(), depth.size(), 4.5f, 2);      // 4.5m 上限，隔点采样

    std::printf("点数 = %zu\n", cloud.size());
    if (!cloud.empty()) {
        std::printf("首点 = (%.4f, %.4f, %.4f)\n", cloud[0].x, cloud[0].y, cloud[0].z);
    }

    // ④ 反向转换（engine → CV，例如把 engine 侧算出的内参回填给 CV 相机）
    CV::CameraIntrinsics back = engine::core::to_cv_intrinsics(ek);
    std::printf("回转一致 = %d\n", back.width == cv_k.width && back.fx == cv_k.fx ? 1 : 0);
    return 0;
}
```

预期输出：

```text
engine 内参：1000.0 1002.0 640.0 360.0 1280x720
点数 = 230400
首点 = (-1.2800, -0.7186, 2.0000)
回转一致 = 1
```

核算：采样从像素 `(0, 0)` 起步（`stride_px = 2` 只隔点，不移起点），`z = 2.0` ⇒
`x = (0 - 640) × 2 / 1000 = -1.28`、`y = (0 - 360) × 2 / 1002 ≈ -0.71856`、`z = 2.0`。
点数 `(1280 / 2) × (720 / 2) = 640 × 360 = 230400`。

### 6.1 本轮实测证据

T7 实现轮用临时 TU 实测（CV 在场，MSVC 14.44 + vcpkg opencv/glm）：

```text
[1] CV 内参 valid=1 fx=1000.0 fy=1002.0 cx=640.0 cy=360.0 1280x720
[2] CV -> engine: fx=1000.0 fy=1002.0 cx=640.0 cy=360.0 1280x720 valid=1 => OK
[3] engine -> CV: fx=615.0 fy=616.0 cx=320.5 cy=240.5 640x480 valid=1 => OK
[4] 便捷重载: 点数=8 (期望 8) 首点=(-0.0200, 0.0000, 2.0000) => OK
[5] 两个重载结果一致: engine 版点数=8 CV 版点数=8 => OK
[6] max_range=5 过滤后点数=4 (期望 4) => OK
```

用例 ④–⑥ 用 4×2 小图：`fx = fy = 100`、`cx = 1`、`cy = 0`、`z = 2.0`，像素 `(0,0)` 得 `x = (0-1)×2/100 = -0.02`、`y = 0`、`z = 2.0`。

CV 缺席情形（编译命令行只给不含 CV 的 include 根）实测：

```text
CV 缺席：适配头 include 成功，engine 基础接口可用，点数=8 => OK
__has_include(<CV/camera/camera_base.h>) = 0 (期望 0) => OK
```

第二行由 `static_assert` 钉死守卫取值，证明走的确实是缺席分支而非碰巧编过。

### 6.2 常驻验收测试

上述临时 TU 的断言已固化为常驻测试 `tests/engine/test_depth_backproject_cv.cpp`（目标 `test_depth_backproject_cv`，5 用例，2026-12-02 实测 5/5 全绿、ctest #314）：

| 用例 | 钉住什么 |
|---|---|
| `adapter.to_engine_fields` | CV → engine 六个字段逐项搬运（非对称取值 fx=1000/fy=1002/cx=640.5/cy=360.5/1280×720） |
| `adapter.to_cv_fields` | engine → CV 六个字段逐项搬运（另换一组 615/616/320.5/240.5/640×480，防止两向拷贝互相掩盖） |
| `adapter.round_trip_fields` | CV → engine → CV 与原值逐位相等；engine → CV → engine 同样往返 |
| `adapter.convenience_overload_parity` | 便捷重载与 engine 重载同数据下点数与逐点坐标完全一致（钉死是转发而非递归），含 `max_range` / `stride_px` 转发与首点手算值 |
| `adapter.zero_intrinsics_no_dirty` | 全 0 内参 `valid()==false`，双向转换后仍全 0 不产生脏值；用它反投影得空点云 |

**链接面**：该测试 TU 需要 `CV::CameraIntrinsics`（定义在 `CV/camera/camera_base.h`）与 glm，故目标显式链接 `mylib_CV` 并补 `glm::glm`。C8「engine 对 CV 零依赖」只约束 `mylib_engine` 库目标本身（`src/engine/CMakeLists.txt` 的 `DEPENDS` 与源文件一行未改），不约束测试目标。目录归属仍按 STANDARDS §4.3「层级镜像 include/src」放 `tests/engine`——归属由被测单元决定，不由链接面决定。缺 glm 或 OpenCV 时脚本告警跳过该目标，不阻断全仓配置。

## 7 常见问题

**编译报「无法打开包括文件 CV/camera/camera_base.h」？** 本头的守卫保证不会去 include 一个不存在的头。若出现该错误，通常是使用方自己直接 include 了 CV 头而 include 路径没配好——与本头无关。检查 CMake 是否把仓库 `include/` 与 opencv 的 include 路径都加进了该目标。

**CV 缺席时找不到 `to_engine_intrinsics`？** 设计如此。CV 缺席时整个转换层被裁掉，只有 `depth_backproject.h` 的基础接口可用。需要转换函数就必须让 CV 头在 include 路径里。

**能不能用 `dst = src` 直接赋值？** 不能（本头没有提供该语法）。非成员 `operator=` 非法（[over.ass]/1，MSVC C2801 / GCC 同样拒绝）；要支持该语法需给 engine 侧加转换构造函数或成员模板 `operator=`，但那必须修改存量 `depth_backproject.h`，超出本任务边界（详见 §2.3）。用 `to_engine_intrinsics` / `to_cv_intrinsics`。

**变量名叫 `small` 编译不过？** `camera_base.h` 会连带引入 `windows.h`，其中的 `rpcndr.h` 把 `small` 定义成宏（展开为 `char`），`near` / `far` 同样是 Windows 宏。include 本头后，同 TU 里不要用 `small` / `near` / `far` 一类 Windows 宏名作标识符。`min` / `max` **不受影响**：`camera_base.h:21-23` 在 include `windows.h` 之前自己定义了 `NOMINMAX`，质量轮实测二者均非宏。

**新增了 `CameraIntrinsics` 的字段，为什么没有编译错误？** 因为两个类型是独立的，逐字段拷贝只在**字段重命名**时才会因名字对不上报 `error C2039`。**新增字段必须手工在 `to_engine_intrinsics` / `to_cv_intrinsics` 里补拷贝语句，否则新字段静默为默认值 0，无任何诊断**；字段改类型只有 `warning C4244` 后静默截断（需 `/WX` 才拦）；字段重排不影响正确性（按名赋值）。改结构体后请务必跑一遍双向转换用例，并同步 [../cv/camera/camera_base.md](../../cv/camera/camera_base.md) 与 [depth_backproject.md](depth_backproject.md) 两侧的字段表。

**点云方向不对？** 本头不做坐标变换，输出口径与 [depth_backproject.md](depth_backproject.md) 完全一致（ROS 相机光学系，`+X` 右、`+Y` 下、`+Z` 前）。转到机体系请看该页 §7。
