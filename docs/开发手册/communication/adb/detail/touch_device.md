# communication / adb detail/touch_device 开发手册

> 模块文件：声明 `include/communication/adb/detail/touch_device.hpp`，实现 `src/communication/adb/detail/touch_device.cpp`
> 命名空间：`comm::adb::detail`（detail 符号跨 TU/单测使用，以 `DSWY_API` 导出，非对外承诺 API）
> 职责：触摸设备与屏幕几何的发现/解析/坐标映射（纯解析函数 + 可注入命令执行，便于离线单测）。
> 交叉：调用方 [../touch_input.md](../touch_input.md)、事件编码 [touch_encoder.md](./touch_encoder.md)、rotation 复用 [ui_xml.md](./ui_xml.md)。

## 1. 模块定位

解析函数（`parse_*`/`map_*`/`compute_logical_size`）无外部依赖，可离线单测；发现函数（`discover_*`）经可注入的 `touch_exec` 跑设备命令（`getevent -pl`/`wm size`/`wm density`/`dumpsys`）。

## 2. 类型定义

### 2.1 touch_exec_result / touch_exec

`touch_exec_result`：`exit_code/out（stdout，\r 已归一）/err（stderr 摘要）`。
`touch_exec` = `function<adb_result<touch_exec_result>(const vector<string>& argv)>`——逐个参数转义后交给 adb shell。

### 2.2 touch_raw_range

`min/max`（int，ABS_MT_POSITION_X/Y 闭区间范围）。

### 2.3 touch_device_info

| 字段 | 说明 |
|---|---|
| `node` | `/dev/input/eventN` |
| `name` | 设备名 |
| `x/y` | ABS_MT_POSITION_X/Y raw 范围 |
| `max_slot` | ABS_MT_SLOT 最大值（0=单指/未声明） |
| `has_mt` | 是否含 ABS_MT_POSITION_X/Y |
| `direct_prop` | 是否有 INPUT_PROP_DIRECT（触摸屏特征） |
| `valid()` | `!node.empty() && x.max>x.min && y.max>y.min` |

### 2.4 touch_screen_info

`panel_width/panel_height`（自然朝向）、`logical_width/logical_height`（按 rotation 换算）、`rotation`（0/90/180/270）、`density`、`rotation_source`。`valid()` 要求 panel 与 logical 尺寸均 >0。

### 2.5 touch_geometry

`{touch_device_info device; touch_screen_info screen;}`，`valid()` 二者皆可。

## 3. API 参考（解析）

```cpp
bool parse_getevent_devices(const std::string& text, std::vector<touch_device_info>& out);
adb_result<touch_device_info> select_touch_device(const std::vector<touch_device_info>& devices);
bool parse_wm_size(const std::string& text, int& width, int& height);
bool parse_wm_density(const std::string& text, int& density);
int  parse_surface_orientation(const std::string& text);
int  rotation_from_display_cur(const std::string& text, int panel_width, int panel_height);
void compute_logical_size(touch_screen_info& screen);
```

| 函数 | 规则（与实现一致） |
|---|---|
| `parse_getevent_devices` | 解析 `getevent -pl`（可含 stderr 噪声）；追加含非 MT 设备块；至少一块返回 true |
| `select_touch_device` | 选择顺序：含 ABS_MT_POSITION_X/Y 且 INPUT_PROP_DIRECT → 含 MT 能力 → 无；无命中 `device_not_found` |
| `parse_wm_size` | `Physical size: WxH`，可选 `Override size: WxH`（**优先 Override**） |
| `parse_wm_density` | `Physical density: N` |
| `parse_surface_orientation` | `dumpsys input` 的 SurfaceOrientation → 0/1/2/3，未找到 -1 |
| `rotation_from_display_cur` | `dumpsys window displays` 的 `cur=WxH` → 0/90（**无法区分 90 与 270**），未找到 -1 |
| `compute_logical_size` | 按 rotation 计算逻辑尺寸（90/270 时 panel 与 logical 互换） |

## 4. API 参考（发现，经 touch_exec）

```cpp
adb_result<touch_device_info> discover_touch_device(const touch_exec& exec);  // 一次 getevent -pl
adb_result<touch_screen_info> discover_screen_geometry(const touch_exec& exec, int rotation_override);
```

`discover_screen_geometry`：`wm size` + `wm density` + rotation 探测（`rotation_override`：-1=自动，0/90/180/270=强制）；`wm size` 解析失败返回能力错误。

## 5. 坐标映射

```cpp
int map_panel_to_raw(double panel_value, int panel_span, const touch_raw_range& range);
void map_logical_to_raw(const touch_geometry& geo, double x, double y, int& raw_x, int& raw_y);
std::function<void(double,double,int&,int&)> make_point_mapper(const touch_geometry& geo);
```

`map_panel_to_raw`：`raw = min + round(panel_value*(max-min+1)/panel_span)`，钳到 `[min,max]`；`panel_span<=0` 返回 `range.min`。
`map_logical_to_raw`：逻辑坐标（当前朝向，左上原点，越界先钳到逻辑显示范围）→ raw（钳到设备范围）。
`make_point_mapper`：捕获几何快照生成映射闭包，接线到 `plan_sendevent_gesture`（touch_encoder.md）。

> ⚠️ **rotation 90 与 270 无法仅凭 `cur=WxH` 区分**：退路 `rotation_from_display_cur` 只给 0/90；优先用 `dumpsys input` 的 SurfaceOrientation，或显式 `rotation_override`。
>
> ⚠️ **`select_touch_device` 偏好 DIRECT+MT**：多触摸设备时选 INPUT_PROP_DIRECT 且含 MT 轴的；非 MT/无 DIRECT 仅作退化候选。

## 6. 完整示例（离线）

```cpp
std::vector<comm::adb::detail::touch_device_info> devs;
comm::adb::detail::parse_getevent_devices(getevent_text, devs);
auto dev = comm::adb::detail::select_touch_device(devs);   // adb_result<touch_device_info>
int rx, ry;
// 已知 geo 时：
comm::adb::detail::map_logical_to_raw(geo, 540.0, 960.0, rx, ry);
```
