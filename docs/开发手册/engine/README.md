# engine 分支开发手册

> 适用范围：My_lib/include/engine/ + src/engine/（r1 坐标层 header-only；r2 上下文宿主层起建静态库 target `mylib_engine`；r3 ui 画布承接桥同编入 `mylib_engine`，需 SDL2 门禁；r4 注册表接线与主循环同编入 `mylib_engine`，起 DEPENDS +runtime；r5 ECS 组件全阶段——实体/存储/视图/系统调度 + `engine.ecs_world` 注册表条目，纯 CPU 无门禁）
> 模块总数：21 个头文件（core/ 9、ecs/ 5、asset/model/ 7）加 1 个纯实现 TU，共 22 本模块手册。core 承担坐标口径、RHI 上下文共享、ui 画布承接、注册表接线、主循环与 T4 反哺的相机/取点/深度反投影口径，T7 起另有 CV 内参适配层；ecs 承担 Archetype/Chunk 数据、查询与系统调度；asset/model 承担 glTF/GLB、OBJ、PMX、STL 解析与模型缓存分发（STL 于 2 期 T1 升格为正式格式，`stl_model.h` 一头承载正式层与兼容层，手册数量不变）。
> 手册拆分方案：手册树镜像 include/engine/ 与 src/engine/；一个头文件对应一本同名 .md，无头文件的纯实现 TU 单独成册，导航见 §2.3。

## 目录

