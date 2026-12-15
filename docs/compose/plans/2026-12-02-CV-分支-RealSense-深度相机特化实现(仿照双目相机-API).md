# CV 分支 RealSense 深度相机特化实现（仿照双目相机 API）

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-12-02T12:44:46.963Z
> 会话：s-4753f32144（session-cb259086-fa44-48f4-b3a0-add324bc542a）
> 路线裁定：先跑 T1,T2（基础层，可并行），再 T3,T4（两个相机，互不共享源文件但共享 camera_base.h，严格串行），然后 T5,T6（依赖两个相机的最终接口），再 T7,T8（文档层），最后 T9 最终质量轮全量覆盖。

---

## 0. 目标与范围

在 CV 分支新增 RealSenseCamera，对外 API 形状对齐现有 StereoCamera（init/get_color_image/get_depth_image/get_left_ir_image/get_right_ir_image），内部改用 librealsense2 的 rs2::pipeline 拉取 color+depth+IR1+IR2 四路硬件同步流，深度直出公制米（CV_32FC1，无效 0.0f）。为让两种深度相机单位统一，同时给 StereoCamera 加 stereo_calibration（CameraIntrinsics + baseline_m，默认内置目标设备 HBVCAM-W2280U3-2 规格推算的 fx=fy=1000/cx=640/cy=360/1280×720/B=0.06m），get_depth_image 默认返米、内参置全 0 可退回视差，新增 depth_unit() 让消费方判定当前单位。CameraIntrinsics POD 与 DepthUnit 枚举落 camera_base.h 供两个相机共用；CameraBase 新增默认实现的虚预览钩子 on_preview()，RealSenseCamera 覆写为 RGB/深度/IR1/IR2 四面板。构建侧走 src/parser 范式 A：find_package(realsense2 CONFIG QUIET) + MYLIB_HAS_REALSENSE 宏，无 SDK 时用 stub TU 顶替实装 TU，公有头以 PIMPL 隔离 librealsense。engine 侧新建 depth_backproject_cv.h，用 __has_include 包裹 CameraIntrinsics → engine::core::camera_intrinsics 的 operator=，保持 engine 对 CV 的零依赖。同步新增测试、手册页与 examples/yolov8_demo 的 Depth 分支接入。真机不在手，验收停在编译/降级/单测/文档一致性，真机行为列入手册待确认。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 公有头零 librealsense 泄漏** | include/CV/camera/realsense_camera.h 只前向声明 impl，不得出现 rs2:: 或 librealsense2 头；引擎/消费方不因 include 本头而需要 SDK | grep realsense_camera.h 中 rs2_|rs2::|librealsense 零命中；在无 MYLIB_HAS_REALSENSE 的 TU 中 include 该头可独立编译 |
| **C2 无 SDK 可编译可链接** | realsense2 未找到时 mylib_CV 仍能构建，RealSenseCamera 符号存在但每个方法返回 false 并打一次日志，不崩溃不静默 | 临时改 CMake 强制 REALSENSE_FOUND=FALSE 构建 mylib_CV 通过；构造并调用各方法得到 false + 日志 |
| **C3 深度单位单一事实源** | depth_unit() 必须与实际像素值单位严格一致，不得出现声明米而写入视差（或反之） | 单测：双目未标定 → depth_unit()==disparity 且 get_depth_image 值域含 -1000；双目标定 → meters 且无效为 0.0f；RealSense → meters 且无效为 0.0f |
| **C4 内参默认值来自规格推算且可关闭** | StereoCamera 默认标定 = fx=fy=1000（EFL 3.0mm / 像素 3μm）、cx=640、cy=360、1280×720、baseline 0.06m；set_calibration 传全 0 后必须退回视差 | 单测断言默认 calibration() 各字段；传全 0 后 depth_unit()==disparity 且换算不再发生 |
| **C5 现有相机行为除深度单位外零变更** | RgbCamera 完全不受影响；StereoCamera 除 get_depth_image 单位与新增接口外，采集/拆分/GPU-CPU 管线/参数语义逐项不变 | git diff 中 camera_base.h 的 cap_ture_loop 原 imshow 块逐字迁入 on_preview() 默认实现；stereo_camera.cpp 的 init/depth_thread_func/stereo_depth_cpu/stereo_depth_gpu 无逻辑改动 |
| **C6 四路流与降级路径明确** | 默认启用 color+depth+IR1+IR2 各 640×480@30；任一路协商失败必须报出具体失败流并返回 false，不得静默少流 | 代码路径审查 + 日志字符串核对；无设备时 init 返回 false 且日志指明无可用设备 |
| **C7 对齐语义与尺寸联动** | align_to_color 默认开；开启时深度图尺寸=彩色分辨率、内参随之切换；IR 不受对齐影响（SDK 不支持 IR→color 对齐） | 审查 get_depth_intrinsics 在 align 开关两态下返回不同 width/height；手册易错点写明三图尺寸可能不一致 |
| **C8 engine 对 CV 零依赖** | engine 的 CMake 不新增 CV 依赖；depth_backproject_cv.h 用 __has_include 守卫，CV 缺席时该头仍可被 include 且不报错 | src/engine/CMakeLists.txt 的 DEPENDS 列表无 CV；单独编译一个只 include depth_backproject_cv.h 的 TU 通过 |
| **C9 注释与命名合规** | 新增 .h/.cpp 注释不含 **、反引号、三反引号、emoji；类名大驼峰、文件名蛇形、成员尾下划线、常量 k 前缀 | 按 STANDARDS §3.2 逐项 grep 新增文件；§7 自查清单过一遍 |
| **C10 新测试合规且无设备软跳过** | test_cv_realsense_camera 用 debug::test 框架并注册 CTest；无设备时 return 0 软跳过；纯函数断言在设备探测之前执行 | tests/cv/CMakeLists.txt 有对应 mylib_add_simple_test；实跑无设备时 exit 0 且纯函数断言已执行 |
| **C11 vcpkg 清单与全局模式双通** | vcpkg.json 增加 realsense2；当前 build/ 全局模式立即可验证，清单模式需用户重装依赖后同样可验证 | vcpkg.json 解析通过；build/ 增量构建通过；记录清单模式待用户重装 |
| **C12 examples 聚合构建通过** | yolov8_demo 的 Depth 分支解禁后 examples 聚合目标仍能编译 | 构建 examples 聚合目标成功 |
| **C13 手册与代码同轮同步** | 新增/变更的每个公有头都有同名手册页，cv/README.md 四张表全部登记，engine README 登记新适配头 | 逐表核对登记项；新页按 engine 样式含 7 章 + 页首引言块 + 交叉链接 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| include/CV/camera/ 头文件数 | 4（camera_base / camera_backend_utils / rgb_camera / stereo_camera） | 5（+ realsense_camera.h） |
| RealSenseCamera 类 | 不存在；examples/yolov8_demo 中 CameraKind::Depth 注释「库无 RGB-D 实现」并禁用 | 存在，无 SDK 时降级为返回 false；Depth 分支解禁可用 |
| librealsense2 依赖声明 | vcpkg.json 无 realsense2；全局安装树已有 2.56.5；build/ 从未 find_package 过它 | vcpkg.json 声明 realsense2；src/CV/CMakeLists.txt 用 CONFIG QUIET 探测并定义 MYLIB_HAS_REALSENSE |
| get_depth_image 单位 | 双目恒返视差（CV_32FC1，无效 -1000.0f）；无任何公制换算能力 | 双目默认返米（无效 0.0f），内参全 0 退回视差（无效 -1000.0f）；RealSense 返米（无效 0.0f）；depth_unit() 可查询 |
| 相机内参暴露 | 无（CV 分支零内参/标定代码） | CameraIntrinsics POD 在 camera_base.h；双目 stereo_calibration（内参+基线）可设可查；RealSense 可查深度/彩色内参与 depth_scale |
| 预览能力 | CameraBase 只 imshow 彩色单窗；cap_ture_loop 非虚、无扩展点 | CameraBase 新增默认实现的虚钩子 on_preview()（默认行为逐字等于现有 imshow 块）；RealSenseCamera 覆写为 RGB/深度/IR1/IR2 四面板 |
| engine 跨分支内参转换 | 无；engine 与 CV 互不引用 | include/engine/core/depth_backproject_cv.h 提供 __has_include 守卫的 operator=，engine 仍不依赖 CV |
| CV camera 手册页数 | 4 页（camera_base / camera_backend_utils / rgb_camera / stereo_camera） | 5 页（+ realsense_camera.md）；camera_base.md 与 stereo_camera.md 同步新增内容；cv/README.md 四表登记 |
| 相机测试 | 3 个 demo（test_cv_camera_upscale / test_cv_camera_interpolation / test_cv_stereo_camera），双目按视差断言 | 4 个（+ test_cv_realsense_camera）；双目测试改米制断言 |
| 真机验收 | 设备不在手；注册表仅存 VID_8086&PID_0B3A 历史残留，驱动活动设备表无该设备 | 本轮不做真机验收，真机行为逐项写入手册「待确认」章节 |

