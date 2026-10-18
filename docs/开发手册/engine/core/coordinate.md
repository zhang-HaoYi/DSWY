# coordinate 开发手册

> 模块文件：`include/engine/core/coordinate.h`（声明 + 实现，全部实现内联在头文件中，无对应 `.cpp`）
> 职责：世界坐标、旋转与裁剪空间深度口径的唯一权威，提供轴常量、投影/视图矩阵、欧拉角换算与屏幕拾取换算。
> 交叉链接：[../README.md](../README.md)（engine 分支总览）、验收测试 `tests/engine/test_coordinate.cpp`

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

| 相邻模块 | 分工 | 与本模块的关系 |
|---|---|---|
| `rhi/scene/camera_node.h` | 场景相机 | 语义同款：`view = inverse(camera_world)`。符合性由 `tests/engine/test_coordinate.cpp` 的 `scene_camera_conformance` 套件对照 |
| `rhi/scene/transform_node.h` | 场景节点旋转 | 存在已知偏差：`set_rotation_euler` / `get_euler_angles` 采用「正偏航 = 向右转」并对 yaw 取反，与本文件约定相反。r1 仅记录不改动，场景层迁入引擎时由适配层统一 |
| 各渲染后端（OpenGL、DX12） | NDC 深度范围差异 | 差异只经 `clip_space` 注入到投影矩阵与深度换算，业务代码不自行分支 |

设计要点：

1. 口径唯一。轴向、欧拉角顺序、裁剪空间深度范围以本文件为唯一权威，其他模块引用这里的常量与换算函数，不各自定义。
2. 禁用全局宏。禁止用 `GLM_FORCE_DEPTH_ZERO_TO_ONE`、`GLM_FORCE_LEFT_HANDED` 之类宏改口径，它们会污染所有包含 glm 的编译单元。
3. 深度差异单点收敛。`opengl` 与 `directx12` 的差别只落在 `perspective` / `ortho` 的深度行和 `ndc_z_from_window_depth`，x/y/w 行两后端完全一致。
4. 无状态自包含。函数全部 `inline`，不缓存任何矩阵；逆矩阵由调用方计算后传入。

## 2. 引入方式与依赖

```cpp
#include <engine/core/coordinate.h>
```

头文件内部相对引入：

```text
coordinate.h
├── glm/glm.hpp → glm::vec3 / glm::vec4 / glm::mat4 基础类型
├── glm/gtc/matrix_transform.hpp → glm::rotate（euler_yxz_to_matrix 使用）
└── <cmath> → std::tan（perspective 使用）
```

| 依赖 | 来源 | 用途 |
|---|---|---|
| glm | vcpkg 包 `glm::glm`（`find_package(glm CONFIG)`） | 向量、矩阵类型与 `glm::rotate` |
| `<cmath>` | 工具链标准库 | `std::tan` |

链接目标：r1 仅头文件层，不建 `mylib_engine` 库 target。使用方把 `include/` 与 glm 头文件路径放进编译器可见范围即可；CMake 目标用 `target_link_libraries(<target> PRIVATE glm::glm)` 拿 glm 的 include 路径，做法与 `tests/engine/CMakeLists.txt` 一致。编译标准 C++20（仓库 `MYLIB_CXX_STANDARD`）；本文件自身至少要求 C++17（`inline constexpr` 变量）。

## 3. 类型定义

### 3.1 轴与基准常量

| 常量 | 类型 | 取值 | 含义 |
|---|---|---|---|
| `kUpAxis` | `glm::vec3` | `(0.0f, 1.0f, 0.0f)` | 世界上方向（重力反方向） |
| `kForwardAxis` | `glm::vec3` | `(0.0f, 0.0f, -1.0f)` | 相机/物体默认前向，面向屏幕内；`+Z` 朝屏幕外 |
| `kRightAxis` | `glm::vec3` | `(1.0f, 0.0f, 0.0f)` | 世界右方向；恒有 `kRightAxis × kUpAxis = +Z = -kForwardAxis` |

