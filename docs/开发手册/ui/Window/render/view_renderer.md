# view_renderer 模块手册

> 模块文件：include/UI/Window/render/view_renderer.h（header-only，**需 OpenGL 4.6 + GLEW**）
> 职责：3D 视图图层渲染件族的 GL 绘制实现（渲染件族·绘制面）
> 交叉链接：[README.md](README.md)、[layer_state.md](layer_state.md)、[view_scene_data.md](view_scene_data.md)、[../adapter/opengl_window_adapter.md](../adapter/opengl_window_adapter.md)（帧流程）、[../../../engine/core/orbit_camera.md](../../../engine/core/orbit_camera.md)（提供 mvp）
> 引入任务：T4（方案 §4.3 渲染件族）

## 1 模块定位

按 `layer_state` 的开关，把 `view_scene_data` 画成九类图层（网格地面 / 地图伪彩 / costmap / 深度图 / 路径 / 激光 / 点云 / TF 轴 / 机器人网格）。单个着色器程序 + 单个动态 VBO，按图元类型分三批提交（三角面 / 线 / 点）。

## 2 引入方式与依赖

```cpp
#include "UI/Window/render/view_renderer.h"    // 引入 <GL/glew.h>
```

- **header-only，但只有链接了 OpenGL/GLEW 的目标才应包含本头**（ui_core 本体不引入，故不影响其它消费者的链接面）。
- 必须在 `opengl_window_adapter` 的 `begin_3d_scene() … end_3d_scene()` 段内调用（上下文已 make_current、深度测试已开）。
- 不依赖 engine、不依赖任何控件；与 uiCanvasBridge 模式 A（ui 批恒空）互不干扰。

## 3 API 参考

| 函数 | 说明 |
|---|---|
| `bool init()` | 编译着色器 + 建 VAO/VBO（惰性；在 3D 段内首调）。失败返回 false，可重复调用重试 |
| `void render(const view_scene_data& d, const layer_state& ls, const float mvp[16])` | 画一帧；`mvp` = **列主序** 16 float（`proj · view`） |
| `void destroy()` | 释放 GL 对象（上下文仍 current 时调用） |
| `void abandon()` | 上下文已随窗口销毁：只丢句柄、不碰 GL |
| `bool ready() const` | 是否已初始化成功 |

## 4 绘制契约

1. 调用方负责 `glViewport`、`glClear(GL_DEPTH_BUFFER_BIT)`（`begin_frame` **只清颜色**，不清深度 —— 不清的话第二帧起所有图层被深度测试剔除，T4 实测坑）。
2. 绘制顺序按 `view_layer` 枚举序：grid → map → costmap → depth → path → laser → pointcloud → tf → robot；`render()` 内部按 **三角面 → 线 → 点** 三批提交。
3. `render()` 自己开/恢复 `GL_BLEND`（`SRC_ALPHA / ONE_MINUS_SRC_ALPHA`），不改深度测试与视口；各平面图层用 `alpha` 与 **z 偏移分层**（z 越大越靠近相机侧）避免 z-fighting：map `0.00` → costmap `0.02` → **grid `0.025`（P4：网格线须抬到 map/costmap 之上，否则与地图栅格同处 z=0 被 `GL_LESS` 整片剔除）** → path `0.03` → depth `0.04` → **TF 整组 `+0.05`（P4：X/Y 轴与地图/costmap 同深度只剩 Z 轴可见）**；机器人网格(≤0.37)仍正常遮挡 TF 轴线。
4. 点尺寸按图层给（`laser.size` / `cloud.size` → `gl_PointSize` uniform）。
5. 只读数据与状态，不持有相机（mvp 由调用方给）——因此与 engine 相机无耦合。

## 5 最小示例

```cpp
ui::render::view_renderer r;
if (!r.ready()) r.init();
glViewport(gx, gy, gw, gh);
glClear(GL_DEPTH_BUFFER_BIT);
const glm::mat4 mvp = cam.view_proj(float(gw) / float(gh));
float f[16]; for (int i = 0; i < 16; ++i) f[i] = (&mvp[0][0])[i];
r.render(data, layers, f);
```