## 3. 明确不做

- 不做 get_point_cloud()：用户未选，双目也不提供点云；点云仍由 engine/core/depth_backproject.h 在调用方完成
- 不做 RealSense 后处理滤镜参数结构（spatial/temporal/hole-filling/threshold 的 realsense_params）：只保留 set_option/get_option 字符串透传作为扩展接口
- 不改动 StereoCamera 的视差计算管线（GPU 四段 dispatch、CPU SGBM、EMA、散斑过滤、内存池）
- 不做双目真机标定：内参来自 HBVCAM-W2280U3-2 规格书推算（EFL 3.0mm / 像素 3μm / 中心点 / 60mm 基线），不是实测标定结果
- 不实现 DX12 深度路径（与既有 stereo 现状一致，仍只有 OpenGL）
- 不做真机验收：设备不在手，本轮验收停在编译、降级路径、纯函数单测与文档一致性
- 不改 examples/Robot Control 的点云链路与 topic_msgs 深度格式
- 不把 rs2 类型引入任何公有头，不新增 rs2 相关的公共枚举
- 不为 RealSense 单独新建库目标（保持编入 mylib_CV，避免改动 cmake/InstallRules.cmake 的导出集）
- 不重构 CameraBase 的 cap_ture_loop 为虚函数（改用新增虚钩子，保持既有行为逐字不变）