三者构成右手系：`+X` 向右、`+Y` 向上、`+Z` 朝屏幕外，单位为米。

### 3.2 enum class clip_space

```cpp
enum class clip_space {
    opengl,      ///< OpenGL 系：NDC z ∈ [-1, +1]
    directx12    ///< DirectX12 系：NDC z ∈ [0, +1]（Vulkan 深度同款但 y 反向，预留）
};
```

| 枚举值 | NDC z 范围 | 典型触发场景 |
|---|---|---|
| `opengl` | `[-1, +1]` | GL/GLFW 后端，与 `glm::perspective` / `glm::ortho` 默认行为逐位一致 |
| `directx12` | `[0, +1]` | D3D12 视口深度，0 为近、1 为远 |

> ⚠️ 枚举没有默认值，投影与反投影函数必须显式传入 `cs`。Vulkan 为预留后端（未启用），深度同 `[0, 1]` 但 NDC y 向下，接入时新增枚举值并在矩阵中做 Y 翻转或负视口，不得直接复用 `directx12`。

### 3.3 struct worldRay

```cpp
struct worldRay {
    glm::vec3 origin;     ///< 射线起点（近平面交点）
    glm::vec3 direction;  ///< 归一化方向（指向远平面）
};
```

| 字段 | 类型 | 说明 |
|---|---|---|
| `origin` | `glm::vec3` | 射线起点，落在视空间近平面上 |
| `direction` | `glm::vec3` | 归一化方向，指向远平面一侧 |

类型名保留源码原样 `worldRay`（与分支内其他 snake_case 标识符不同，引用时不要改写）。

本模块没有错误枚举，也没有对应的错误描述函数。全部函数不返回错误码、不抛异常，参数前置条件由调用方保证。

## 4. API 参考

### 4.1 投影矩阵

#### 4.1.1 perspective

```cpp
inline glm::mat4 perspective(float fovy_rad, float aspect, float znear, float zfar,
                             clip_space cs) {
```

| 参数 | 类型 | 说明 | 前置条件 |
|---|---|---|---|
| `fovy_rad` | `float` | 垂直视场角 | 弧度 |
| `aspect` | `float` | 宽高比（宽 / 高） | 大于 0 |
| `znear` | `float` | 近平面距离 | 大于 0 |
| `zfar` | `float` | 远平面距离 | 大于 `znear` |
| `cs` | `clip_space` | 目标后端裁剪空间，决定 NDC z 范围 | 取两个枚举值之一 |

返回值：右手系透视投影矩阵。失败值：无（参数非法时产出 `inf` / `NaN` 元素，见 §5.5）。

处理流程（与实现一致）：

1. 计算 `tan_half_fovy = std::tan(fovy_rad * 0.5f)`。
2. 以 `glm::mat4 m(0.0f)` 建零矩阵，写入 x 缩放 `m[0][0] = 1.0f / (aspect * tan_half_fovy)`、y 缩放 `m[1][1] = 1.0f / tan_half_fovy`、`m[2][3] = -1.0f`（即 `clip.w = -z_eye`，右手系判据）。
3. 按 `cs` 写深度行。`opengl`：`m[2][2] = -(zfar + znear) / (zfar - znear)`、`m[3][2] = -(2.0f * zfar * znear) / (zfar - znear)`，near 映射 -1、far 映射 +1。`directx12`：`m[2][2] = zfar / (znear - zfar)`、`m[3][2] = -(zfar * znear) / (zfar - znear)`，near 映射 0、far 映射 1。
4. 返回 `m`。

x/y/w 行与 `glm::perspective` 默认（右手系 + 深度 `[-1, 1]`）逐位对齐，两个 `cs` 分支只改深度行。

#### 4.1.2 ortho

```cpp
inline glm::mat4 ortho(float left, float right, float bottom, float top,
                       float znear, float zfar, clip_space cs) {
```