- [1 这个分支是什么](#1-这个分支是什么)
- [2 文件清单与归属](#2-文件清单与归属)
- [3 文件引入方式](#3-文件引入方式)
- [4 公共约定](#4-公共约定)
- [5 最小开始](#5-最小开始)
- [6 模块分工速查](#6-模块分工速查)
- [7 依赖与平台](#7-依赖与平台)
- [8 手册使用建议](#8-手册使用建议)
- [9 验收口径（r1–r5 全阶段收口）](#9-验收口径r1-r5-全阶段收口)
- [10 asset 模型层（模型解析与分发）](#10-asset-模型层模型解析与分发)

## 1 这个分支是什么

engine 分支是游戏引擎基建的坐标与变换口径层，把散落在各模块的坐标约定收敛到一处；r2 起追加上下文宿主层（物理共享与透明接入），r3 起追加 ui 画布承接通路（引擎绘制经自绘画布直出），r4 起追加 runtime 接线（子系统注册表 + 主循环脚手架），r5 起追加 ECS 组件层（Archetype/Chunk 数据、查询、系统调度与 `engine.ecs_world` 条目）：

1. 世界坐标轴向：右手系，`+X` 向右、`+Y` 向上、`+Z` 朝屏幕外，单位米。
2. 旋转口径：正方向按右手定则，欧拉角顺序固定 YXZ，换算只走 `euler_yxz_to_matrix`。
3. 裁剪空间深度口径：OpenGL 系 `[-1, +1]`、DX12 系 `[0, +1]`，差异收敛在投影矩阵深度行与一个换算函数里。
4. 逆变换与拾取：窗口深度到 NDC 的换算、NDC 到世界坐标、屏幕像素到世界射线。
5. 上下文物理共享（r2）：多逻辑上下文归并到一份物理 GPU 资源（GL share group / DX12 单 device 按 LUID 归并），入口唯一为 `engine::core::contextHost`，经 `rhi/context.h` 提供器槽**透明接入**（外部创建路径一行不改）。
6. ui 画布承接（r3）：引擎绘制经 ui 自绘画布（canvas 控件，模式 A `set_paint`）承接、由 ui 提交直出——入口 `engine::core::uiCanvasBridge`（PIMPL 轻头），验收交付物 = 变色渐变三角形（91 帧 × 60ms 驻留呈现）。
7. 引擎子系统注册表接线（r4）：`engine::core::register_engine_types()` 为引擎条目进入 runtime 全局类型注册表 `runtime::registry::type_registry_index()` 的**唯一权威入口**——条目 `engine.context_host`（`contextHostSubsystem` 全量委托包装）+ `engine.ui_canvas_bridge`（门禁宏）+ `engine.ecs_world`（r5.4 起实例型世界条目）；`engine.` 点分前缀防撞、`already_exists` 归一幂等、`coordinate.h` 无状态留白不注册。
8. 引擎主循环脚手架（r4）：`engine::core::engineLoop`——每帧回调快照并行进 runtime 线程池、帧末逐 `task_token` 收齐（成功才推进帧号），资源加载与缓冲走「engine」内存令牌记账；start/stop 幂等（**外部串行口径**）+ 宿主认领归属（只回收自己激活的宿主）；**不关全局线程池、不擅调 `Runtime::init`**。
9. ECS 组件层（r5）：`engine::ecs::world` 为唯一对外主入口——实体生命周期（index 0 保留 + 代数防悬挂）、组件 add/remove/get（Archetype/Chunk 迁移）、`view_of<Ts...>` 桶集驱动查询、系统注册/稳定序串行执行、`bind_loop` 打通 engineLoop；`engine.ecs_world` 注册表条目**每次 create 得到独立世界**。纯 CPU、无 SDL/rhi/UI 依赖，**不建 `ecs.h` 聚合头**。

各模块共同遵守的硬约定：

| 约定 | 说明 |
|---|---|
| 口径唯一 | 轴向、欧拉顺序、深度范围以 include/engine/core/coordinate.h 为唯一权威，其他模块引用，不各自定义 |
| 禁用全局宏 | 禁止 GLM_FORCE_DEPTH_ZERO_TO_ONE、GLM_FORCE_LEFT_HANDED 一类改口径的宏，它们污染所有包含 glm 的编译单元 |
| 单位 | 世界单位米；角度接口在调用处注明度/弧度，内部计算一律弧度 |
| header-only（仅 r1） | coordinate.h 全部实现内联、无运行时状态；r2 的 context_host 有物理池全局状态，收敛为静态库 `mylib_engine`（暴露头仍为 include/engine/core/context_host.h） |
| 目录同构 | 手册树镜像 include/engine/，子目录手册进同名子目录 |
| 路径自仓库根 | 手册内路径写作 include/engine/... 形式 |
| 透明接入 + 可回滚 | 上下文归并只经宿主提供器（rhi 工厂 4 行空判钩子），槽未激活 = 旧路径逐位一致；回滚开关 `MYLIB_RHI_CONTEXT_HOST=0` |
| PIMPL 轻头 + 单 canvas 承接（r3） | `ui_canvas_bridge.h` 不含 SDL/GL/UI 类型（重头仅实现 TU 引入，使用方 TU 普通 `int main`）；承接场景只挂一个 canvas（ui 批恒空才不覆盖引擎绘制）；DX12 定性以 `core/ui_canvas_bridge.md` §6.2 的用户复核更正为准 |
| 注册唯一入口 + `engine.` 前缀（r4） | 引擎条目一律经 `register_engine_types()` 登记（不散装调 `register_type`）；`engine.` 点分前缀 = 全局表命名空间防撞；`already_exists` 归一为幂等成功不覆盖；类型指纹缺失如实挂账（runtime 改动另轮）；`coordinate.h` 无状态留白不注册 |
| 主循环外部串行 + 三不原则（r4） | `engineLoop::start/stop` 自身无并发保护、串行责任在调用方（同 `contextHost::activate` 口径）；不 shut_down 全局单例线程池、不擅自调 `Runtime::init`（非幂等）、不代收割调用方持有的加载令牌；宿主认领归属 = 只回收本循环激活的宿主 |
| ECS 外部串行 + 代数防悬挂 + SoA 迁移（r5） | world 的实体/组件变更**外部串行**（engineLoop 每回调独立并行 task，多回调触同一 world 须调用方串行）；句柄 `{index, generation}` 代数防悬挂、index 0 保留；组件存储为 512 行 SoA chunk、增删组件即 archetype 迁移（尾行 swap-remove，失败目标行回滚/源行 moved-from）；`exclude`/`any` 仅占位不可用；细节见 [ecs/world.md](ecs/world.md) |

## 2 文件清单与归属

### 2.1 对外头文件

core/（include/engine/core/）：

| 相对路径 | 归属模块 | 作用 |
|---|---|---|
| core/coordinate.h | [core/coordinate.md](core/coordinate.md) | 世界坐标、旋转、裁剪空间深度口径的唯一权威，含投影/视图矩阵与屏幕拾取换算 |
| core/context_host.h | [core/context_host.md](core/context_host.md) | RHI 上下文宿主 `engine::core::contextHost`：物理上下文池、逻辑引用计数、透明接入开关、GL 线程纪律 |
| core/ui_canvas_bridge.h | [core/ui_canvas_bridge.md](core/ui_canvas_bridge.md) | ui 画布承接桥 `engine::core::uiCanvasBridge`（r3，PIMPL 轻头）：canvas 模式 A 承接引擎绘制、变色渐变三角形验收、GL 截屏与观测面 `canvasBridgeStats` |
| core/engine_registry.h | [core/engine_registry.md](core/engine_registry.md) | 引擎子系统注册表接线（r4；r5.4 起含 ECS world 条目）：`register_engine_types()` 幂等权威入口、`contextHostSubsystem` 委托包装、条目名常量、`engine.ecs_world` 实例型条目 |
| core/engine_loop.h | [core/engine_loop.md](core/engine_loop.md) | 引擎主循环脚手架（r4）：`engineLoop` 帧循环与线程池并行、`load_async`/`load_asset_async` 资源加载、引擎内存令牌记账、宿主认领归属 |
| core/orbit_camera.h | [core/orbit_camera.md](core/orbit_camera.md) | **T4 反哺**：orbit 相机控制器 `engine::core::orbit_camera`（orbit/zoom/pan/reset + view/projection/view_proj，pitch 夹紧 ±89°、yaw 归一），header-only |
| core/pick_math.h | [core/pick_math.md](core/pick_math.md) | **T4 反哺**：视图取点纯数学 `intersect_plane_z` / `intersect_plane_z0` / `pick_on_plane`（复用 coordinate 的 `screen_to_ray`，double 复算回传 `plane_error`，§4.8 ≤ 1e-3 m），header-only |
| core/depth_backproject.h | [core/depth_backproject.md](core/depth_backproject.md) | **T4 反哺**：深度图 → 点云反投影 `camera_intrinsics` + `backproject_pixel` / `backproject_depth`（ROS 光学系口径，无效值跳过、可 max_range/stride），header-only |
| core/depth_backproject_cv.h | [core/depth_backproject_cv.md](core/depth_backproject_cv.md) | **T7**：CV 内参适配层 `to_engine_intrinsics` / `to_cv_intrinsics` + 吃 `CV::CameraIntrinsics` 的 `backproject_depth` 重载；`__has_include` 守卫保 engine 对 CV 零依赖，CV 缺席时整层裁掉，header-only |

ecs/（include/engine/ecs/）：

| 相对路径 | 归属模块 | 作用 |
|---|---|---|
| ecs/entity.h | [ecs/entity.md](ecs/entity.md) | 实体句柄 `entity{index, generation}` + `k_null_entity`：index 0 保留、代数防悬挂、全序比较 |
| ecs/storage.h | [ecs/storage.md](ecs/storage.md) | 组件存储核心：类型 ID/操作表、组件签名、512 行 SoA chunk、archetype 桶链、签名→桶映射与迁移 |
| ecs/view.h | [ecs/view.md](ecs/view.md) | 组合查询 `view<Ts...>`：签名包含匹配、桶集驱动、行产出 `tuple<entity, Ts*...>`；`exclude`/`any` 占位 |
| ecs/system.h | [ecs/system.md](ecs/system.md) | 系统元数据 `systemInfo` + `systemTable`：注册去重、稳定序插入、按序串行执行 |
| ecs/world.h | [ecs/world.md](ecs/world.md) | ECS 对外主入口 `engine::ecs::world`：实体/组件/查询/系统/观测面 + `bind_loop` 帧打通 |

asset/model/（include/engine/asset/model/）：

| 相对路径 | 归属模块 | 作用 |
|---|---|---|
| asset/model/model_format.h | [asset/model/model_format.md](asset/model/model_format.md) | `modelFormat` 枚举、扩展名推断与字符串转换 |
| asset/model/model.h | [asset/model/model.md](asset/model/model.md) | 模型抽象基类：格式、路径与 `byte_size()` 契约 |
| asset/model/gltf_model.h | [asset/model/gltf_model.md](asset/model/gltf_model.md) | glTF/GLB 内容结构与 `parse_gltf` |
| asset/model/obj_model.h | [asset/model/obj_model.md](asset/model/obj_model.md) | OBJ 内容结构与 `parse_obj` |
| asset/model/pmx_model.h | [asset/model/pmx_model.md](asset/model/pmx_model.md) | PMX 内容结构、单模型/目录组、解析入口与贴图 API 声明 |
| asset/model/model_dispatcher.h | [asset/model/model_dispatcher.md](asset/model/model_dispatcher.md) | 模型懒加载缓存分发器与 `modelCacheStats` |
| asset/model/stl_model.h | [asset/model/stl_model.md](asset/model/stl_model.md) | **2 期 T1 升格**：STL 正式层 `stlDocument` / `parse_stl` / `stlModel : public model`（进枚举与分发器路由）+ 1 期兼容层 `stl_model`（接口零变化，`load` 转调 `parse_stl`） |

分支内没有散落的根层头文件，也没有聚合入口头文件（**不建 `ecs.h`**）。

### 2.2 实现与构建

| 相对路径 | 性质 | 说明 |
|---|---|---|
| src/engine/context_host.cpp | r2 实现 | 宿主门面实现（物理池、宿主上下文类、提供器 `host_provide`、共存/违规计数），编译进静态库 `mylib_engine` |
| src/engine/ui_canvas_bridge.cpp | r3 实现 | 承接桥 PIMPL 实现（窗口/适配器/rhi 管线资源/模式 A 回调/GL 截屏与 BMP 落盘/驻留帧循环），SDL/GL/UI 重头仅本 TU 引入；编译进 `mylib_engine`（SDL2 门禁） |
| src/engine/engine_registry.cpp | r4 实现 | 注册表接线实现（`contextHostSubsystem` 12 方法全量委托、`register_once` 幂等辅助、三分组登记、桥接条目按 `MYLIB_ENGINE_HAS_UI_BRIDGE` 门禁），编译进 `mylib_engine` |
| src/engine/engine_loop.cpp | r4 实现 | 主循环实现（start/stop 生命周期与宿主认领、帧快照并行收割、load_asset 分配先行与异常归还、令牌实时解析），编译进 `mylib_engine` |
| src/engine/ecs/storage.cpp | r5 实现 | ECS 存储核心（组件类型登记簿/操作表、chunk SoA 行列操作与回填、archetype 桶链、签名→桶映射、add/remove 迁移与失败回滚），纯 CPU，编译进 `mylib_engine` |
| src/engine/ecs/view.cpp | r5 实现 | 查询筛选核心（签名包含匹配、匹配桶按签名升序排序、匹配行计数），纯 CPU |
| src/engine/ecs/system.cpp | r5 实现 | 系统表实现（稳定序插入、按序串行执行、按名查找），纯 CPU |
| src/engine/ecs/world.cpp | r5 实现 | world 门面非模板内核（槽位表/自由链、实体生命周期、组件 erased 内核与迁移记账、系统委托、`bind_loop`），纯 CPU |
| src/engine/asset/model/model_format.cpp | asset 实现 | `modelFormat` 枚举工具与扩展名推断 |
| src/engine/asset/model/model.cpp | asset 实现 | 模型基类构造、只读查询与虚析构 |
| src/engine/asset/model/gltf_model.cpp | asset 实现 | glTF/GLB 解析、场景装配与 JSON 读取 |
| src/engine/asset/model/obj_model.cpp | asset 实现 | OBJ 文本解析与内容装配 |
| src/engine/asset/model/pmx_model.cpp | asset 实现 | PMX 2.0/2.1 二进制解析、目录组装配与纹理基目录计算 |
| src/engine/asset/model/pmx_texture.cpp | asset 纯实现 TU | PMX 贴图路径解析与 stb 图像解码；声明在 `pmx_model.h`，手册单独成册 |
| src/engine/asset/model/stl_model.cpp | asset 实现 | 2 期 T1 新增：STL ASCII/二进制解析（`parse_stl`）、`stlModel` 非内联部分与 1 期兼容层 `stl_model::load` 的转调实现 |
| src/engine/asset/model/model_dispatcher.cpp | asset 实现 | 模型懒加载缓存、LRU、预算、统计与路由 |
| src/engine/CMakeLists.txt | 构建脚本 | `mylib_add_library(NAME engine ... DEPENDS rhi message runtime parser)`——**r4 起 +runtime**（线程池/内存令牌/注册表实现）；r5 起源列表追加 `ecs/{storage,view,system,world}.cpp`；asset/model 起追加 7 个源（含 `pmx_texture.cpp`），2 期 T1 再追加 `stl_model.cpp`（共 8 个），并携带 `parser` 依赖；**r3 SDL2 门禁**（`find_package(SDL2 QUIET)`，`SDL2::SDL2` 在场才编入 `ui_canvas_bridge.cpp` 并 PUBLIC 定义 `MYLIB_ENGINE_HAS_UI_BRIDGE=1`，缺失告警降级；SDL2 仅 PRIVATE 头路径不进链接接口）；按符号面补链口径逐个补链已存在的 rhi 后端，`glfw3` 找到才定义 `USE_GLFW`（与 `mylib_rhi_opengl` 条件严格一致） |
| tests/engine/CMakeLists.txt | 衍生构建脚本 | find_package(glm CONFIG)，建 test_coordinate 测试目标并 add_test；glm 缺失时告警跳过，不阻断全仓配置。r2 另建 test_context_spike（原始 API 探针）与 test_context_host（按符号面补链全部已构建后端）；r3 建 test_ui_canvas_bridge（SDL2+ui 目标+OpenGL/GLEW 门禁，WHOLE_ARCHIVE ui 后端 + SDL2_image/ttf 兼容式链接，`add_test` WORKING_DIRECTORY=build）；r4 建 test_engine_runtime（**创建条件与补链条件对齐**：SDL2 有而 ui 后端/OpenGL/GLEW 不齐则整体跳过目标含 add_test，理由见脚本内【P2-2 修复】注释；DEPS +runtime，桥接条目符号按 bridge 先例携带 ui/SDL/GL 链接面）；r5 建 **test_ecs（无条件创建、8 金标纯 CPU 无门禁）**——第 ⑧ 例触达 `engine_registry.o`，桥接源在场时该对象引用 uiCanvasBridge 符号，故按 test_engine_runtime 先例**条件携带 ui/SDL/GL 链接面**（partial-UI 构型会链接失败，主说明见 §5.3、§9 一句带过） |
| tests/engine/test_coordinate.cpp | 衍生验收测试 | 5 组验收项：叉积口径、两后端投影与 glm 对照、投影往返、相机默认轴、rhi 场景层符合性 |
| tests/engine/test_context_spike.cpp | r2 实测探针 | 5 用例：GL 独立不共享 / share group 共享 / 线程独占；DX12 双 device 同适配器 / 单 device 双交换链 |
| tests/engine/test_context_host.cpp | r2 验收测试 | 9 用例：DX12/GL 归并、引用计数与乱序析构、并发提交压测、回滚两态与环境变量回滚、GL 线程独占、槽并发回归、DX12 双交换链工厂补齐 |
| tests/engine/test_ui_canvas_bridge.cpp | r3 验收测试 | 3 用例：链路建立 + r2 宿主衔接如实断言（`is_hosted==false`、共存计数 0、关窗物理池归零）/ GL 91 帧像素断言（渐变 + 逐帧变色 + BMP 截图）/ DX12 链路冒烟（定性更正见 core/ui_canvas_bridge.md §6.2） |
| tests/engine/test_engine_runtime.cpp | r4 验收测试 | 9 用例 + 真空 0/9：注册幂等不覆盖（计数 creator 钉死）/ 条目创建与 names / 宿主条目激活与观测面委托断言 / 渲染条目初始态 / 8 回调并行 ≥2 线程 / load_async 结果取回 / 内存令牌分配写读回与超预算拒绝 / 线程池两态生命周期 / 宿主认领正反路径（清单见 core/engine_registry.md §6 与 core/engine_loop.md §6） |
| tests/engine/test_ecs.cpp | r5 验收测试 | 8 用例 + 真空 0/8：实体生命周期/代数防悬挂 / 组件迁移与回填 / 桶分组 / 多组件视图 / 10 万实体规模冒烟 / 系统稳定序执行 / loop 帧打通 / `engine.ecs_world` 注册表条目（幂等 + 实例隔离 + 未登记名 `not_found`），纯 CPU 无门禁 |
| tests/engine/test_depth_backproject_cv.cpp | T7 验收测试 | 5 用例：CV→engine 六字段搬运 / engine→CV 六字段搬运 / 双向往返一致 / 便捷重载与 engine 重载逐点一致（含 max_range 与 stride_px 转发）/ 全 0 内参不产生脏值。**链接 mylib_CV**（需 `CV::CameraIntrinsics` 与 glm）；C8 只约束 `mylib_engine` 库本身，不约束测试目标 |

r1 坐标层仍为 header-only（不建 target、编译不产生链接产物）；r2 起本分支产出静态库 `mylib_engine`。

### 2.3 本手册文件

| 相对链接 | 内容 |
|---|---|
| [README.md](README.md) | 分支总览、公共约定与最小开始 |
| [core/coordinate.md](core/coordinate.md) | coordinate.h 全部类型与 API |
| [core/context_host.md](core/context_host.md) | contextHost 全部 API、透明接入与回滚、GL 线程与共存约束、spike 实测结论、测试清单 |
| [core/ui_canvas_bridge.md](core/ui_canvas_bridge.md) | uiCanvasBridge 承接原理（模式 A / PIMPL）、API、GL 渲染链路与 VAO/VBO 教训、DX12 定性更正、呈现参数、测试清单与截图产物 |
| [core/engine_registry.md](core/engine_registry.md) | engine_registry 条目清单与分组拓扑、contextHostSubsystem 委托、幂等与类型安全口径、注册 API、桥接门禁、测试清单 |
| [core/engine_loop.md](core/engine_loop.md) | engineLoop 生命周期（复用/回滚/认领）、帧执行时序、资源加载与令牌记账、config 默认值、行为边界、测试清单 |
| [ecs/entity.md](ecs/entity.md) | entity.h 句柄模型：index 0 保留、代数防悬挂、全序比较、指针失效与 invalid_handle_count 口径 |
| [ecs/storage.md](ecs/storage.md) | 组件 ID/操作表、签名与哈希、512 行 SoA chunk、archetype 桶链、迁移原子性与失败语义、空桶保留 |
| [ecs/view.md](ecs/view.md) | `view_of<Ts...>` 签名包含匹配、桶集驱动、确定性遍历序、空查询退化、构造/遍历期禁结构变更、exclude/any 占位 |
| [ecs/system.md](ecs/system.md) | systemInfo/systemTable、稳定序插入、串行执行、异常传播、运行期注册禁令、bind_loop 生命周期约束 |
| [ecs/world.md](ecs/world.md) | world 门面全 API、实体/组件/查询/系统/观测面、外部串行与 loop 打通、注册表条目实例隔离、8 用例金标 |
| [asset/model/model_format.md](asset/model/model_format.md) | `modelFormat` 枚举、扩展名推断与字符串转换 |
| [asset/model/model.md](asset/model/model.md) | 模型基类、格式与路径口径、`byte_size()` 计量契约 |
| [asset/model/gltf_model.md](asset/model/gltf_model.md) | glTF/GLB 内容结构、JSON/二进制解析与错误恢复 |
| [asset/model/obj_model.md](asset/model/obj_model.md) | OBJ 文本解析、内容结构与 `parse_obj` |
| [asset/model/pmx_model.md](asset/model/pmx_model.md) | PMX 内容结构、单模型/目录组、二进制解析与贴图 API 声明 |
| [asset/model/pmx_texture.md](asset/model/pmx_texture.md) | PMX 贴图路径解析、宽路径读取与 stb RGBA8 解码实现 |
| [asset/model/model_dispatcher.md](asset/model/model_dispatcher.md) | 模型懒加载缓存、借出计数、LRU、预算与观测面 |
| [core/orbit_camera.md](core/orbit_camera.md) | T4 orbit 相机：状态口径、orbit/zoom/pan 数学、矩阵产出与拾取衔接 |
| [core/pick_math.md](core/pick_math.md) | T4 取点纯数学：射线/平面求交、`plane_error` 精度口径（≤ 1e-3 m）、§4.8 边界 |
| [core/depth_backproject.md](core/depth_backproject.md) | T4 深度反投影：针孔内参、光学系坐标口径、无效值与采样步长 |
| [core/depth_backproject_cv.md](core/depth_backproject_cv.md) | T7 CV 内参适配层：双向转换函数、`__has_include` 守卫与 C8 零依赖、为何不用 `operator=`、逐字段拷贝理由 |
| [asset/model/stl_model.md](asset/model/stl_model.md) | STL 解析两代接口：`stlDocument`/`parse_stl`/`stlModel`（2 期 T1 正式层）+ 兼容层、byte_size 口径、识别规则、资产来源与许可 |

## 3 文件引入方式

头文件内部相对引入：

```text
coordinate.h
├── glm/glm.hpp → glm::vec3 / glm::vec4 / glm::mat4 基础类型
├── glm/gtc/matrix_transform.hpp → glm::rotate（euler_yxz_to_matrix 使用）
└── <cmath> → std::tan（perspective 使用）

context_host.h
├── mylib/result.hpp → mylib::result（activate / deactivate / release_gl_claim）
├── <cstdint> / <cstddef> → uint64_t / size_t（查询谓词）
└── namespace rhi { class context; } → 前置声明（指针参数）

ui_canvas_bridge.h
├── ../../mylib/result.hpp → mylib::result（create / run_frames）
├── <cstdint> / <memory> / <string> / <vector> → 基础类型与 PIMPL
└── namespace rhi { class context; } → 前置声明（native_context 返回）
    （SDL / GL / UI 重头一律不在此引入——仅实现 TU src/engine/ui_canvas_bridge.cpp）

engine_registry.h
├── ../../mylib/result.hpp → mylib::result（register_* / activate / deactivate）
├── <cstddef> / <cstdint> / <string> → size_t / uint64_t / std::string（查询签名）
└── namespace rhi { class context; } → 前置声明（指针参数，同 context_host.h）
    （type_registry / context_host / ui_canvas_bridge 重依赖仅实现 TU 引入）

engine_loop.h
├── ../../mylib/result.hpp → mylib::result（start/stop/update/load_* 返回）
├── runtime/memory/memory_token.hpp → MemoryToken（token / engine_allocate）
├── runtime/task_token.hpp → task_token<T>（load_async / load_asset_async 返回）
├── runtime/thread_pool.hpp → 线程池完整定义（load_async 模板内 submit 需要）
└── <atomic> / <mutex> / <vector> / <functional> … → 运行态与回调表
    （context_host / runtime.hpp 仅实现 TU src/engine/engine_loop.cpp 引入）

ecs/world.h
├── ../../mylib/result.hpp → mylib::result
├── entity.h / storage.h / system.h / view.h → 句柄 / 桶存储 / 系统表 / 视图
├── <cstddef> / <cstdint> / <functional> / <string> / <utility> / <vector>
└── namespace engine::core { class engineLoop; } → bind_loop 入参前置声明
    （engine/core/engine_loop.h 仅实现 TU src/engine/ecs/world.cpp 引入）
```

用户侧只需一行：

```cpp
#include <engine/core/coordinate.h>   // r1 坐标层（header-only）
#include <engine/core/context_host.h> // r2 上下文宿主层（需链接 mylib_engine）
#include <engine/core/ui_canvas_bridge.h> // r3 ui 画布承接（同 mylib_engine，SDL2 门禁）
#include <engine/core/engine_registry.h>   // r4 注册表接线（同 mylib_engine，+runtime）
#include <engine/core/engine_loop.h>       // r4 主循环脚手架（同 mylib_engine，+runtime）
#include <engine/ecs/world.h>              // r5 ECS 主入口（同 mylib_engine，纯 CPU；连带 entity/storage/system/view）
#include <engine/asset/model/model_dispatcher.h> // asset 模型分发器（同 mylib_engine）
#include <engine/asset/model/pmx_model.h>        // PMX 解析与 T9 贴图 API（同 mylib_engine）
#include <engine/core/orbit_camera.h>            // T4 orbit 相机（header-only，链 glm::glm）
#include <engine/core/pick_math.h>               // T4 视图取点纯数学（header-only，链 glm::glm）
#include <engine/core/depth_backproject.h>       // T4 深度→点云反投影（header-only，链 glm::glm）
#include <engine/core/depth_backproject_cv.h>    // T7 CV 内参适配（header-only；CV 头在场时才提供转换函数）
#include <engine/asset/model/stl_model.h>        // STL 正式层 + 兼容层（2 期 T1；**须链 mylib_engine**）
```

## 4 公共约定

以下约定定义位置为 include/engine/core/coordinate.h（4.1–4.4）、include/engine/core/context_host.h（4.5）、include/engine/core/ui_canvas_bridge.h（4.6）、include/engine/core/engine_registry.h / engine_loop.h（4.7–4.8）与 include/engine/ecs/（4.9），细节与推导分别见 [core/coordinate.md](core/coordinate.md)、[core/context_host.md](core/context_host.md)、[core/ui_canvas_bridge.md](core/ui_canvas_bridge.md)、[core/engine_registry.md](core/engine_registry.md)、[core/engine_loop.md](core/engine_loop.md) 与 [ecs/world.md](ecs/world.md)。

### 4.1 坐标系与单位

| 取值 | 含义 |
|---|---|
| `kUpAxis = (0, 1, 0)` | 世界上方向，重力反方向 |
| `kForwardAxis = (0, 0, -1)` | 相机/物体默认前向，面向屏幕内 |
| `kRightAxis = (1, 0, 0)` | 世界右方向，`kRightAxis × kUpAxis = +Z` |
| 单位米 | 世界坐标一律米 |

### 4.2 旋转

| 取值 | 含义 |
|---|---|
| 正方向 | 右手定则，从轴正方向看向原点逆时针为正 |
| 欧拉角顺序 | YXZ 内禀：`R = R_y(yaw) · R_x(pitch) · R_z(roll)` |
| 角度单位 | `yaw` / `pitch` / `roll` 为弧度 |
| 相机语义 | 正偏航把朝 `-Z` 的视线转向 `-X`，正俯仰向上看 |

### 4.3 裁剪空间深度

| `clip_space` | NDC z | 窗口深度 0 / 1 | 状态 |
|---|---|---|---|
| `opengl` | `[-1, +1]` | -1 / +1 | 启用，与 glm 默认一致 |
| `directx12` | `[0, +1]` | 0 / 1 | 启用 |
| Vulkan | `[0, +1]`，NDC y 向下 | 0 / 1 | 预留未启用，接入时新增枚举值 |

投影与反投影函数必须显式传入 `cs`，没有默认值。

### 4.4 屏幕与视口口径

| 取值 | 含义 |
|---|---|
| 屏幕原点 | 左上 |
| 屏幕 y | 向下，与窗口系统和 sw_framebuffer 像素口径一致 |
| 视口 | `(x, y, width, height)`，与屏幕像素同口径，全屏视口 `(0, 0, w, h)` |
| GL 窗口坐标 | 原点左下、y 向上，传入拾取函数前翻转 `y' = fb_height - 1 - y` |

### 4.5 上下文宿主（r2）

| 约定 | 说明 |
|---|---|
| 透明接入 | 外部创建路径（`rhi::create_context` / `context_factory::create`）一行不改；归并只经宿主提供的 `context_provider` 槽 |
| 默认未激活 | 未 `activate()` = 旧路径逐位一致；回滚开关 `MYLIB_RHI_CONTEXT_HOST=0/off/false/no` 拒绝激活 |
| 物理共享 | GL 同适配器单 share group；DX12 按 `GetAdapterLuid` 归并单 device；物理条目按引用计数在最后一个逻辑上下文析构时销毁 |
| GL 线程独占 | 一个 GL 上下文同一时刻只绑一个线程；他线程抢占被拒并计数，交接走 `release_gl_claim()` |
| GL 共存约束 | 宿主激活期禁建/销毁未走宿主的无窗口 GL 上下文（旧路径析构 `glfwTerminate` 连坐销毁 share group），须错峰在 `activate()` 之前或 `deactivate()` 之后 |

### 4.6 ui 画布承接（r3）

| 约定 | 说明 |
|---|---|
| 模式 A 承接 | canvas 控件 `set_paint` 回调内立即经 rhi 录制并 `submit_and_wait`；不向 ui 批次塞顶点 ⇒ ui 批恒空 ⇒ `end_frame` 早退不清屏、不覆盖引擎绘制（承接契约：场景只挂一个 canvas） |
| PIMPL 轻头 | `ui_canvas_bridge.h` 不含 SDL/GL/UI 类型（重头仅实现 TU 引入）⇒ 使用方 TU 保持普通 `int main`、不链 SDL2main |
| SDL2 门禁 | `find_package(SDL2 QUIET)` 未命中即不编入 `ui_canvas_bridge.cpp`（告警降级，r1/r2 不受影响）；链接面由使用方目标携带 |
| 如实断言 | 本桥上下文 `is_hosted()==false`（ui 适配器直造、不经 `context_factory` 钩子）与宿主为**同进程共存**（共存/线程违规计数恒 0）——事实口径，非缺陷 |
| 失败分类 | `create` 失败按 message 分环境类（GL ICD/无 GPU，可转 vacuous）与代码类（rhi 资源/canvas 挂载，判 FAIL 不掩盖） |
| 产物不入库 | 截图落 `build/tests/engine/ui_canvas_bridge_shots/`，`.gitignore` 以 `tests/**/ui_canvas_bridge_shots/` 排除 |
| DX12 定性 | 曾被误判为预存失败（渲染不可见），经用户复核确认为早期测试问题、**DX12 管线实际正常**；测试代码保留留痕口径不改（详见 [core/ui_canvas_bridge.md §6.2](core/ui_canvas_bridge.md)） |

### 4.7 引擎子系统注册表（r4）

| 约定 | 说明 |
|---|---|
| 唯一权威入口 | 引擎条目一律经 `register_engine_types()` 登记（宿主 + 渲染管线 + ECS 三分组），不散装调 `register_type` |
| `engine.` 点分前缀 | 全局表进程内共享 ⇒ 引擎条目名带 `engine.` 前缀防跨模块撞名（前缀内小写下划线对齐文件名） |
| 幂等不覆盖 | `register_*_types()` 可任意次调用：`already_exists` 归一为幂等成功，**不覆盖既有条目**（含本次上次登记结果） |
| 类型指纹如实挂账 | runtime `TypeRegistry` 只存 creator_fn、无类型指纹 ⇒ 同名异类型风险由 `engine.` 前缀规避，本层不察觉（零侵入 runtime，runtime 改动另轮） |
| 如实留白 | `coordinate.h`（无状态纯头）不注册；`engine.ecs_world` 自 r5.4 起**已实登记**（每次 create 独立世界）；无 SDL2 构建不登记桥接条目（空成功） |
| 条目语义可判定 | `engine.context_host` = `contextHostSubsystem`（12/12 方法全量委托静态门面、零自有状态、析构无副作用）；`engine.ui_canvas_bridge` = `uiCanvasBridge` 本体（创建即「未 create」初始态）；`engine.ecs_world` = `engine::ecs::world` 实例（空世界，实例隔离） |

### 4.8 引擎主循环（r4）

| 约定 | 说明 |
|---|---|
| 【重要】外部串行 | `start/stop` 自身无并发保护（check-then-act），并发责任在调用方——同 `contextHost::activate` 口径；可并发的仅查询与 `update_mutex_` 保护的注册表 |
| 幂等生命周期 | 重复 start = 成功空操作不改配置；重复 stop = 成功空操作；线程池已初始化则复用**绝不重复 init**；令牌已存在则复用不覆盖预算 |
| 宿主认领归属 | start(activate_host) 激活前先判 `contextHost::is_active()`：他方激活不认领、stop 不动他方宿主；仅本循环拉起才对称回收 |
| 三不原则 | 不 shut_down 全局单例线程池（只清自家状态）、不擅自调 `Runtime::init`（非幂等）、不代收割调用方持有的加载令牌 |
| 成功才推进帧号 | `update()` 帧末逐 task_token 收齐，单回调异常不中断收割、首个异常计本帧失败且 `frame_index` 不推进 |
| 令牌记账闭环 | `load_asset_async` 分配在调用线程先行（预算不足即时失败）→ loader 工作线程填充 → 调用方 `engine_deallocate` 归还；异常当场归还 |

### 4.9 ECS 组件层（r5）

| 约定 | 说明 |
|---|---|
| 外部串行（硬约束） | world 的实体/组件变更同一时刻至多一个调用方；engineLoop 每回调是**独立并行 task**，多回调触同一 world 时由调用方串行。world/systemTable 均**不加锁** |
| 代数防悬挂 | 句柄 `entity{index, generation}`；index 0 保留为 null、`create_entity` 不产出；销毁 → `generation++` + 槽位回收，旧句柄 `is_valid==false` |
| 指针失效 | 组件 `T*` 在 add/remove 迁移、任意 destroy 的尾行回填、world 析构后失效，须重新 `get_component`；句柄本身迁移不变 |
| SoA + 迁移 | 512 行 chunk SoA 列存储；增删组件 = archetype 迁移（尾行 swap-remove 回填）；失败时目标行回滚完备、源行已 move 列呈 moved-from |
| 查询窗口 | `view` 构造与整轮遍历期间世界不得**结构变更**；空查询 `view_of<>()` 匹配全部桶、只产句柄 |
| 系统执行 | 按 order 升序、同 order 注册序**串行**；系统异常不捕获（经 loop future 传播）；执行期间禁 `register_system`；每 world 至多 `bind_loop` 一次且 world 须比 loop 长寿 |
| 注册表条目 | `engine.ecs_world` 每次 `create_typed<world>` 得到**独立世界**（非全局单例）；与 `contextHostSubsystem` 的「同一静态门面」语义不同 |
| 预留口径 | `systemInfo` 的 read/write 是**注释占位**；`view.querySpec` 的 excluded/any_groups 是**结构位预留**；`exclude`/`any` 仅前向声明，实例化即编译失败（均不可用） |
| 无聚合头 | 不建 `ecs.h`；`world.h` 即主入口 |

细节见 [ecs/world.md](ecs/world.md)、[ecs/storage.md](ecs/storage.md)、[ecs/view.md](ecs/view.md)、[ecs/system.md](ecs/system.md)。

## 5 最小开始

### 5.1 构建与链接

r1 坐标层是 header-only，把 include/ 与 glm 的头文件路径放进编译器可见范围即可，不需要链接任何 engine 库目标。CMake 里的写法（与 tests/engine/CMakeLists.txt 一致）：

```cmake
find_package(glm CONFIG REQUIRED)
add_executable(demo demo.cpp)
target_link_libraries(demo PRIVATE glm::glm)   # 拿 glm 的 include 路径
target_include_directories(demo PRIVATE <仓库根>/include)
```

r2 上下文宿主层有物理池全局状态，编译在静态库 `mylib_engine` 内，使用方需链接该 target（连带 rhi / message 与已构建后端）：

```cmake
target_link_libraries(demo PRIVATE mylib_engine)
```

编译标准 C++20（仓库变量 MYLIB_CXX_STANDARD）；coordinate.h 自身至少要求 C++17。glm 由 vcpkg 提供，缺失时 tests/engine 会告警并跳过测试配置（不影响 r2 目标）。

r3 ui 画布承接桥同样编入 `mylib_engine`，但**源文件需 SDL2 门禁**（`SDL2::SDL2` 存在才编入）；真正消费它（或跑 `test_ui_canvas_bridge`）的目标还需自带 SDL2、三个 ui 后端目标与 OpenGL/GLEW 的链接面（WHOLE_ARCHIVE 整库链 ui 后端 + SDL2_image/ttf 兼容式），完整配方见 [core/ui_canvas_bridge.md §2](core/ui_canvas_bridge.md)。桥接头是 PIMPL 轻头，测试 TU 不含 SDL/GL/UI 头、普通 `int main` 即可，不链 SDL2main。

r4 注册表与主循环也编入 `mylib_engine`（r4 起该库 `DEPENDS` +`runtime`，链接时连带线程池/内存令牌/注册表实现），用法上先登记再使用：

```cpp
#include <engine/core/engine_registry.h>
#include <engine/core/engine_loop.h>

engine::core::register_engine_types();          // 幂等，可任意次调用
engine::core::engineLoop loop;
(void)loop.start();                             // 拉起/复用线程池 + 「engine」令牌
// … register_update / update / load_async …
(void)loop.stop();                              // 只清自家状态，不关全局线程池
```

消费方若触达 `engine.ui_canvas_bridge` 条目（`uiCanvasBridge` 符号面），链接面须按 r3 配方携带 ui/SDL/GL（门禁宏随 `mylib_engine` PUBLIC 传播，宏在而链接面缺则链接失败），详见 [core/engine_registry.md §2](core/engine_registry.md)。

r5 ECS 同样编入 `mylib_engine`（纯 CPU，无新增 DEPENDS）；`test_ecs` 因第 ⑧ 例触达 `engine_registry.o`，在桥接源编入时按 `test_engine_runtime` 先例条件携带 ui/SDL/GL 链接面（测试代码本身无运行期 GUI/GPU 门禁）。使用方只需：

```cpp
#include <engine/ecs/world.h>

struct position { float x = 0.0f, y = 0.0f, z = 0.0f; };  // 组件：可拷贝/可移动、POD-ish
struct velocity { float x = 0.0f, y = 0.0f, z = 0.0f; };

engine::ecs::world w;                       // 或经注册表 create_typed<world>("engine.ecs_world")
auto e = w.create_entity();                 // result<entity>
w.add_component<position>(e.value(), position{0.0f, 0.0f, 0.0f});
auto* p = w.get_component<position>(e.value());
for (auto [ev, pv, vv] : w.view_of<position, velocity>()) { (void)ev; /* … */ }
w.register_system("move", [](engine::ecs::world& ww, uint64_t) { /* … */ }, 0);
(void)w.update(0);                           // 或 bind_loop(engineLoop&)
```

完整约束（外部串行、指针失效、loop 生命周期）见 [ecs/world.md](ecs/world.md)。

### 5.2 最小示例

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

预期输出（已编译运行）：

```text
opengl ndc.z    = 0.961962
directx12 ndc.z = 0.980981
clip.w > 0      = true
```

### 5.3 易错点

> ⚠️ 不要用 GLM_FORCE_DEPTH_ZERO_TO_ONE 之类宏改深度口径，改用 `perspective(..., clip_space::directx12)`。

> ⚠️ 全部函数不校验参数、不返回错误码、不抛异常。`znear ≤ 0`、`aspect = 0`、`eye == target` 一类输入直接产出 inf / NaN，前置条件在调用处保证。

> ⚠️ GL 后端的窗口坐标原点在左下，传给 `unproject_screen` / `screen_to_ray` 前翻转 y：`y' = fb_height - 1 - y`。

> ⚠️ 欧拉角到矩阵的换算只走 `euler_yxz_to_matrix`，业务代码散写 `glm::rotate` 连乘会丢掉 YXZ 顺序约束。

> ⚠️ 宿主激活期间禁止创建/销毁未走宿主的无窗口 GL 上下文（旧路径 `gl_context` 析构会 `glfwTerminate()` 连坐销毁宿主 share group 全部窗口），须错峰在 `activate()` 之前或 `deactivate()` 之后；回滚开关 `MYLIB_RHI_CONTEXT_HOST=0`。

> ⚠️ ui 画布承接（r3）的场景只能挂一个 canvas：模式 A 不产生 ui 顶点、ui 批恒空，`end_frame` 才早退不覆盖引擎绘制；再加会产顶点的控件（label/button 等）即被清屏覆盖。GL 手工 VAO 属性必须在**绑定顶点缓冲之后**配置（`glVertexAttribPointer` 固化调用时刻的 `GL_ARRAY_BUFFER`），顺序反了三角形静默不上屏且 `glGetError` 全 0。

> ⚠️ `engineLoop::start/stop` 必须外部串行调用（同 `contextHost::activate` 口径）：二者自身无并发保护，start∥stop / start∥start 并发属数据竞争；可并发的只有 `is_running`/`frame_index` 查询与注册表操作。

> ⚠️ `stop()` 不关线程池、`start()` 不调 `Runtime::init`：池与令牌表是进程级共享资源，代关/重入会波及他方；进程级 Runtime 生命周期归宿主程序管理，且须保证 engineLoop `stop()` 先于 `Runtime` 收尾（`token()` 返回的裸指针在 Runtime 清表后失效）。

> ⚠️ `load_asset_async` 的缓冲必须由调用方 `engine_deallocate(ptr, size)` 归还且 size 与分配一致（MemoryToken 按 size 归还预算）；loader 抛异常时实现已当场归还，调用方不要再归还一次。

> ⚠️ 注册表条目只认 `engine.` 前缀内名字：`coordinate.h` 无条目（不注册是设计口径非遗漏）、ECS 条目为 `engine.ecs_world`（r5.4 已实登记，每次 create 独立世界）；`already_exists` 归一为幂等成功意味着「同名条目已存在」无法从返回值区分是自己上次登记还是他人注册（类型指纹缺失挂账，见 [core/engine_registry.md §3.4](core/engine_registry.md)）。

> ⚠️ ECS（r5）：world 的实体/组件变更必须外部串行（engineLoop 每个回调是独立并行 task，多回调触同一 world 须调用方串行）；`view` 构造与整轮遍历期间不得做结构变更（add/remove/destroy）；组件指针在迁移/回填后失效，须重新 `get_component`；`bind_loop` 捕获 world 的 `this`（world 须比 loop 长寿）且每 world 至多绑定一次。`exclude`/`any` 只是前向声明占位，实例化即编译失败，不是可用接口。

> ⚠️ 构型限制（r5.4，`test_ecs` 链接面）：`test_ecs` 目标**无条件创建**（8 金标纯 CPU，无运行期 GUI/GPU 门禁）；但第 ⑧ 例引用 `engine_registry.o`，桥接源编入时（`MYLIB_ENGINE_HAS_UI_BRIDGE`）该对象引用 `uiCanvasBridge` 符号 ⇒ 测试目标按 `test_engine_runtime` 先例条件携带 ui/SDL/GL 链接面。因此 **SDL2 在场而 ui 后端/OpenGL/GLEW 不齐（partial-UI）时 test_ecs 会链接失败**——目标仍无条件创建，区别于 r4 `test_engine_runtime` 的「条件不足不建目标」skip 策略；完整构型（SDL2 + ui 后端 + OpenGL/GLEW 齐备）或完全无 SDL2 的构型不受影响。

## 6 模块分工速查

| 能力 | 模块 | 入口 API | 详见 |
|---|---|---|---|
| 轴向常量 | core/coordinate.h | `kUpAxis` / `kForwardAxis` / `kRightAxis` | [core/coordinate.md §3.1](core/coordinate.md) |
| 透视投影 | core/coordinate.h | `perspective` | [core/coordinate.md §4.1.1](core/coordinate.md) |
| 正交投影 | core/coordinate.h | `ortho` | [core/coordinate.md §4.1.2](core/coordinate.md) |
| 相机视图矩阵 | core/coordinate.h | `look_at` | [core/coordinate.md §4.2.1](core/coordinate.md) |
| 欧拉角换算 | core/coordinate.h | `euler_yxz_to_matrix` | [core/coordinate.md §4.2.2](core/coordinate.md) |
| 窗口深度换算 | core/coordinate.h | `ndc_z_from_window_depth` | [core/coordinate.md §4.3.1](core/coordinate.md) |
| NDC / 屏幕反投影 | core/coordinate.h | `unproject` / `unproject_screen` | [core/coordinate.md §4.3.2](core/coordinate.md) |
| 屏幕拾取射线 | core/coordinate.h | `screen_to_ray` | [core/coordinate.md §4.3.4](core/coordinate.md) |
| 宿主激活 / 回滚 | core/context_host.h | `activate` / `deactivate` / `is_active` | [core/context_host.md §4.1](core/context_host.md) |
| 归并记账查询 | core/context_host.h | `logical_count` / `physical_count` / `physical_id_of` / `is_hosted` / `ref_count_of` | [core/context_host.md §4.2](core/context_host.md) |
| GL 线程纪律 | core/context_host.h | `is_thread_owner` / `gl_thread_violation_count` / `release_gl_claim` | [core/context_host.md §4.3](core/context_host.md) |
| 共存观测 | core/context_host.h | `coexist_warning_count` | [core/context_host.md §4.4](core/context_host.md) |
| 承接链路建立 / 跑帧 / 清理 | core/ui_canvas_bridge.h | `create` / `run_frames` / `shutdown` | [core/ui_canvas_bridge.md §4.2–§4.4](core/ui_canvas_bridge.md) |
| 观测面（帧/提交/错误计数） | core/ui_canvas_bridge.h | `stats` / `is_created` | [core/ui_canvas_bridge.md §4.1](core/ui_canvas_bridge.md) |
| GL 截屏证据（首末帧） | core/ui_canvas_bridge.h | `first_capture` / `last_capture` / `capture_width` / `capture_height` | [core/ui_canvas_bridge.md §4.5](core/ui_canvas_bridge.md) |
| 宿主衔接判定（`is_hosted` 输入） | core/ui_canvas_bridge.h | `native_context` | [core/ui_canvas_bridge.md §4.6](core/ui_canvas_bridge.md) |
| 引擎条目一站式登记 | core/engine_registry.h | `register_engine_types`（+ 分组 `register_engine_host_types` / `register_engine_render_types` / `register_engine_ecs_types`） | [core/engine_registry.md §4.2](core/engine_registry.md) |
| 条目名与存在性查询 | core/engine_registry.h | `kContextHostEntry` / `kUiCanvasBridgeEntry` / `has_engine_type` | [core/engine_registry.md §4.1–§4.2](core/engine_registry.md) |
| 宿主按名创建（可构造视图） | core/engine_registry.h | `contextHostSubsystem`（`create_typed<kContextHostEntry>`） | [core/engine_registry.md §4.3](core/engine_registry.md) |
| 主循环生命周期 | core/engine_loop.h | `start` / `stop` / `is_running` | [core/engine_loop.md §4.2](core/engine_loop.md) |
| 每帧回调与帧推进 | core/engine_loop.h | `register_update` / `clear_updates` / `update_count` / `update` / `run` / `frame_index` | [core/engine_loop.md §4.3](core/engine_loop.md) |
| 异步资源加载 | core/engine_loop.h | `load_async` / `load_asset_async` | [core/engine_loop.md §4.4](core/engine_loop.md) |
| 引擎内存令牌记账 | core/engine_loop.h | `engine_allocate` / `engine_deallocate` / `token` / `kEngineTokenName` | [core/engine_loop.md §4.5](core/engine_loop.md) |
| 实体生命周期 | ecs/world.h | `create_entity` / `destroy_entity` / `is_valid` | [ecs/world.md §4.1](ecs/world.md) |
| 组件增删查 | ecs/world.h | `add_component` / `remove_component` / `get_component` / `has_component` | [ecs/world.md §4.2](ecs/world.md) |
| 组合查询 | ecs/world.h | `view_of<Ts...>` | [ecs/view.md §4](ecs/view.md) |
| 系统注册与执行 | ecs/world.h | `register_system` / `run_systems` / `update` / `has_system` | [ecs/system.md §4](ecs/system.md) |
| ECS 帧打通 | ecs/world.h | `bind_loop` | [ecs/world.md §5.3](ecs/world.md) |
| ECS 观测面 | ecs/world.h | `entity_count` / `archetype_count` / `migration_count` / `invalid_handle_count` | [ecs/world.md §4.5](ecs/world.md) |
| ECS 注册表条目 | core/engine_registry.h | `kEcsWorldEntry` / `register_engine_ecs_types` | [core/engine_registry.md §4.4](core/engine_registry.md) |

## 7 依赖与平台

依赖树：

```text
使用方源码
├── include/engine/core/coordinate.h        （r1，header-only）
│   ├── glm（vec3 / vec4 / mat4 / rotate）
│   └── <cmath>（std::tan）
├── include/engine/core/context_host.h      （r2，需链接 mylib_engine）
│   ├── mylib/result.hpp
│   ├── rhi（context.h 提供器槽 / backend_registry / 具体后端上下文）
│   ├── message（_inf / _war 日志）
│   └── GLFW + GL/D3D12（经 rhi 后端，USE_GLFW / MYLIB_RHI_HAS_* 门控）
├── include/engine/core/ui_canvas_bridge.h  （r3，同编 mylib_engine，SDL2 门禁）
│   ├── mylib/result.hpp（仅此 + 标准库 + rhi::context 前置声明，PIMPL 轻头）
│   └── 实现 TU 才引入：UI/Window（window_manager/scene/canvas/适配器）+ rhi（sdl2::window/device/后端）+ SDL2 + message
├── include/engine/core/engine_registry.h   （r4，同编 mylib_engine，DEPENDS +runtime）
│   ├── mylib/result.hpp + <cstddef>/<cstdint>/<string> + rhi::context 前置声明
│   └── 实现 TU 才引入：runtime/registry/type_registry.hpp + context_host.h + ui_canvas_bridge.h（MYLIB_ENGINE_HAS_UI_BRIDGE 门禁）
├── include/engine/core/engine_loop.h       （r4，同编 mylib_engine，DEPENDS +runtime）
│   ├── mylib/result.hpp
│   ├── runtime/memory/memory_token.hpp + runtime/task_token.hpp + runtime/thread_pool.hpp（模板内 submit 需完整定义）
│   └── 实现 TU 才引入：runtime/runtime.hpp（Runtime::token / create_token）+ context_host.h（宿主认领）
└── include/engine/ecs/world.h              （r5，同编 mylib_engine，纯 CPU 无 SDL/rhi/UI 依赖）
    ├── mylib/result.hpp + entity.h / storage.h / system.h / view.h + 标准库
    └── 实现 TU 才引入：engine/core/engine_loop.h（bind_loop 的 register_update）
```

坐标层没有平台专属头文件，没有 `#ifdef` 平台分支，后端差异全部走 `clip_space` 参数；r2 宿主实现（src/engine/context_host.cpp）与 r3 桥实现（src/engine/ui_canvas_bridge.cpp）按构建条件分支（`MYLIB_RHI_HAS_OPENGL`/`MYLIB_RHI_HAS_DX12`/`USE_GLFW`，条件与 rhi 后端目标存在性严格一致），r3 另有 **SDL2 编译期门禁**（`find_package(SDL2 QUIET)` 未命中则该 .cpp 不编入）。r4 两个实现（src/engine/engine_registry.cpp、src/engine/engine_loop.cpp）无平台分支——纯 CPU 路径（注册表/线程池/内存令牌）不依赖 GUI/GPU；仅注册表经 `MYLIB_ENGINE_HAS_UI_BRIDGE` 宏门禁决定桥接条目是否登记（宏与桥接源编入条件逐字一致）。r5 ECS 四个实现（src/engine/ecs/*.cpp）纯 CPU、无平台分支、无 SDL/rhi/UI 依赖；`engine.ecs_world` 条目无条件登记。

| 后端 | NDC z | NDC y | 实现方式 |
|---|---|---|---|
| OpenGL 系 | `[-1, +1]` | 向上 | `perspective` / `ortho` 的 `opengl` 分支，深度换算 `2d - 1` |
| DirectX12 系 | `[0, +1]` | 向上 | 对应 `directx12` 分支，深度换算 `d` |
| Vulkan（预留） | `[0, +1]` | 向下 | 未启用；接入时新增枚举值，在矩阵里做 Y 翻转或负视口，不得复用 `directx12` |

宿主侧后端差异：GL 归并到同适配器 share group、DX12 归并到同 LUID 单 device（判据 `GetAdapterLuid`）；宿主不接管的后端（vulkan/webui/未构建后端）经提供器回退 registry 旧路径。

桥接侧（r3）后端差异：GL = 真验证路径（91 帧无错 + `glReadPixels` 像素断言 + 首/末帧 BMP 截图）；DX12 = 链路级冒烟（能创建、能提交、帧循环跑完，呈现时长同为 91 帧 × 60ms），不验证像素——**定性以 [core/ui_canvas_bridge.md §6.2](core/ui_canvas_bridge.md) 的用户复核更正为准（DX12 管线实际正常，测试留痕口径不改）**。

## 8 手册使用建议

1. 第一次接入看本页 §4 公共约定和 §5 最小开始，先把坐标与深度口径对上。
2. 查参数、返回值与边界行为看 [core/coordinate.md](core/coordinate.md) 的 §4 API 参考和 §5.5 边界行为。
3. 排查深度、拾取或旋转方向不对，看 [core/coordinate.md](core/coordinate.md) 的 §5.1 深度口径对照、§5.3 旋转语义与 §8 常见问题。
4. 接入/排查上下文物理共享看 [core/context_host.md](core/context_host.md)：透明接入与回滚三态见 §5.1，GL 线程独占与共存约束见 §5.3/§5.4，spike 实测依据见 §6，验收覆盖见 §7，常见问题见 §8。
5. 接入 ui 画布承接看 [core/ui_canvas_bridge.md](core/ui_canvas_bridge.md)：承接原理与帧时序见 §1/§3，链接配方见 §2，GL 渲染链路与「三角形不上屏」排查见 §5，DX12 定性更正见 §6，测试与截图产物见 §7，常见问题见 §8。
6. 接入引擎子系统注册表看 [core/engine_registry.md](core/engine_registry.md)：条目清单与分组拓扑见 §3，注册 API 与幂等口径见 §4/§5.2，桥接门禁宏见 §5.3，同名异类型挂账与 FAQ 见 §3.4/§7。
7. 搭引擎主循环看 [core/engine_loop.md](core/engine_loop.md)：生命周期与进程级资源共享见 §3.1，帧执行时序见 §3.2，config 默认值见 §3.4，宿主认领与串行口径见 §5.2/§5.3，「三不原则」边界见 §5.4，测试覆盖见 §6。
8. 接入 ECS 看 [ecs/world.md](ecs/world.md)：实体/组件生命周期与指针失效见 §5.1/§5.2，系统与 loop 打通见 §5.3，线程与生命周期硬约束见 §5.5；存储与迁移语义见 [ecs/storage.md](ecs/storage.md)，查询窗口见 [ecs/view.md](ecs/view.md)，系统序见 [ecs/system.md](ecs/system.md)。

## 9 验收口径（r1–r5 全阶段收口）

ctest `tests/engine` **6/6 全过**（游戏引擎基建 r1–r5 全阶段收口，2026-10-22；r5.4 轮实测）：

| 目标 | 用例数 | 归属 |
|---|---|---|
| `test_coordinate` | 12 | r1 坐标层 |
| `test_context_spike` | 5 | r2 实测探针 |
| `test_context_host` | 9 | r2 宿主 |
| `test_ui_canvas_bridge` | 3 | r3 承接桥 |
| `test_engine_runtime` | 9 | r4 注册表 + 主循环（真空 0/9；纯 CPU 路径真跑不真空） |
| `test_ecs` | 8 | r5 ECS 全阶段（实体/存储/视图/系统调度/注册表条目；真空 **0/8**，ctest 编号 **#251**，ctest 总量 **251**） |
| `test_depth_backproject_cv` | 5 | T7 CV 内参适配头（双向转换/往返/重载一致/全 0 内参；ctest 编号 **#314**，全绿 5/5） |

质量门：r4 轮 PASS-with-fixes（1×P1 宿主认领归属 + 5×P2）→ 修复轮 6 项全闭环；r5.3 质量轮闭环后，r5.4 注册表接线 + 文档收口轮实测 `test_ecs` **8/8**、r1–r4 回归 **5/5**，注册表新增条目未破坏 r4 幂等/names 断言。挂账（如实）：① runtime `TypeRegistry` 无类型指纹、同名冲突靠 `engine.` 前缀规避（runtime 改动另轮）；② `engineLoop` start/stop 外部串行口径；③ `transform_node` 反向 yaw 已知偏差（r1 记录，留待适配层）；④ ECS 的 `exclude`/`any` 修饰词、并行 system 调度、空桶回收、场景树迁移均为后续轮次（接口/结构位已预留，不锁死设计）。

构型注：`test_ecs` 无条件创建；partial-UI 构型（SDL2 在场而 ui 后端/OpenGL/GLEW 不齐）下会链接失败，详见 §5.3。

## 10 asset 模型层（模型解析与分发）

> 适用范围：include/engine/asset/model/ + src/engine/asset/model/（6 头 + 8 源，同编 `mylib_engine`，纯 CPU 无 SDL/GUI 门禁）；6 个头文件各成一本手册，`pmx_texture.cpp` 无独立头文件，按纯实现 TU 单独成册，交叉链接见 §10.3。

### 10.1 模块定位

模型层 = **engine 自研 3D 模型解析**（glTF/GLB、OBJ、PMX 2.0/2.1、STL；D11：模型层**零 rhi 依赖**，不复用 `rhi/asset` 任何加载器，glTF 的 JSON 走自研 `parser::json::json_value` 不用 nlohmann，D12）+ **懒加载共享缓存分发器** `engine::asset::modelDispatcher`——对外只发**非拥有裸指针**，缓存以 `unique_ptr` 持有模型唯一实例，多外部实例经**同一分发器实例**共享同一份实际模型（同 key 恒同指针），跨分发器实例不共享（D2/D8）；借出计数 + LRU + 字节预算（默认 512 MiB，`0` = 不限制，D5）、单锁锁内含加载（D9）、编译期固定路由表（D7）、弱一致观测面 `modelCacheStats`。基类 `model` 只存「格式 + 规范化路径」，格式内容只在派生类（`gltfModel` / `objModel` / `pmxModel` + 目录组 `pmxGroupModel`，D14：`format=pmx` + 目录 = 一个缓存条目；2 期 T1 起 `stlModel`，`format=stl`）。`rhi/asset` 的加载器/缓存三头（`asset_manager.h`/`gltf_loader.h`/`rhi_asset_tests.h`）已加 deprecated 头注——职责移交本层，代码不删不迁，「rhi/asset 退役」另立 backlog（D11）。

### 10.2 依赖树（头文件内部引入）

```text
model_format.h        — modelFormat 枚举 + from_extension / to_string（仅 STL）
model.h               — 基类 model（格式 + 规范化路径，非拷贝非移动、byte_size 纯虚）
├── model_format.h + <cstddef>/<string>
gltf_model.h / obj_model.h / pmx_model.h / stl_model.h — 四派生类 + 各自内容结构 + parse_* 入口
├── model.h + mylib/result.hpp + STL（内容结构为 engine 自有轻量布局；**零 rhi、零 parser 进头**）
├── stl_model.h 另含 1 期兼容层：struct stl_triangle + class stl_model（接口零变化，load 实现已移入 TU）
└── pmx_model.h 另含 T9：pmxImage / resolve_pmx_texture_path / load_pmx_texture（贴图路径与解码契约）
model_dispatcher.h    — 分发器 modelDispatcher + 观测面 modelCacheStats（cacheEntry 头内完整定义）
├── mylib/result.hpp + <atomic>/<cstddef>/<cstdint>/<list>/<memory>/<mutex>/
│   <string>/<string_view>/<unordered_map>
└── class model; enum class modelFormat : uint32_t;   ← 前置声明（不 include model.h / model_format.h）

src/engine/asset/model/*.cpp（8 个实现 TU）
├── gltf_model.cpp → parser/json/json_value（自研 JSON，D12；只进本 TU，不进头）
├── obj_model.cpp / pmx_model.cpp / stl_model.cpp → file/file.hpp（宽路径读取，中文路径 UTF-8 安全，D16）
├── pmx_texture.cpp → stb_image.h + file/file.hpp（内存解码与宽路径读取；stb 符号 TU 内私有）
├── model_dispatcher.cpp → 四派生类头 + file/path.hpp（cwd 现场绝对化）+ message/print.hpp
└── 8 个 TU 经 mylib_engine 携带 parser 依赖（D12：engine DEPENDS = rhi message runtime parser）
```

**对外入口一行速查：**

- 解析入口（各派生类头）：`parse_gltf(path)` / `parse_obj(path)` / `parse_pmx(path)` / `parse_pmx_group(path)` / `parse_stl(path)` → `mylib::result<对应内容/模型>`，错误详情进 message；**loader 禁止回调 `modelDispatcher` 公开接口**（锁内重入 = 死锁）。
- 分发器（`model_dispatcher.h`）：`acquire(path, format) → result<model*>`、`release(model*) → result<void>`、`unload(path, format) → result<void>`、`clear() → size_t`、`set_budget(size_t)`、`stats() → modelCacheStats`；每次 `acquire` 成功必须恰好配对一次 `release`（跨帧/跨系统持有必须重新 acquire，不缓存裸指针）。

### 10.3 模块分工速查

| 能力 | 模块 | 入口 API | 详见 |
|---|---|---|---|
| 格式枚举与扩展名推断 | asset/model/model_format.h | `modelFormat` / `from_extension` / `to_string` | [asset/model/model_format.md](asset/model/model_format.md) |
| 模型基类（格式 + 位置） | asset/model/model.h | `format` / `path` / `byte_size` | [asset/model/model.md](asset/model/model.md) |
| glTF/GLB 解析与内容结构 | asset/model/gltf_model.h | `parse_gltf` / `gltfModel::scene` | [asset/model/gltf_model.md](asset/model/gltf_model.md) |
| OBJ 解析与内容结构 | asset/model/obj_model.h | `parse_obj` / `objModel::document` | [asset/model/obj_model.md](asset/model/obj_model.md) |
| PMX 解析与内容结构（单模型 / 目录组） | asset/model/pmx_model.h | `parse_pmx` / `parse_pmx_group` / `pmxModel::document` / `pmxGroupModel::member` / `texture_base_dir` | [asset/model/pmx_model.md](asset/model/pmx_model.md) |
| PMX 主贴图路径解析与 RGBA8 解码 | asset/model/pmx_model.h（声明） + src/engine/asset/model/pmx_texture.cpp（实现） | `resolve_pmx_texture_path` / `load_pmx_texture` | [asset/model/pmx_texture.md](asset/model/pmx_texture.md) |
| 懒加载共享缓存分发器 | asset/model/model_dispatcher.h | `acquire` / `release` / `unload` / `clear` / `set_budget` / `stats` | [asset/model/model_dispatcher.md](asset/model/model_dispatcher.md) |
| STL 解析与内容结构（2 期 T1 升格为正式格式） | asset/model/stl_model.h | `parse_stl` / `stlModel::document` / `stlDocument` / 兼容层 `stl_model::load` | [asset/model/stl_model.md](asset/model/stl_model.md) |

构建：8 个 `.cpp` 已编入 `mylib_engine`（`src/engine/CMakeLists.txt` SOURCES 包含 `pmx_texture.cpp` 与 2 期 T1 新增的 `stl_model.cpp`，DEPENDS 为 `rhi message runtime parser`）；使用方按需包含 `engine/asset/model/` 下的头并链接 `mylib_engine`。