## 4. 关键决策

- RealSense D400 系列本身就是主动红外双目相机（左/右成像器 + 可选 IR 投影器 + D4 视觉处理器算视差），因此 get_left_ir_image / get_right_ir_image 对应 RS2_STREAM_INFRARED 的 index 1/2（Y8 已校正格式），API 形状对得上双目而非硬凑
- IR 流无法对齐到彩色（SDK 只支持 depth↔color 对齐），故 align_to_color 开启时深度图尺寸变为彩色分辨率而 IR 保持 IR 分辨率，三图尺寸可能不一致，须写入手册易错点
- CameraIntrinsics POD 与 DepthUnit 枚举落 camera_base.h：两个相机都要用，放 realsense_camera.h 会让 stereo_camera.h 反向 include 它造成两个相机头耦合
- 深度换算在 StereoCamera 内部完成（depth_compute_once 内换算后写缓存），使缓存内容与 depth_unit() 恒一致，避免 get_depth_image 每次读时换算
- 双目米制无效值用 0.0f、视差模式保留 -1000.0f：分单位哨兵，由 depth_unit() 区分；RealSense 同样用 0.0f，两种相机的米制判据统一为 z > 0
- StereoCamera 默认内置 HBVCAM 内参使默认就返米，set_calibration 传全 0 退回视差——同时满足「统一返米」与「可退回旧语义」两个诉求
- 无 SDK 时用 stub TU 顶替实装 TU（而非整目标 return），保证类符号始终存在、消费方代码无需 #if
- CameraBase 新增 protected virtual on_preview()，默认实现逐字迁移现有 imshow + waitKey + ESC 块，RgbCamera 与 StereoCamera 行为零变更
- engine 适配头单独建 depth_backproject_cv.h，不写进 depth_backproject.h：__has_include 判断的是头是否存在而非是否被使用，写在主头会让所有引用反投影的 TU 都被拉进 opencv
- engine 适配头的 __has_include 守卫目标从 realsense_camera.h 改为 camera_base.h（内参类型落位变更后，camera_base.h 才是 CV 可用的准确判据），仍保持 engine 对 CV 零依赖
- 默认流参数全 640×480@30：四路同分辨率带宽最省，对齐后深度也是 640×480，三图尺寸一致，消费方最省心
- yolov8_demo 采用「统一换算成米后再处理」：双目与 RealSense 都出米，box 深度中位数与标签 z=%.2fm 单一路径，无需按相机类型分支

## 5. 风险

- 真机不在手：四路流同时开启的实际带宽、D435 在 640×480 下四路是否都能协商成功、depth_scale 实测值、align 后内参是否如预期切换，全部无法验证，只能写入手册待确认
- 双目内参来自规格书推算而非实测标定：EFL 3.0mm / 像素 3μm 得 fx=fy=1000 是理想值，实际镜头畸变、装配误差与真实基线会使米制深度有系统偏差；手册须明确写这是名义值，生产使用前需实测标定
- 双目默认行为从视差改为米是破坏性变更：现有 test_cv_stereo_camera 与 yolov8_demo 两个消费方必须同轮改完，遗漏任何一个都会出现单位错配的静默错误
- librealsense2 是 SHARED 库：realsense2.dll 需随 exe 部署。vcpkg AppLocal 在本仓库已生效，但清单模式配置需用户重装依赖才能拿到 SDK，本轮只能验证全局模式
- stub TU 与实装 TU 互斥靠 CMake 条件保证：若后续有人误把两个 TU 都加进源列表，会出现重复定义链接错误；需在 CMake 注释中写明互斥约定
- on_preview 默认实现沿用现有不加锁读取 m_color_image 的写法：这是既有行为，改造后不变；但 RealSenseCamera 覆写时必须自己加锁，否则四面板会读到半帧
- `CV::CameraIntrinsics` 与 `engine::core::camera_intrinsics` 是同构但刻意不同名的两个类型：字段顺序、类型、默认值与 `valid()` 语义必须永远一致，靠 engine 侧适配头的逐字段 `operator=` 与手册交叉引用约束；只改一侧不会编译失败（两者是各自独立的类型，没有共享声明），而是会在互转时字段错位或漏拷，因此必须逐字段拷贝而非 `memcpy`，并靠手册交叉引用保证两侧同轮同步修改

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T1 · CameraBase 扩展：内参 POD + DepthUnit + 预览钩子