| 参数 | 类型 | 说明 | 前置条件 |
|---|---|---|---|
| `left` / `right` | `float` | 视空间左右裁剪面 | `right != left` |
| `bottom` / `top` | `float` | 视空间下上裁剪面 | `top != bottom` |
| `znear` / `zfar` | `float` | 近/远平面距离，沿 `-Z` 观察 | 大于 0，`zfar > znear` |
| `cs` | `clip_space` | 目标后端裁剪空间 | 取两个枚举值之一 |

返回值：右手系正交投影矩阵，`clip.w` 恒为 1。失败值：无。

处理流程（与实现一致）：

1. 以单位阵 `glm::mat4 m(1.0f)` 为底，写入 x/y 缩放 `m[0][0] = 2.0f / (right - left)`、`m[1][1] = 2.0f / (top - bottom)`，以及平移 `m[3][0] = -(right + left) / (right - left)`、`m[3][1] = -(top + bottom) / (top - bottom)`。
2. 按 `cs` 写深度行。`opengl`：`m[2][2] = -2.0f / (zfar - znear)`、`m[3][2] = -(zfar + znear) / (zfar - znear)`。`directx12`：`m[2][2] = -1.0f / (zfar - znear)`、`m[3][2] = -znear / (zfar - znear)`。
3. 返回 `m`。

`opengl` 分支与 `glm::ortho` 默认行为逐位一致；深度端点映射与 `perspective` 相同（near/far → 各自 `cs` 的两端）。

### 4.2 视图与旋转

#### 4.2.1 look_at

```cpp
inline glm::mat4 look_at(const glm::vec3& eye, const glm::vec3& target,
                         const glm::vec3& up = kUpAxis) {
```

| 参数 | 类型 | 说明 | 前置条件 |
|---|---|---|---|
| `eye` | `const glm::vec3&` | 相机世界位置 | 与 `target` 不重合 |
| `target` | `const glm::vec3&` | 观察目标点 | 同上 |
| `up` | `const glm::vec3&` | 世界上方向，默认 `kUpAxis` | 不与视线平行 |

返回值：视图矩阵，语义等于 `inverse(camera_world)`。失败值：无（退化输入产出 `NaN`，见 §5.5）。

处理流程（与实现一致）：

1. `f = glm::normalize(target - eye)`，世界前向。
2. `s = glm::normalize(glm::cross(f, up))`，世界右向（右手系）。
3. `u = glm::cross(s, f)`，修正后的上方向。
4. 以单位阵为底写入旋转部分（三行依次填 `s`、`u`、`-f`）与平移列（`-glm::dot(s, eye)`、`-glm::dot(u, eye)`、`glm::dot(f, eye)`）。
5. 返回矩阵。

视空间前向为 `-Z`：`eye` 处 `z = 0`，正前方一点的视空间 `z < 0`。相机默认姿态（`target = eye + kForwardAxis`，`up = kUpAxis`）产出单位阵。

#### 4.2.2 euler_yxz_to_matrix

```cpp
inline glm::mat4 euler_yxz_to_matrix(float yaw, float pitch, float roll) {
```

| 参数 | 类型 | 说明 | 前置条件 |
|---|---|---|---|
| `yaw` | `float` | 偏航，绕 Y | 弧度 |
| `pitch` | `float` | 俯仰，绕 X | 弧度 |
| `roll` | `float` | 滚转，绕 Z | 弧度 |

返回值：姿态矩阵 `R = R_y(yaw) · R_x(pitch) · R_z(roll)`。失败值：无。

处理流程（与实现一致）：

1. `r_y = glm::rotate(glm::mat4(1.0f), yaw, kUpAxis)`。
2. `r_x = glm::rotate(glm::mat4(1.0f), pitch, glm::vec3(1.0f, 0.0f, 0.0f))`。
3. `r_z = glm::rotate(glm::mat4(1.0f), roll, glm::vec3(0.0f, 0.0f, 1.0f))`。
4. 返回 `r_y * r_x * r_z`。