完整装配见 `examples/Robot Control/src/view/scene_view.h`。

## 6 实测证据（examples/Robot Control `--smoke`）

- 日志 `logs/t4fix1_smoke.log`（修复轮 1，72 面资产）：`[view] ready layers=9 robot_triangles=72 stl_error=none`；实现轮 `logs/t4_smoke.log` 为 36 面旧资产的历史记录。
- 截图 `logs/t4fix1_view.png`：九类图层同帧呈现 —— 网格地面（含红/绿轴高亮）、蓝色地图 quad（红色外墙带）、灰色未知区、蓝色路径折线、黄色激光弧、青色点云、机器人 STL 网格、彩虹深度图 quad、TF 三色轴。
- P4 取证（修复轮 2，`logs/t4fix2_view.png`，Pillow 像素定量）：TF X 轴 `(242,64,64)` **0 → 20 px**、Y 轴 `(64,229,89)` **0 → 19 px**（Z 轴 15 px 不变）；地图四边形内网格线（色 `(61,76,92)`）**0 → 300 px（全量）/ 215 px（严格口径）**，
  图层计数 path/laser/cloud/robot/tf_z 无回归（九类同帧）。⚠️ 此处的 px 数为 2026-11-28
  按 §6.1 统一口径复算后的值，**不是**历史文本里的 956 —— 956 无法复现，成因见 §6.1。

### 6.1 网格像素口径（2026-11-28 统一，替换此前并存的两个不一致数值）

本手册此前并存两个不一致的实测值（**956** 与 **860**）。本轮在同一张
`logs/t4fix2_view.png` 上复算，两个值都无法复现，原因是口径未写清：地图立柱四边形
（`(53,76,125)`，bbox `x 719..874 / y 302..454`，面积 23868 px）内的网格线只有
**300 px**，而 `(61,76,92)` 这个色值在全帧共出现 **12383 px**（其中绝大部分是中央 3D
视口 x 230..959 / y 106..773 范围内的地面网格，不是地图四边形内部的线）。
「记了多少 px」取决于量的是哪个区域。

**统一定义与真值**（此后一律按此口径，不再并存）：

| 口径 | 区域 | 色值 | 真值 |
|---|---|---|---|
| 地图四边形内网格线（全量） | 四边形 bbox 内 | `(61,76,92)` | **300 px** |
| 地图四边形内网格线（严格，距四边 >8px） | 四边形 bbox 内缩 8px | `(61,76,92)` | **215 px** |
| 中央 3D 视口地面网格（全量） | x 230..959 / y 106..773 | `(61,76,92)` | **12383 px** |

本轮根因修复后（`%TEMP%\uirhi_batch\before_view.png` / `after_view.png`）同口径复测：
地图四边形内网格线全量 **213 px**、严格 **165 px**，与修复前同一量级，
说明裁剪修复未影响 3D 图层的绘制范围。色值容差 ±12 内计数不变，
因此该口径对色偏不敏感。

> 取证脚本口径：`map_c = (53,76,125)` 取 bbox；仅在该 bbox 内统计 `(61,76,92)`；
> 「严格」= 排除距 bbox 四边 ≤8px 的像素。**不要**用全帧计数冒充四边形内计数。

## 7 常见问题

**画面全空？** 依次查：①是否在 `begin_3d_scene` 段内；②是否清了深度缓冲；③`init()` 是否成功（着色器编译失败返回 false）；④`mvp` 是否列主序、aspect 是否用视口宽高。

**UI 被画进 3D 视口 / 缩放一圈？** `glViewport` 被 3D 段改过，**结束 3D 后必须还原全窗口视口**再画 UI（`glViewport(0,0,w,h)`），见 opengl_window_adapter 手册帧流程。

**文字渲染成方框？** 与本模块无关：SDL2 字体无非 ASCII/emoji 字形，界面可见文本请用 ASCII（见 [../README.md](../README.md)）。