**路线：** 路线 1
**改动意图：** 在 camera_base.h 的 namespace CV 内新增 CameraIntrinsics POD（fx/fy/cx/cy/width/height + valid()）与 enum class DepthUnit { disparity, meters }，供两个相机共用。新增 protected virtual void on_preview()，默认实现必须逐字迁移 cap_ture_loop 现有的 m_show_flag 判断 + cv::imshow + cv::waitKey(1)==27 + destroyWindow + set_show(false) 整块，cap_ture_loop 内原块替换为一次 on_preview() 调用。默认实现保持现有不加锁读取 m_color_image 的行为，避免引入新的并发语义。
**涉及范围：** include/CV/camera/camera_base.h；docs/开发手册/cv/camera/camera_base.md

**质量门：**

- [ ] CameraIntrinsics 与 DepthUnit 在 camera_base.h 内定义，不引入任何新 include
- [ ] on_preview() 为 protected virtual，默认实现与迁移前 imshow 块语义逐字一致（含 ESC 关窗）
- [ ] cap_ture_loop 只在原位置改为调用 on_preview()，其余逻辑（swap 缓存、帧率控制）零改动
- [ ] RgbCamera 与 StereoCamera 不覆写 on_preview 时行为与改造前完全一致
- [ ] 注释不含 **、反引号、代码围栏与 emoji（STANDARDS §3.2）

### T2 · 构建接入：vcpkg 清单 + realsense2 探测 + 条件源与降级宏

**路线：** 路线 1
**改动意图：** vcpkg.json 依赖数组新增 realsense2。src/CV/CMakeLists.txt 照 src/parser 范式 A：find_package(realsense2 CONFIG QUIET)，找到则 target_link_libraries(mylib_CV PUBLIC realsense2::realsense2) 并 target_compile_definitions(mylib_CV PUBLIC MYLIB_HAS_REALSENSE=1)，源列表加入 camera/realsense_camera.cpp；未找到则 message(STATUS) 说明降级并加入 camera/realsense_camera_stub.cpp。两文件互斥，绝不同时编入。保持现有静态源列表风格，只在 camera 段做条件拼装，不引入整目标 return。
**涉及范围：** vcpkg.json；src/CV/CMakeLists.txt；cmake/Variables.cmake（如需开关）

**质量门：**

- [ ] vcpkg.json 为合法 JSON 且依赖含 realsense2
- [ ] 找到 SDK 时链接 realsense2::realsense2 并定义 MYLIB_HAS_REALSENSE=1
- [ ] 未找到时只编入 realsense_camera_stub.cpp 并打印降级 STATUS，不报错不中断配置
- [ ] 两个 TU 互斥，构建产物中不同时存在两份同名符号
- [ ] 不新建库目标，cmake/InstallRules.cmake 的导出集无需改动

### T3 · RealSenseCamera 模块：公有头 + PIMPL 实装 + stub 降级

**路线：** 路线 1
**改动意图：** 公有头继承 CameraBase，只前向声明 struct impl 并持 unique_ptr，零 librealsense 类型。对外接口：init(int device_id, int fps=30, bool show=false) override（索引口径来自 enumerate_realsense_devices 的顺序）、init(const std::string& serial, int fps=30, bool show=false) 序列号重载、get_depth_image override、get_left_ir_image、get_right_ir_image、get_color_image（基类已有，实现 cap_ture_frame 即可）、depth_scale()、get_depth_intrinsics()、get_color_intrinsics()、set_align_to_color(bool) / align_to_color()、set_option(std::string, float) / get_option(std::string, float&) 透传、depth_unit() 恒 meters。实装 TU：rs2::pipeline 配 color BGR8 640x480@30 + depth Z16 640x480@30 + IR1/IR2 Y8 640x480@30；cap_ture_frame 内 wait_for_frames + 可选 rs2::align(RS2_STREAM_COLOR) + 逐流 map 到 cv::Mat 并发布到缓存；on_preview 覆写为 RGB/深度(伪彩)/IR1/IR2 四面板。深度 Z16 乘 depth_scale 转 CV_32FC1 米，原始 0 保持 0.0f 作为无效哨兵。stub TU：所有方法返回 false 或零值，构造与 init 各打一次降级日志。
**涉及范围：** include/CV/camera/realsense_camera.h；src/CV/camera/realsense_camera.cpp；src/CV/camera/realsense_camera_stub.cpp