顺序固定 YXZ（内禀/随动轴）：先偏航绕局部 Y，再俯仰绕随动 X，最后滚转绕随动 Z；对列向量 `v` 有 `v' = R_y(yaw) · R_x(pitch) · R_z(roll) · v`，最先施加的旋转在最左。零角退化为单位阵。

> ⚠️ 欧拉角到矩阵的换算只走这个入口，业务代码禁止散写 `glm::rotate` 矩阵连乘，否则顺序与符号无从核对。

### 4.3 逆变换与拾取

正向链：`world →(view) eye →(proj) clip →(÷w) NDC →(视口) 屏幕像素`。反变换需要正向链的逆矩阵 `inverse(proj · view)`，由调用方计算后传入（与 `camera_node::get_inverse_view_projection_matrix` 同款）。

#### 4.3.1 ndc_z_from_window_depth

```cpp
inline float ndc_z_from_window_depth(float window_depth, clip_space cs) {
```

| 参数 | 类型 | 说明 | 前置条件 |
|---|---|---|---|
| `window_depth` | `float` | 窗口/帧缓冲深度 | 取值 `[0, 1]` |
| `cs` | `clip_space` | 换算口径 | 取两个枚举值之一 |

返回值：NDC z。`opengl` 返回 `window_depth * 2.0f - 1.0f`，其余（含 `directx12`）原样返回 `window_depth`。失败值：无。

处理流程（与实现一致）：单条三元表达式，`cs == clip_space::opengl` 为真走 `2d - 1`，为假走 `d`。

> ⚠️ 这里和 `perspective` / `ortho` 的 `switch` 行为不同：传入非法枚举值时 `switch` 两个分支都不命中，而本函数会落入 `directx12` 口径。不要靠传坏枚举做测试。

#### 4.3.2 unproject

```cpp
inline glm::vec3 unproject(const glm::vec3& ndc, const glm::mat4& inverse_view_proj) {
```

| 参数 | 类型 | 说明 | 前置条件 |
|---|---|---|---|
| `ndc` | `const glm::vec3&` | 裁剪空间归一化坐标 | z 已按目标 `cs` 换算 |
| `inverse_view_proj` | `const glm::mat4&` | `inverse(proj · view)`，调用方传入 | 可逆 |

返回值：世界坐标。失败值：无（`world.w == 0` 时除零产出 `inf` / `NaN`）。

处理流程（与实现一致）：

1. `world = inverse_view_proj * glm::vec4(ndc, 1.0f)`。
2. 返回 `glm::vec3(world) / world.w`。

#### 4.3.3 unproject_screen

```cpp
inline glm::vec3 unproject_screen(const glm::vec3& screen_pos, const glm::vec4& viewport,
                                  const glm::mat4& inverse_view_proj, clip_space cs) {
```

| 参数 | 类型 | 说明 | 前置条件 |
|---|---|---|---|
| `screen_pos` | `const glm::vec3&` | x,y 为像素；z 为窗口深度 `[0, 1]` | 屏幕口径见下 |
| `viewport` | `const glm::vec4&` | 视口 `(x, y, width, height)`，与 `screen_pos` 同口径 | `width`、`height` 非 0 |
| `inverse_view_proj` | `const glm::mat4&` | `inverse(proj · view)` | 可逆 |
| `cs` | `clip_space` | 决定窗口深度到 NDC z 的换算 | 取两个枚举值之一 |

屏幕约定：原点左上、`+y` 向下，与窗口系统和 `sw_framebuffer` 的像素口径一致。全屏视口即 `(0, 0, w, h)`。

返回值：世界坐标。失败值：无（视口宽高为 0 时除零，见 §5.5）。

处理流程（与实现一致）：

1. `ndc_x = (screen_pos.x - viewport.x) / viewport.z * 2.0f - 1.0f`。
2. `ndc_y = 1.0f - (screen_pos.y - viewport.y) / viewport.w * 2.0f`（屏幕 y 向下，换算成 NDC y 向上）。
3. `ndc_z = ndc_z_from_window_depth(screen_pos.z, cs)`。
4. 返回 `unproject(glm::vec3(ndc_x, ndc_y, ndc_z), inverse_view_proj)`。

