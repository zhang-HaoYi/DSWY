# 节点发现、视图人工绑定与格式不匹配防护

> 适用范围：examples/Robot Control/main.cpp、examples/Robot Control/src/net/data_bridge.h、examples/Robot Control/src/net/node_registry.h、examples/Robot Control/src/view/view_format.h、examples/Robot Control/src/view/image_view_renderer.h、examples/Robot Control/src/ui/five_zone_ui.h
> 模块文件：include/UI/Window/control/model/popup.h、include/UI/Window/render/view_renderer.h
> 职责：仿 ROS 不默认订阅相机节点，主程序汇集已知节点并人工绑定视图与话题，中央区切换 3D / 深度 / RGB 单视图，格式不匹配经库弹窗报错且不崩溃。
> 交叉：[STANDARDS.md](../../../../STANDARDS.md)、[README.md](./README.md)、[dual_rgb_pipeline.md](./dual_rgb_pipeline.md)、[../ui/Window/control/model/popup.md](../../ui/Window/control/model/popup.md)。

## 目录

- [1 最小开始](#1-最小开始)
- [2 节点清单汇集](#2-节点清单汇集)
- [3 默认订阅与动态绑定](#3-默认订阅与动态绑定)
- [4 单视图切换与 RHI 渲染](#4-单视图切换与-rhi-渲染)
- [5 格式校验与弹窗](#5-格式校验与弹窗)
- [6 文件与测试清单](#6-文件与测试清单)
- [7 易错点](#7-易错点)

## 1 最小开始

| 步骤 | 命令或操作 | 预期 |
|---|---|---|
| 1 | `cmake --build build --config Release --target robot_control test_robot_dynamic_binding` | 构建通过 |
| 2 | `ctest --test-dir build -C Release -R test_robot_dynamic_binding --output-on-failure` | 全部用例通过 |
| 3 | 启动 `rocore.exe` | 默认不订阅 image/depth，中央区为 3D 视图 |
| 4 | 左侧 **Nodes** 页签查看节点清单，用 < > 轮选节点与话题，点 **Bind Depth** 或 **Bind RGB** | 仅绑定后建立对应动态订阅 |
| 5 | 工具栏 **3D View / Depth / RGB** 切换中央区单视图 | 深度图不再平铺 3D 视图 |
| 6 | `rocore.exe --smoke --t5-smoke` | 注入格式不匹配，弹窗可见、ESC 关闭后进程存活 |

## 2 节点清单汇集

| 来源 | 接口 | 说明 |
|---|---|---|
| 静态包清单 | `package_manager::list_package_names()` → `node_registry::registry::update_static` | exe 旁 package/ 有效包，标记 source=static |
| 运行时发现 | `node_handle::discover_peers(0)` → `update_discovered` | 组播公告的 peer 名/host/port/subs，标记 source=mcast |
| Master 在线 | `registry::fetch_master_nodes()` → `update_master` | 可选查询 127.0.0.1:11311 的 /node/list 与 /topic/list，不可达静默跳过 |
| 相机来源推断 | `infer_camera` / `infer_topics` | 节点名含 stereo / realsense 时推断 camera 字段与候选话题 |

界面 Nodes 页每秒随发现刷新，按节点名去重并列出来源、相机标签与发布话题。清单汇集本身不建立任何订阅。

## 3 默认订阅与动态绑定

| 类别 | 话题 | 轨道 | 建立时机 |
|---|---|---|---|
| 固定订阅（10 个） | odom / battery / tf / heartbeat / hello | JSON（http transport） | `data_bridge::attach` |
| 固定订阅（5 个二进制） | scan / pointcloud / map / costmap / path | 二进制（mcast transport） | `data_bridge::attach`（mcast 可用时） |
| 动态订阅 | depth / image_stereo / image_realsense | 二进制（mcast transport） | 人工点击 Bind Depth / Bind RGB 后 |
| 动态订阅 | camera_info | JSON（同 mcast transport） | 至少一个视图绑定后 |

`data_bridge::default_subscription_topics(cfg)` 不含 image/depth；`bind_view_stream` 先做视图类型校验，通过后以 `node_handle::subscribe_typed` 建立订阅；`unbind_view_stream` 先置 `shared_state::alive=false` 再调 `unsubscribe`，立即断开回调并清空帧快照。

## 4 单视图切换与 RHI 渲染

| 视图 | 数据来源 | 渲染路径 |
|---|---|---|
| 3D | 激光/点云/地图/costmap/路径/TF/机器人网格 | `scene_view::draw` → `view_renderer::render`（九类图层，深度平铺已移除） |
| Depth | 动态绑定的 `depth_msg`，按 max_range 归一化 | `image_view::renderer::upload_depth` → `pseudo_color` → RHI 纹理/着色器 |
| RGB | 动态绑定的 `image_msg`，codec=0 raw BGR / codec=1 JPEG | `view_format::decode_image_message`（stb_image 等价路径）→ `upload_rgb` → RHI 纹理/着色器 |

`image_view::renderer` 完全走 `rhi::device` / `rhi::command_buffer` 抽象路径，无裸 GL：GL 后端使用 `#vertex` / `#fragment` 合并 GLSL，DX12 使用独立 HLSL VS/FS；着色器创建异常被捕获并通过 `get_shader_compile_log` 记录到 `last_error()`，主循环弹窗报错而不崩进程。

## 5 格式校验与弹窗

| 校验点 | 规则 | 失败处置 |
|---|---|---|
| 绑定前 | 视图类型 vs 载荷类型（Depth 仅 depth_msg，RGB 仅 image_msg，3D 不接受相机流） | 拒绝绑定，调用 `popup_manager::show_info` |
| image_msg | w/h>0 且 ≤8192、channels=3、step=w×3、codec∈{0,1}、codec=0 时 data.size=step×h、codec=1 时 SOI/EOI 与解码尺寸 | 丢弃坏帧、计数 frame_rejected、弹窗（800ms 限频） |
| depth_msg | w/h>0 且 ≤4096、max_range>0、data.size=w×h、样本有限且非负 | 同上 |
| camera_info | camera/fx/fy/cx/cy/width/height/depth_width/depth_height/stride/max_range/depth_unit=m；来源 camera 字段与绑定节点一致，尺寸与当前帧一致 | 同上 |

`popup_manager` 不会自动加入场景：主循环显式调用 `set_window_size`、`render(renderer)`，全局事件监听器在分发给 UI 上下文之前先调用 `handle_event(e)`。

## 6 文件与测试清单

| 文件 | 职责 |
|---|---|
| examples/Robot Control/src/net/data_bridge.h | 固定 10 订阅、动态绑定/解绑、帧快照与格式校验回调 |
| examples/Robot Control/src/net/node_registry.h | 静态 + 发现 + Master 节点清单汇集 |
| examples/Robot Control/src/view/view_format.h | 视图类型、格式校验、codec=0/1 解码 |
| examples/Robot Control/src/view/image_view_renderer.h | 深度/RGB 单视图 RHI 纹理显示 |
| examples/Robot Control/src/ui/five_zone_ui.h | Nodes 页、视图模式按钮、绑定操作 |
| examples/Robot Control/main.cpp | 弹窗集成、节点刷新、视图切换与冒烟步骤 |

| 测试 | 文件 | 覆盖 |
|---|---|---|
| test_robot_dynamic_binding | tests/message/test_robot_dynamic_binding.cpp | 默认订阅表无 image/depth、节点汇集、绑定/解绑计数与回调生命周期、格式不匹配弹窗且进程存活、codec=0/1 解码 |

## 7 易错点

| 易错点 | 说明 |
|---|---|
| 弹窗不显示 | 必须在主循环显式 render 并在事件分发前 handle_event，否则 show_info 仅改内存状态 |
| 着色器编译失败 | GL 后端 create_shader 要求 `#vertex` / `#fragment` 合并源，异常须捕获并查 compile_log |
| 反订阅回调残留 | 必须依赖 typed_subscriber 的 alive 标志并在 unsubscribe 前先置 false，禁止在传输回调里直接操作 UI |
| 深度图位置 | 3D 视图的 `view_renderer::build_raster(d.depth, 0.04f, ...)` 已移除，不得恢复平铺 |
| UI 文本编码 | 可见文本一律 ASCII，SDL2 字体无非 ASCII 字形 |