**质量门：**

- [ ] 公有头 grep rs2_|rs2::|librealsense 零命中，只前向声明 impl
- [ ] 四路流按 640×480@30 请求，任一路失败返回 false 且日志指明失败流名
- [ ] get_depth_image 输出 CV_32FC1 米，无效像素为 0.0f，与 depth_unit()==meters 一致
- [ ] align_to_color 默认 true，开关切换后 get_depth_intrinsics 的 width/height 随之切换
- [ ] 序列号重载与索引重载都能定位设备，索引越界返回 false 并打日志
- [ ] stub TU 提供全部同名符号，每个方法返回 false 并只打一次降级日志
- [ ] 析构顺序：先 stop() 再释放 impl（pipeline 必须先停止再析构，避免回调期悬空）

### T4 · StereoCamera 米制改造：标定结构 + 换算 + DepthUnit

**路线：** 路线 1
**改动意图：** 新增 struct stereo_calibration { CameraIntrinsics intrinsics; float baseline_m; bool valid() const; }，成员默认值为目标设备 HBVCAM-W2280U3-2 规格推算：fx=fy=1000（EFL 3.0mm / 像素 3μm）、cx=640、cy=360、width=1280、height=720、baseline_m=0.06。新增 set_calibration(const stereo_calibration&) 与 calibration() 快照（互斥保护，与 set_depth_params 同款风格）、depth_unit()。depth_compute_once 在写出缓存前按标定换算：标定有效时 Z = fx * baseline_m / d，d <= 0 或 d <= -999 的像素写 0.0f；标定无效（全 0）时保持视差原值不动。get_depth_image 不做换算，直接 clone 缓存，保证缓存与 depth_unit() 恒一致。cap_ture_frame / init / depth_thread_func / stereo_depth_cpu / stereo_depth_gpu / ensure_* 全部零改动。
**涉及范围：** include/CV/camera/stereo_camera.h；src/CV/camera/stereo_camera.cpp

**质量门：**

- [ ] stereo_calibration 默认值逐字段等于规格推算值（1000/1000/640/360/1280/720/0.06）
- [ ] set_calibration 传全 0 后 depth_unit() 返回 disparity 且换算不再发生
- [ ] 标定有效时 depth_unit() 返回 meters 且无效像素为 0.0f（不再是 -1000.0f）
- [ ] 换算发生在 depth_compute_once 内、写缓存之前，get_depth_image 只 clone
- [ ] 现有视差管线（GPU 四段 dispatch / CPU SGBM / EMA / 散斑）逻辑零改动
- [ ] calibration() 与 set_calibration 用独立互斥锁，不与 m_depth_params_mutex 混用

### T5 · 测试：新增 RealSense 测试 + 双目测试改米制

**路线：** 路线 1
**改动意图：** 新增 test_cv_realsense_camera.cpp 用 debug::test 框架并注册 CTest。结构：先跑不依赖硬件的纯函数断言（CameraIntrinsics::valid() 边界、DepthUnit 枚举、stereo_calibration::valid()、米制换算公式 Z=fx*B/d 的定点手算对照），再做设备探测；enumerate_realsense_devices 返回空时打印提示并 return 0 软跳过（与 test_cv_camera_upscale 同款）。双目测试改为米制口径：-999 过滤改 z>0 过滤、OSD 标米、min/max 显示单位改 m。tests/cv/CMakeLists.txt 增加 RealSense 目标，并在 OpenCV_FOUND 门禁内注册。
**涉及范围：** tests/cv/test_cv_realsense_camera.cpp（新增）；tests/cv/test_cv_stereo_camera.cpp；tests/cv/CMakeLists.txt

**质量门：**

- [ ] test_cv_realsense_camera 用 DEBUG_TEST 宏，main 走 init + run_all_tests，注册 CTest
- [ ] 纯函数断言在设备探测之前执行，无设备时也能跑并 exit 0
- [ ] 无设备时 exit 0 软跳过，不记 Failed
- [ ] 双目测试的深度过滤与显示改为米制，与 depth_unit() 一致
- [ ] 两目标均在 tests/cv/CMakeLists.txt 的 OpenCV_FOUND 分支内注册

### T6 · examples 接入：yolov8_demo 米制统一 + Depth 分支解禁