> ⚠️ GL 后端拿到的窗口坐标原点在左下、`+y` 向上，传入前必须翻转 y：`y' = fb_height - 1 - y`。本函数不做这步翻转。

#### 4.3.4 screen_to_ray

```cpp
inline worldRay screen_to_ray(const glm::vec2& screen_xy, const glm::vec4& viewport,
                              const glm::mat4& inverse_view_proj, clip_space cs) {
```

| 参数 | 类型 | 说明 | 前置条件 |
|---|---|---|---|
| `screen_xy` | `const glm::vec2&` | 像素坐标 | 原点左上、`+y` 向下，同 `unproject_screen` |
| `viewport` | `const glm::vec4&` | 视口 `(x, y, width, height)` | `width`、`height` 非 0 |
| `inverse_view_proj` | `const glm::mat4&` | `inverse(proj · view)` | 可逆 |
| `cs` | `clip_space` | 深度换算口径 | 取两个枚举值之一 |

返回值：`worldRay`，`origin` 为近平面交点，`direction` 为归一化方向指向远平面。失败值：无。

处理流程（与实现一致）：

1. `near_point = unproject_screen(glm::vec3(screen_xy, 0.0f), viewport, inverse_view_proj, cs)`。
2. `far_point = unproject_screen(glm::vec3(screen_xy, 1.0f), viewport, inverse_view_proj, cs)`。
3. 返回 `{near_point, glm::normalize(far_point - near_point)}`。

窗口深度取 0 与 1，在两种 `cs` 下都分别落在近平面与远平面上。

## 5. 行为详解

### 5.1 深度口径对照

| `clip_space` | NDC z 范围 | 窗口深度 0 → | 窗口深度 1 → | 换算 |
|---|---|---|---|---|
| `opengl` | `[-1, +1]` | -1（近平面） | +1（远平面） | `ndc_z = 2d - 1` |
| `directx12` | `[0, +1]` | 0（近平面） | 1（远平面） | `ndc_z = d` |
| Vulkan（预留，未启用） | `[0, +1]`，NDC y 向下 | 0 | 1 | 接入时新增枚举值 |

x/y 口径两后端相同：NDC `x, y ∈ [-1, 1]` 且 `+y` 指向屏幕上方，投影矩阵不做 Y 翻转。GL 与 D3D 的真实差异在窗口/纹素行序（GL 原点左下、D3D 原点左上），属上屏/读回阶段职责。Vulkan 的 NDC y 反向要等接入时在矩阵里处理。

### 5.2 屏幕与视口口径

| 空间 | x/y 范围 | y 方向 | 原点 |
|---|---|---|---|
| NDC | `[-1, 1]` | 向上 | 中心 |
| 屏幕像素 / 视口 | 像素 | 向下 | 左上 |
| GL 窗口坐标 | 像素 | 向上 | 左下（传入 `unproject_screen` 前手动翻转 y） |

### 5.3 旋转语义

| 项 | 约定 |
|---|---|
| 正方向 | 右手定则：从轴正方向看向原点，逆时针为正 |
| 偏航 yaw | 相机朝 `-Z` 时，正偏航把视线转向 `-X`（向左） |
| 俯仰 pitch | 正俯仰向上看 |
| 欧拉角顺序 | YXZ 内禀：`R = R_y(yaw) · R_x(pitch) · R_z(roll)` |
| 单位 | 世界单位米；`yaw` / `pitch` / `roll` 为弧度；对外角度接口在调用处注明度/弧度 |

已知偏差：`rhi/scene/transform_node.h` 的 `set_rotation_euler` / `get_euler_angles` 用游戏惯例「正偏航 = 向右转」并对 yaw 分量取反，与本节约定相反。r1 只记录不改动 rhi，场景层迁入引擎时由适配层统一换算。

### 5.4 并发与内存

全部函数是 `inline` 纯函数，入参为值或常量引用，无全局状态、无堆分配、无 IO。多线程并发调用安全，前提是每个线程持有各自的矩阵与向量。

### 5.5 边界行为

实现不校验参数，下表列出非法输入的实际产出，调用方需自行保证前置条件。

| 输入 | 实际行为 |
|---|---|
| `fovy_rad = 0` | `std::tan(0)` 作除数，`perspective` 的 `m[0][0]` / `m[1][1]` 为 `inf` |
| `aspect = 0` | `perspective` 的 `m[0][0]` 为 `inf` |
| `znear ≤ 0` 或 `zfar ≤ znear` | 深度行除零或深度映射错误，不报错 |
| `left == right` 或 `bottom == top` | `ortho` 对应缩放/平移项除零 |
| `cs` 传入非法枚举值（如 `static_cast`） | `perspective` 的 `switch` 无 default：深度行保持 0；`ortho` 深度行保持单位阵值（`m[2][2] = 1`）；`ndc_z_from_window_depth` 落入 `directx12` 分支 |
| `eye == target` 或 `up` 与视线平行 | `look_at` 的 `normalize` 得到零向量，输出含 `NaN` |
| `viewport.z` 或 `viewport.w` 为 0 | `unproject_screen` / `screen_to_ray` 除零 |
| `inverse_view_proj` 变换后 `w == 0` | `unproject` 除零 |

> ⚠️ 本模块没有任何失败返回值。调用端不要写 `if (perspective(...))` 这类判断，也不要指望异常兜底；参数合法性在调用处保证。

## 6. 旧版兼容接口

无。engine 坐标层 r1 为新定稿模块，未提供 deprecated 接口。

## 7. 完整示例

三个示例均已在 Windows（g++ 15.2、C++20、glm 头文件）编译运行，输出为实测值。

### 7.1 透视投影与两后端深度差异

```cpp
#include <engine/core/coordinate.h>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>

int main() {
    using engine::core::clip_space;

    // ① 同一组相机参数，分别按 opengl / directx12 建投影
    const glm::mat4 proj_gl =
        engine::core::perspective(glm::radians(60.0f), 16.0f / 9.0f, 0.1f, 100.0f,
                                  clip_space::opengl);
    const glm::mat4 proj_dx =
        engine::core::perspective(glm::radians(60.0f), 16.0f / 9.0f, 0.1f, 100.0f,
                                  clip_space::directx12);

    // ② 相机站在 (0, 0, 5) 朝原点看
    const glm::mat4 view = engine::core::look_at(glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f));

    // ③ 同一个世界点，两后端下的 NDC 深度不同
    const glm::vec4 v{0.0f, 0.0f, 0.0f, 1.0f};
    const glm::vec4 clip_gl = proj_gl * view * v;
    const glm::vec4 clip_dx = proj_dx * view * v;
    std::cout << "opengl ndc.z    = " << clip_gl.z / clip_gl.w << "\n";
    std::cout << "directx12 ndc.z = " << clip_dx.z / clip_dx.w << "\n";
    std::cout << "clip.w > 0      = " << (clip_gl.w > 0.0f ? "true" : "false") << "\n";
    return 0;
}
```

预期输出：

```text
opengl ndc.z    = 0.961962
directx12 ndc.z = 0.980981
clip.w > 0      = true
```

`clip.w > 0` 是右手系判据：视空间前向点的 `w = -z_eye` 必为正。

### 7.2 屏幕像素拾取回世界坐标