**路线：** 路线 1
**改动意图：** 把 CameraKind::Depth 从写死禁用改为可用分支：make_unique<CV::RealSenseCamera>() 并按 enumerate 结果 init；菜单项文案去掉「库无 RGB-D 实现」并置为可点。框内后处理改为统一米制：box_disparity_median 更名为 box_depth_median，过滤条件由「剔除 <=0 无效视差」改为「保留 z>0 有效深度」，标签由 d=%.1f 改为 z=%.2fm；双目与 RealSense 走同一条路径，不再按相机类型分支。两处 StereoCamera 实例化点（约 1640 与 3218 行附近）确认内参默认值生效即可，不改调用。
**涉及范围：** examples/yolov8_demo/run_yolov8.cpp；examples/yolov8_demo/CMakeLists.txt（如需）

**质量门：**

- [ ] CameraKind::Depth 菜单项可点，选中后走 RealSenseCamera 分支
- [ ] 框内深度中位数函数按 z>0 过滤，标签单位为 m
- [ ] 双目与 RealSense 共用同一后处理路径，无按类型分支
- [ ] examples 聚合目标构建通过
- [ ] 无 RealSense SDK 时 Depth 分支仍可编译（stub 提供符号），选中后 init 失败并给出日志

### T7 · engine 适配头：depth_backproject_cv.h 与内参互转

**路线：** 路线 1
**改动意图：** 新建轻量适配头，内容为在 #if __has_include(<CV/camera/camera_base.h>) 内提供 CV::CameraIntrinsics 与 engine::core::camera_intrinsics 的双向 operator=（逐字段拷贝，不用 memcpy），以及一个从 CV 内参直接调 backproject_depth 的便捷重载。守卫目标用 camera_base.h（内参类型落位处）而非 realsense_camera.h，避免把 opencv/windows.h/mfapi 一并拉进 engine。engine 的 CMake 不新增 CV 依赖。同轮新建手册页并登记到 engine/README.md 的两张表（头文件清单与手册索引）。
**涉及范围：** include/engine/core/depth_backproject_cv.h（新增）；docs/开发手册/engine/core/depth_backproject_cv.md（新增）；docs/开发手册/engine/README.md

**质量门：**

- [ ] 头文件整体包在 __has_include 守卫内，CV 缺席时可被 include 且不报错
- [ ] operator= 逐字段拷贝，两个方向的赋值都有
- [ ] engine 的 CMakeLists DEPENDS 列表无 CV，engine 对 CV 仍零依赖
- [ ] 手册页按 engine 样式含页首引言块 + 目录 + 编号章节 + 交叉链接
- [ ] engine/README.md 两张表均登记新头与新页

### T8 · CV 手册同步：新增 realsense_camera.md 并更新四表与相关页

**路线：** 路线 1
**改动意图：** 新建 realsense_camera.md 按 engine 样式写 8 章（模块定位/引入方式与依赖/类型定义含输出格式约定/API 参考/行为详解/完整示例/常见问题/待确认），待确认章逐项列出无真机未验证项（四路流实际带宽、align 后内参与尺寸、depth_scale 实测值、IR 曝光与投影器联动、序列号重枚举）。camera_base.md 补 CameraIntrinsics、DepthUnit、on_preview 三节。stereo_camera.md 补 stereo_calibration、set_calibration、depth_unit()、米制换算与无效值口径，并把原 -1000.0f 段落改为分单位说明。cv/README.md 四张表（对外头文件/实现与构建/本手册文件/模块分工速查）全部登记，另更新 §1 能力叙述、§4 公共约定、§7 依赖树与平台表。include/CV/README.md 的 camera 行同步。CONTEXT.md 的「公制深度 + Q 矩阵」待办按本轮进展改写。
**涉及范围：** docs/开发手册/cv/camera/realsense_camera.md（新增）；docs/开发手册/cv/camera/camera_base.md；docs/开发手册/cv/camera/stereo_camera.md；docs/开发手册/cv/README.md；include/CV/README.md；CONTEXT.md

**质量门：**

- [ ] realsense_camera.md 含页首引言块、目录、8 章编号章节与交叉链接
- [ ] 待确认章逐项列出无真机未验证项，不把未验证行为写成已验证
- [ ] camera_base.md 新增三节且与代码签名逐字一致
- [ ] stereo_camera.md 的无效值段落改为分单位（视差 -1000.0f / 米制 0.0f）
- [ ] cv/README.md 四张表全部含新条目，§1/§4/§7 同步更新
- [ ] 手册中路径一律自仓库根写作 include/... 与 src/...

### T9 · 最终质量轮：全量构建 + 降级路径 + 文档一致性

**路线：** 路线 1
**改动意图：** 路线 1 的最终质量轮，全量覆盖 T1–T8。只读，不改代码。内容：全量编译 mylib_CV 与 tests/cv 与 examples 聚合目标；强制关掉 realsense2 走降级路径再编一次；跑 test_cv_realsense_camera 与 test_cv_stereo_camera 确认无设备软跳过；逐项核对 C1–C13 的落地检查；审查 PIMPL 生命周期与析构顺序、多线程取帧、内参/单位切换一致性、手册与代码逐项对得上。
**涉及范围：** 全部子任务产出的只读审查