```cpp
#include <engine/core/coordinate.h>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>

int main() {
    using engine::core::clip_space;
    const clip_space cs = clip_space::opengl;

    // ① 逆矩阵由调用方准备：inverse(proj · view)
    const glm::mat4 proj = engine::core::perspective(glm::radians(60.0f), 4.0f / 3.0f, 0.1f, 100.0f, cs);
    const glm::mat4 view = engine::core::look_at(glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f));
    const glm::mat4 inv_vp = glm::inverse(proj * view);

    // ② 屏幕像素 (200, 150) 处读到窗口深度 0.5
    const glm::vec4 viewport(0.0f, 0.0f, 800.0f, 600.0f);
    const glm::vec3 screen_pos(200.0f, 150.0f, 0.5f);

    // ③ 换算回世界坐标
    const glm::vec3 world = engine::core::unproject_screen(screen_pos, viewport, inv_vp, cs);
    std::cout << "world = (" << world.x << ", " << world.y << ", " << world.z << ")\n";
    return 0;
}
```

预期输出：

```text
world = (-0.0769031, 0.0576773, 4.8002)
```

### 7.3 拾取射线与口径选择范式

```cpp
#include <engine/core/coordinate.h>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>

const char* depth_range_text(engine::core::clip_space cs) {
    switch (cs) {
        case engine::core::clip_space::opengl:    return "NDC z in [-1, +1]";
        case engine::core::clip_space::directx12: return "NDC z in [0, +1]";
    }
    return "unknown clip_space";  // 枚举扩容兜底，勿省略
}

int main() {
    using engine::core::clip_space;
    const clip_space cs = clip_space::directx12;
    std::cout << depth_range_text(cs) << "\n";

    // ① 相机与逆矩阵
    const glm::mat4 proj = engine::core::perspective(glm::radians(45.0f), 1.0f, 0.1f, 50.0f, cs);
    const glm::mat4 view = engine::core::look_at(glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f));
    const glm::mat4 inv_vp = glm::inverse(proj * view);
    const glm::vec4 viewport(0.0f, 0.0f, 800.0f, 600.0f);

    // ② 屏幕中心像素 → 世界射线
    const engine::core::worldRay ray = engine::core::screen_to_ray(
        glm::vec2(400.0f, 300.0f), viewport, inv_vp, cs);

    std::cout << "origin    = (" << ray.origin.x << ", " << ray.origin.y << ", " << ray.origin.z << ")\n";
    std::cout << "direction = (" << ray.direction.x << ", " << ray.direction.y << ", " << ray.direction.z << ")\n";
    return 0;
}
```

预期输出：

```text
NDC z in [0, +1]
origin    = (0, 0, 4.9)
direction = (0, 0, -1)
```

`origin` 的 z 为 4.9，等于相机距离 5 减去近平面 0.1，即射线起点落在近平面上。自己写 `switch (cs)` 时保留兜底分支：枚举将来接 Vulkan 时会扩容，漏掉分支比写错更难查。

## 8. 常见问题

**能不能用 `GLM_FORCE_DEPTH_ZERO_TO_ONE` 让 glm 直接输出 DX12 口径？** 不能。该宏改的是编译单元内所有 glm 投影函数的行为，凡是包含 glm 的翻译单元都会被波及，属源码注释里的禁止项。正确写法是把 `clip_space::directx12` 传给本模块的 `perspective` / `ortho`。

**`glm::perspective` 和本模块的 `perspective` 能混用吗？** `opengl` 口径下两者逐位一致（`tests/engine/test_coordinate.cpp` 的 `projection_opengl` 用例逐元素对照）。`directx12` 口径必须用本模块版本，glm 默认输出深度 `[-1, 1]`，与 D3D 视口的 `[0, 1]` 不符。

**`unproject_screen` 传入 GL 窗口坐标要注意什么？** 本函数约定屏幕原点左上、`+y` 向下。GL 后端拿到的窗口坐标原点左下，直接传会得到镜像结果，先做 `y' = fb_height - 1 - y` 再传。

**`unproject` 会校验 NDC 在视锥内吗？** 不会。它只做 `inverse_view_proj * (ndc, 1)` 再除 `w`，点在视锥内外都返回数值。z 分量必须事先按目标 `cs` 换算好，换算入口是 `ndc_z_from_window_depth`。

**`worldRay` 为什么不是 snake_case？** 这是源码里的原定名，手册按「逐字抄源码」的规则保留。调用时照写 `engine::core::worldRay`。