**质量门：**

- [ ] mylib_CV、tests/cv、examples 聚合目标全部构建通过
- [ ] 强制无 SDK 的降级配置同样构建通过且符号完整
- [ ] 两个相机测试在无设备环境 exit 0
- [ ] C1–C13 十三条约束逐条给出通过或未通过的明确结论
- [ ] 手册与代码的签名、默认值、单位口径逐项对得上
- [ ] 输出通过/未通过结论与具体问题清单

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

### 7.1 执行偏差台账

记录执行过程中对方案的调整，以及被驳回的替代方案。每轮质量轮通过后由父会话登记。

| 日期 | 任务 | 偏差内容 | 依据 | 影响 |
|---|---|---|---|---|
| 2026-12-02 | T1 | `camera_intrinsics` → `CameraIntrinsics`、`depth_unit` → `DepthUnit`（改大驼峰） | T1 质量轮指出命名违反 STANDARDS §1.1；父会话裁定不接受偏差，依据 §0「新建文件必须全套遵守本规范」，§1.4 蛇形容忍只针对存量类型 | 方案 T4/T7/T8 的类型名已同步；engine 侧存量 `engine::core::camera_intrinsics` 保持蛇形不动 |
| 2026-12-02 | T1 | 驳回质量轮「接受命名偏差」的建议 | 质量轮以「改名牵动 T4/T7/T8、成本高」为由建议接受偏差；父会话认定 T4/T7/T8 均未开工，此刻改名成本最低，越晚越贵 | 无 |

### 7.2 编排偏差记录

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）

### 7.3 移交时已知遗留（截至 2026-12-02 23:05）

移交时会话 s-4753f32144 结束。以下为未决事项，接续会话须逐项核实处置。

#### 未完成的任务

| 任务 | 状态 | 说明 |
|---|---|---|
| T5 测试 | 修复轮进行中 | 3 项待修：①metric_formula_hand_check 验证的是测试内自写实现而非生产代码（生产把公式写成 fx/(B*d) 测试仍全过），要求提取 CV::disparity_to_meters 纯函数；②test_cv_stereo_camera 是交互式 GUI，ctest 会挂起到 timeout，需从默认 CTest 集摘出或标 LABELS；③uninitialized_defaults 两处断言弱于契约 |
| T6 examples | 质量轮已通过 | 质量轮另指出 3 项：①run_yolov8.cpp:7 文件头注仍写「视差中位数…显示 d=<视差值>」，与 :1793 的 z=%.2fm 矛盾，需改；②RealSense 索引二次枚举（先 enumerate 再 init 内部再枚举一次），热插拔窗口内可能打开非日志打印的那台，建议改用 init(序列号) 重载；③examples 聚合目标失败见下 |
| T10 手册页 | 进行中 | docs/开发手册/cv/camera/depth_colormap.md 移交时 Test-Path 为 False，但已有 5 处手册引用指向它（stereo_camera.md 4 处 + cv/README.md 1 处），四张表除平台表外未登记该头。须确认补页任务是否完成，未完成则补齐 |
| T9 最终质量轮 | 未开始 | 路线 1 的最终关口，清单见下 |

#### T9 必须覆盖的清单

1. 全量构建 mylib_CV + tests/cv + tests/engine + examples 聚合目标
2. 降级路径 -DCMAKE_DISABLE_FIND_PACKAGE_realsense2=ON 全量配置 + 构建
3. 实跑 test_cv_realsense_camera / test_cv_stereo_camera / test_depth_backproject_cv / test_cv_depth_colormap
4. 硬约束 C1–C13 逐条核对
5. 手册与代码签名、默认值、单位口径逐项一致

#### 已知遗留（按优先级）

| # | 项 | 性质 | 处置建议 |
|---|---|---|---|
| 1 | examples 聚合目标 exit 1：LNK1181 无法打开 mylib_thread.lib | **外部预存缺陷，非本任务引入** | docker-helper 与 my-cloud 链接 mylib_thread，但 src/thread/ 目录不存在、全仓库无该目标定义；examples/网关/网关主程序/CMakeLists.txt:47-48 已明文记载这是预存失败面。T9 需区分该失败与本任务无关，不要误判为回归；可删除历史链接项或补建目标 |
| 2 | test_cv_stereo_camera.exe 退出期 0xC0000005 | **既有缺陷，非本任务引入** | 已用 2026-11-29 10:55:47 的旧二进制复现（字符串扫描确认不含 T4/T5 符号），崩溃在 main 收尾统计之后、静态析构期，与 RHI/GL 管线退出相关。会让 CTest 判 Failed |
| 3 | CameraBase::stop() 极窄早退窗口 | 既有性质（T1 范围） | m_loop_active 在线程进入 cap_ture_loop 后才置 true；若 stop() 恰在「已 submit 但尚未置位」瞬间调用，while 立即为假而直接返回，析构可能早于采集线程真正退出。T3 审查备案，未修 |
| 4 | 导出面缺 find_dependency | 仓库既有模式，非本任务回归 | src/CV/CMakeLists.txt 把 realsense2::realsense2 写入 mylib_CV 的 INTERFACE_LINK_LIBRARIES，但 cmake/mylib-config.cmake.in 无对应 find_dependency。同处已有 opencv_*、nlohmann_json 等既有项同样缺失。消费方 find_package(mylib) 可能因目标缺失报错 |
| 5 | 工具集必须 MSVC 14.51 | 既有问题 | 14.44 会在 stereo_depth_shader.h:409 报 C2026（shader 长字符串超限） |
| 6 | vcpkg 清单模式未验证 | 环境限制 | 当前 build/ 是 VCPKG_MANIFEST_MODE=OFF 全局模式；清单模式需重装依赖才能拿到 realsense2 |
| 7 | ~~真机全部未验证~~ **已闭环（2026-12-05）** | 已实测 | D435i 109622072395（固件 5.15.1）真机跑探针 `tests/manual/realsense_probe.cpp`：四路 640×480@30 协商 PASS（21.5 fps 主线程轮询口径）、`rs2::align` 开/关各 100/100 帧 IR 非空（最高风险不成立）、depth_scale=0.001、align 开深度内参==彩色内参（fx 603.406 / fy 603.418 / cx 328.139 / cy 234.229 @640×480）、析构 0.22–0.31 s、CPU/帧率已测；未覆盖：物理热插拔（人工待办）、曝光量程、预览肉眼观感。结论与逐项实测值见手册 §8（`docs/开发手册/cv/camera/realsense_camera.md`） |
| 8 | 双目内参是名义值非实测 | 已知限制 | fx=fy=1000 来自 EFL 3.0mm ÷ 像素 3μm 的理想推算，镜头畸变、装配误差、真实基线都会带来系统偏差。生产前必须实测标定覆盖 |
| 9 | 逐字段拷贝保护弱于预期 | 已写入手册 | 只在字段重命名时编译失败（C2039）；插入字段会静默丢弃、改类型只有 C4244 告警、重排仍正确 |
| 10 | T10 的 max_range_=20m 是经验值 | 待真机确认 | 按双目量程定（20m 对应视差 3 像素）。若真机观察发现远处被过早截断，调大即可；只钳上界不扩张，不影响近处 |
| 11 | **T10 max_range_ 全场景超限时整帧拒绝渲染** | T10 质量轮实测发现 | depth_colormap.h:291 的 `if (!(hi > lo))` 在全部场景深度超过 max_range_ 时返回 invalid_param，demo 深度面板永久显示 waiting...。实测室外 25~60m、远端 30~80m 两档场景均失败。建议钳制后 hi<=lo 时退化为「取百分位区间本身」或钳到 [lo, max_range_]，而非整帧拒绝；至少 demo 侧应回退到不带 max_range_ 重试 |
| 12 | **百分位裁剪对 >=1% 的离群值失效** | T10 质量轮实测 | 野点占比 1.10% 时 hi 直接从 8.795 跳到 600m。默认 1%/99% 只能挡 <1% 的离群值，必须靠 max_range_ 兜底；任何不复用双目 demo 的调用方（如 RealSense）需自行设上限 |
| 13 | **T10 变异测试 M5 存活 + `<cmath>` 冗余** | T10 质量轮发现，非阻断 | depth_colormap.h:261 的 `accumulated >= low_target` 改为 `>` 后 11 个用例仍全绿（缺「分位恰好落在桶边界」的用例）；depth_colormap.h:36 的 `<cmath>` 未实际使用 |

#### 移交载体

- 检查点载体：docs/compose/checkpoints/s-4753f32144/（21 个文件平铺 + .handoff.json）
- 正式检查点目录：%TEMP%\dsh-checkpoints\s-4753f32144\
- 基线提交：9f5c4ae2（全部改动未提交）

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
- [s-4753f32144] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-4753f32144（本次 21 个文件，载体共 21 个）
- [s-4753f32144] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-4753f32144（本次 21 个文件，载体共 21 个）
- [s-2a6e7e27d7] T9 质量轮结论：未通过（8 个问题）
- [s-2a6e7e27d7] T9 质量轮结论：通过
- [s-2a6e7e27d7] T11 质量轮结论：通过
