# 2026-12-25-robot-control专项bug调优与UI反哺RHI化

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-12-25T09:14:25.555Z
> 会话：s-437e24dd35（session-2da02a61-b868-4891-bc0b-50fac223c955）
> 路线裁定：B 段（路线 2）T1、T2、T3 各自独立全量闭环，默认串行推进（T1 与 T3 读写集不相交、检查点独立时允许并发；构建前检测活跃 cmake/ninja 进程）；B 段完成后进入 A 段（路线 1）：T4 先行补齐 RHI 抽象与 UI 侧 RHI 化，随后 T5（依赖 T4 的 RGB 渲染能力）与 T6（依赖 T4 的 RHI 绘制与 UI 目录收敛），A 段一旦开始必须全部跑完；最后 T7 共享最终质量轮全量覆盖 B+A。

---

## 0. 目标与范围

面向 examples/Robot Control 专项：先对 RealSense 深度相机 depth/rgb 发送段卡死崩溃与 yolov8pose 无日志启动崩溃做取证与静态加固（补异常捕获、日志落盘、关键依赖实测导入与自动补装）；3D 视图初始水平摆正（yaw=0，pitch=-1.26 即 17° 俯角不变），操作改为左键平移、滚轮缩放、Ctrl+左键旋转，右键不参与相机操作，旋转以水平为基准最多向上反转 90°、左右不限且相机位置永不低于地面；深度图从 3D 平铺移除，改为仿 ROS 的节点发现与人工绑定动态订阅、深度/RGB 单视图切换，格式不匹配时弹窗报错不崩溃；反哺库控件字符自动截断与独立悬浮气泡 tooltip（Window UI 与 Terminal UI 双侧对称，省略号为非表情的 ...，可选覆盖，悬浮延时与窗口左右边界避让）；UI 侧彻底走 rhi::device/command_buffer 抽象路径，不暴露 GL，补齐 RHI 抽象缺口并将 UI 侧 GL 性能与功能优化转接给 rhi，严格遵守 STANDARDS §0 渐进整改总则。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 UI 侧彻底 RHI 化：include/UI/、src/UI/rhi(原 src/ui_rhi)、3D 视图渲染与窗口适配器不得包含 <GL/glew.h>、gl_*.h 或裸 gl[A-Z]*((** | GL 细节只允许存在于 include/rhi/opengl 与 src/rhi_opengl 后端内部；UI 侧全部通过 rhi::device/command_buffer 接口 | grep 对 include/UI、src/UI/rhi 与 view_renderer.h/opengl_window_adapter.h 统计裸 GL 调用为 0；全量 examples 构建通过 |
| **C2 严格遵守 STANDARDS §0 渐进整改总则：新建文件全套遵守 §1–§7；变更历史文件向规范靠拢不扩大违规面；未触碰历史文件不主动重排；本次触碰的 src/ui_rhi→src/UI/rhi、src/ui_core→src/UI/core、src/ui_sdl2→src/UI/sdl2 收敛并同步 CMake 源列表、include 路径与手册页** | 不遗留双份编排，不做无关全仓重排 | 逐文件 diff 对照 STANDARDS §7 自查清单；CMake 目标与手册路径无死链 |
| **C3 3D 初始机位水平摆正：yaw=0、pitch=-1.26（17° 俯角保持）、roll=0** | 用户裁定「17度俯角正常，我说的是相机初始不水平」 | orbit_camera 初值单测 + 启动状态输出/截图核验 |
| **C4 相机操作口径：左键拖动=上下左右平移，滚轮=缩放，Ctrl+左键=转动相机；右键不绑定操作辅助** | 用户裁定「允许，但右键后面绑定其他功能，不进操作辅助」 | 事件分发单测覆盖三种组合 + 右键无相机副作用断言 |
| **C5 旋转与地面限制：设相机水平，旋转以水平为基准最多向上反转 90°、左右不限；平移与旋转后相机位置均不得低于地面（eye.z >= 0），修正绕绿轴低于地面** | 用户裁定「1.同意。2.允许」 | 单测覆盖绕绿轴、绕红轴、pan 下压与 eye.z 夹紧；交互手工验收 |
| **C6 节点发现与动态订阅：不默认订阅任何 image/depth 节点；主程序列出已知节点（静态包清单 + 运行时发现），人工为视图绑定节点后动态订阅，解绑即反订阅** | 用户裁定「仿照ros，不默认订阅节点，但主程序需要知道有什么节点…则可以人工操作，则需动态订阅」 | 默认订阅表不含 image/depth；绑定/解绑后订阅计数与回调生命周期测试 |
| **C7 视图格式不匹配不崩溃：深度/RGB 单视图切换，绑定节点发布格式与视图要求不符时弹库弹窗报错（popup_manager::show_info）并拒绝绑定，不抛异常不崩进程** | 用户裁定「需要处理视图格式要求与节点不匹配时的问题，不崩溃，应该弹窗报错」 | 注入 codec/通道/尺寸/类型不符用例，断言弹窗触发且进程存活 |
| **C8 两个崩溃闭环：RealSense depth/rgb 发送段与采集线程异常不再静默吞掉，子进程 stdout/stderr 默认可见可落盘；yolov8pose 依赖判定升级为关键包实测导入 + 失败自动补装** | 用户裁定「无报错日志…执行到深度还是rgb发送的时候卡死，崩溃」「yolov8poes节点无日志输出，直接崩溃。怀疑：程序没有给它装库」 | 静态日志/异常点单测 + --log-dir 真机复现门（相机插入后执行）与缺依赖 venv 补装用例 |
| **C9 反哺双侧对称：Window UI 与 Terminal UI 均提供字符自动截断（省略号 ...，非表情）与可选引用的独立 tooltip 悬浮气泡控件，悬浮静止短时显示全文并避让窗口左右边界** | 用户裁定「要求不是表情，可选覆盖，理由：终端ui与window ui后面会由统一的http文件解析构建，需要双方控件对称」 | 两侧控件单测（截断、延时、边界钳制、覆盖开关）+ 两侧手册页对称登记 |
| **C10 测试与手册同轮同步：新增/变更库行为配 debug::test 测试并注册 CTest，手册按 engine 样式同步；真机未接入时挂账注明不冒充通过** | STANDARDS §4/§6 与 longtask-workflow 检查点制度 | CTest 相关目标全绿，examples 聚合目标构建通过，质量轮独立复核检查点 |
| **C11 RHI 抽象缺口反哺必须落到抽象接口并覆盖全部现有后端：float/vec4 uniform、动态深度/剔除等接口必须在 include/rhi 抽象层呈现，并在 GL 与 DX12 两后端完整实现；Vulkan 可暂不做** | 用户裁定「RHI 层缺 float/vec4 uniform、动态深度/剔除等接口，反哺的时候，这些功能必须在抽象接口呈现，必须包含现有所以后端（dx12与gl，vk可暂时不做）」；禁止以 UI 侧或单一后端特判绕过抽象 | include/rhi/resources.h 等抽象声明 + include/rhi/opengl/gl_command.h 与 include/rhi/directx12/dx12_command.h 对应实现齐全，GL/DX12 后端各有用例；VK 后端保持编译通过并明确标注暂不实现 |
| **C12 Python 节点双路 RGB 择一 + 双目 JPEG 压缩：node_main.py 同时收 image_realsense 与 image_stereo，按有效数据择一使用；stereo_camera_node.cpp 左目 RGB 改 JPEG q90（codec=1）压缩发送** | 用户裁定「py侧能不能同时把双目的订阅上，那个有数据用哪个？（双目侧的rgb流需要使用jpg压缩处理一下）」 | 两路 image topic_hash 均在白名单；按 topic 分槽与配对、不串用不同来源内参；双目 codec=1 且 imdecode 尺寸/通道校验通过；JPEG 失败可取证不崩 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| UI 侧残留裸 GL 调用 | 276 处（rhi_ui_renderer.cpp 191、texture 25、font 9、context 1、view_renderer.h 40、opengl_window_adapter.h 10）；ui_core/ui_sdl2 为 0 | 0 处（全部经 rhi::device/command_buffer） |
| RHI 抽象缺口 | 缺 float/vec4 uniform、动态深度/剔除/模板/线宽、动态拓扑切换、uniform location 与编译日志查询、附件化 framebuffer、sampler 绑定 | UI 所需能力全部在 include/rhi 抽象层落地，并由 GL 与 DX12 两后端完整实现（VK 暂不做） |
| 3D 初始机位 | yaw=0.20、pitch=-1.26（约 17° 俯角但横向倾斜） | yaw=0、pitch=-1.26、roll=0 |
| 相机操作与约束 | 左键 orbit、右键 pan、wheel zoom；pitch 夹 ±89°（Y-up），绕绿轴可低于地面 | 左键 pan、Ctrl+左键 orbit（水平基准向上最多 90°、左右不限）、wheel zoom；eye.z >= 0；右键不参与 |
| 主程序订阅与视图 | data_bridge 固定 11 订阅，image 订阅 0；深度图作为 z=0.04 伪彩栅格平铺 3D；无 RGB 渲染管线 | 不默认订阅 image/depth；节点发现+人工绑定动态订阅；深度/RGB 单视图切换；格式不匹配弹窗报错；RGB 走 RHI 纹理 |
| 字符截断与气泡 | 仅 2 处省略号截断（property_grid_render.cpp、window_titlebar.cpp）；label 的 text_ellipsis 仅字段无实现；无 tooltip 控件 | Window UI 与 Terminal UI 双侧对称：自动 ... 截断 + 独立 tooltip 悬浮气泡 + 可选覆盖 |
| 崩溃取证状态 | RealSense depth/rgb 发送段卡死崩溃无日志；yolov8pose 无日志崩溃；采集线程与定时器异常静默吞掉；依赖跳过仅按包名集合 + uv pip check | 异常与 stderr 全程可取证；关键 import 实测与自动补装；真机复现门由用户插相机后执行 |

## 3. 明确不做

- 不重排未触碰的 include 侧目录与 src/rhi_dx12、src/rhi_opengl、src/rhi_vulkan 等平行后端目录（仅本次触碰者按 §0 收敛）
- Vulkan 后端对本次新增 RHI 抽象接口暂不实装（保持现状编译通过），仅 GL 与 DX12 两后端完整实现
- 不修改 Python 节点的推理算法、后处理阈值、模型权重与 MLFG 传输协议
- 不为鼠标右键绑定新功能（仅保证其不参与相机操作，留待后续专项）
- 不引入 ZED 等新相机 SDK，不新增相机硬件后端
- 不实现 toast/非模态提示控件，错误提示复用库已有 popup_manager::show_info
- 不重建统一 HTTP 文件 UI 构建器，保持现有统一 HTML 描述层与两侧各自翻译的现状

## 4. 关键决策

- 用户裁定：17度俯角正常，问题在于相机初始不水平（yaw=0、pitch=-1.26、roll=0）
- 用户裁定：旋转以水平为基准最多向上反转 90°、左右不限；平移也禁止低于地面；右键后续绑定其他功能，不进操作辅助
- 用户裁定：深度/RGB 切换单视图，仿 ROS 不默认订阅节点，主程序需知道有什么节点，人工绑定视图与节点后动态订阅，格式不匹配弹窗报错不崩溃
- 用户裁定：反哺同意，省略号 ... 非表情且可选覆盖，Window UI 与 Terminal UI 需对称（后续由统一 HTTP/HTML 文件解析构建）
- 用户裁定：UI 侧 rhi-gl 彻底走 rhi 抽象路径、不暴露 gl，将 UI 侧 GL 性能与功能优化转接给 rhi；严格遵守 STANDARDS §0 渐进整改总则
- 用户裁定：RHI 层缺 float/vec4 uniform、动态深度/剔除等接口，反哺的时候，这些功能必须在抽象接口呈现，必须包含现有所以后端（dx12与gl，vk可暂时不做）
- 用户裁定（2026-12-25 追加）：py侧同时把双目的订阅上，哪个有数据用哪个；双目侧 rgb 流需要 jpg 压缩处理一下
- 基线事实：RealSense 相机当前未插，T1 的真机复现门须在相机插入后执行，静态加固先行，验收不冒充真机通过

## 5. 风险

- RealSense 相机未插，depth/rgb 发送段卡死崩溃根因尚不能静态 100% 确认；静态加固只消除已知静默异常与竞态，真机复现后可能仍需二次修复
- UI 侧 276 处裸 GL 迁移至 RHI 涉及 RHI 抽象补接口（uniform、动态状态、拓扑、纹理/采样器绑定），GL 与 DX12 双后端需同时回归，存在行为差异风险
- src/ui_rhi→src/UI/rhi 等目录收敛会影响 CMake 目标路径、include 路径与开发手册链接，需防止双份编排与死链
- 动态订阅与格式校验在传输线程回调与主线程视图切换之间存在生命周期竞态，需以 shared_state 与反订阅顺序约束
- Window UI 与 Terminal UI 控件对称性受现有统一 HTML 描述层各自翻译架构约束，需同步两侧构建映射与手册

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T1 · RealSense depth/rgb 发送卡死崩溃取证与静态加固

**路线：** 路线 2
**改动意图：** 按用户事实「无报错日志，程序执行到深度还是rgb发送的时候卡死、崩溃」先补静态防线与取证：camera_base.h 采集线程异常捕获并清 m_loop_active 防 stop() 永久自旋；realsense_camera.cpp cap_ture_frame 全链 try/catch 与空帧/尺寸检查；realsense_camera_node.cpp 定时器回调异常落盘与 start() 返回值检查；udp_mcast_transport.cpp seq 原子化与发送 socket 超时/生命周期保护；子进程默认落盘 stdout/stderr 与异常过滤。真机复现门在相机插入后执行并据此闭环。
**涉及范围：** examples/Robot Control/realsense_camera_node.cpp、src/CV/camera/realsense_camera.cpp、include/CV/camera/camera_base.h、src/message/node/udp_mcast_transport.cpp、src/runtime/periodic_timer.cpp、examples/Robot Control/src/package_manager.h、tests/

**质量门：**

- [ ] 采集线程/定时器异常有可读落盘日志且不再静默吞掉，stop() 可退出
- [ ] depth 与 image 定时器回调异常不穿透；sendto 有超时，seq 并发安全
- [ ] --log-dir 或默认日志可定位 depth/rgb 发送段；真机插入后复现门记录结论

### T2 · yolov8pose 依赖安装与无日志启动崩溃修复

**路线：** 路线 2
**改动意图：** 按用户事实「yolov8poes节点无日志输出，直接崩溃。怀疑：程序没有给它装库」：把 package_manager.h 的 install_requirements 从纯包名集合 + uv pip check 升级为关键模块实测导入（torch/ultralytics/cv2/numpy 等）+ 版本约束校验，不满足则强制 uv pip install -r 并捕获 uv stderr 落盘；Python 入口顶层 import 加引导异常捕获写日志；保证子进程输出默认可见，ready_ms 对 Python 包给足加载窗口。
**涉及范围：** examples/Robot Control/src/package_manager.h、examples/Robot Control Python Node/yolov8-pose/node_main.py、src/communication/python/uv.cpp、include/communication/python/process_capture.hpp、tests/

**质量门：**

- [ ] venv 缺任一关键依赖时自动补装而非跳过；补装失败有明确 stderr 与 exit_code
- [ ] yolov8pose 启动崩溃时可见完整 Traceback/缺失模块名，不再零日志
- [ ] 依赖满足时仍保持跳过安装的原有快速路径

### T3 · 3D 初始水平、相机操作模式与角度/地面限制

**路线：** 路线 2
**改动意图：** 按用户裁定「17度俯角正常，我说的是相机初始不水平」「1.同意。2.允许，但右键后面绑定其他功能，不进操作辅助」：初始 yaw=0、pitch=-1.26、roll=0；左键拖动平移、滚轮缩放、Ctrl+左键旋转；右键不参与相机操作；旋转以水平为基准最多向上反转 90°、左右不限，平移与旋转后 eye.z >= 0，修正绕绿轴低于地面；同步 rviz View Settings 文案与 orbit_camera 手册。
**涉及范围：** examples/Robot Control/src/view/scene_view.h、examples/Robot Control/main.cpp、examples/Robot Control/src/ui/five_zone_ui.h、include/engine/core/orbit_camera.h、docs/开发手册/engine/core/orbit_camera.md、tests/

**质量门：**

- [ ] 初始 yaw=0 且 17° 俯角不变，无横向倾斜
- [ ] 左键 pan / 滚轮 zoom / Ctrl+左键 orbit 与右键无副作用均有测试覆盖
- [ ] 绕绿轴、绕红轴、pan 下压均不使相机 eye.z < 0；旋转不超水平以上 90°

### T2B · Python 节点双路 RGB 择一与双目 JPEG 压缩

**路线：** 路线 2
**改动意图：** 按用户追加裁定「py侧能不能同时把双目的订阅上，那个有数据用哪个？（双目侧的rgb流需要使用jpg压缩处理一下）」：`node_main.py` 把 `TOPIC_IMAGE_STEREO` 加入 `WANT_TOPIC_HASH`，`_dispatch` 按 topic_hash 分流，按 topic 维护图像槽/去重序号/内参来源与统计，两路均有数据时按有效性与新鲜度择一（不得把一路的图像与另一路的 camera_info 或深度口径混用）；`stereo_camera_node.cpp` 左目 image 改 JPEG q90（codec=1），保持 width/height/channels/step 为解压后原始尺寸、指纹在编码后计算以维持 TX/RX 自订阅探针一致，修正日志 `+24` 头长口径；补 image codec 与双路择一单测并同步手册。
**涉及范围：** examples/Robot Control Python Node/yolov8-pose/node_main.py、examples/Robot Control/stereo_camera_node.cpp、examples/Robot Control/src/net/topic_msgs.h、tests/、docs/开发手册/examples/Robot Control/、examples/Robot Control/README.md

**质量门：**

- [ ] 两路 image topic_hash 均在白名单，按 topic 分槽与配对，不串用来源内参；统计与描述可见两路来源
- [ ] 双目 image 改 JPEG q90（codec=1），imdecode 尺寸/通道校验通过，自订阅指纹比对仍成立，编解码失败不崩且有可读日志
- [ ] 单测钉住 codec=0/1 载荷解析与双路择一逻辑，手册与示例 README 同轮同步

### T4 · UI 彻底 RHI 化与 RHI 抽象缺口补齐

**路线：** 路线 1
**改动意图：** 按用户裁定「需要彻底走rhi抽象路径，不暴露gl，将ui侧gl性能与功能优化转接给rhi」与「RHI 层缺 float/vec4 uniform、动态深度/剔除等接口，反哺的时候，这些功能必须在抽象接口呈现，必须包含现有所以后端（dx12与gl，vk可暂时不做）」：在 include/rhi 抽象接口补齐 float/vec4 uniform、动态深度/剔除/模板/线宽、拓扑切换或按拓扑预建 PSO、uniform location 与编译日志查询、sampler 绑定、附件化 framebuffer 等能力，并在 GL（include/rhi/opengl/gl_command.h 等）与 DX12（include/rhi/directx12/dx12_command.h 等）两后端完整实现，VK 后端可暂不做但须保持编译通过；将 UI 主批、SDF 圆角/文本、字体字形图集、纹理、clear/scissor/blend、view_renderer 3D 图层、opengl_window_adapter 帧边界全部迁至 rhi::device/command_buffer，统一 flush_batch_rhi 为唯一路径；移除 UI 侧 GL 头与 assert_ui_gl_owner_thread；按 STANDARDS §0 收敛触碰目录并同步 CMake/手册。
**涉及范围：** include/rhi/（含 opengl/ 与 directx12/ 后端实现）、include/UI/Window/backend/rhi/、include/UI/Window/render/view_renderer.h、include/UI/Window/adapter/opengl_window_adapter.h、src/ui_rhi/→src/UI/rhi/、src/ui_core/→src/UI/core/、src/ui_sdl2/→src/UI/sdl2/、CMakeLists.txt、docs/开发手册/、tests/rhi/

**质量门：**

- [ ] UI 侧裸 GL 调用与 GL 头 include 为 0；float/vec4 uniform、动态深度/剔除等在 include/rhi 抽象接口呈现，GL 与 DX12 两后端均有对应实现与单测，VK 保持编译通过
- [ ] GL 与 DX12 后端均经 RHI 路径完成 UI 主批/文本/SDF/3D 图层绘制，test_ui_rhi_batch_gl 等回归绿
- [ ] 目录收敛同步 CMake 与手册路径，STANDARDS §7 自查通过

### T5 · 仿 ROS 动态节点绑定、深度/RGB 单视图与格式不匹配弹窗

**路线：** 路线 1
**改动意图：** 按用户裁定「切换单视图。仿照ros，不默认订阅节点，但主程序需要知道有什么节点…需动态订阅…不崩溃，应该弹窗报错」：汇集 package_manager 静态包清单与 multicast_discovery/Master 在线节点并在 UI 列出；data_bridge 拆出按视图/节点动态 subscribe_typed 与反订阅；中央区支持深度/RGB 单视图切换（深度图不再平铺 3D 视图）；RGB 显示与深度显示均走 T4 的 RHI 纹理/着色器路径，解决 GL 后端 RGB 流无法创建着色器问题；按 image_msg(codec/w/h/channels/step)、depth_msg(w/h/data.size)、camera_info 做格式校验，不匹配时 popup_manager::show_info 报错并拒绝绑定。
**涉及范围：** examples/Robot Control/src/net/data_bridge.h、src/net/topic_msgs.h、src/ui/five_zone_ui.h、src/view/scene_view.h、main.cpp、src/app_config.h、include/UI/Window/control/model/popup.h、tests/

**质量门：**

- [ ] 默认订阅表无 image/depth；节点列表含静态与运行时发现，绑定后动态订阅、解绑无回调残留
- [ ] 深度/RGB 单视图切换正常，3D 视图不再平铺深度图，RGB 着色器创建不再失败
- [ ] 格式不匹配注入用例弹窗报错且进程存活

### T6 · 反哺：库控件自动截断与独立悬浮气泡 tooltip（双侧对称）

**路线：** 路线 1
**改动意图：** 按用户裁定「同意，"..."无指定，但要求不是表情，可选覆盖，理由：终端ui与window ui后面会由统一的http文件解析构建，需要双方控件对称」：在 Window UI 与 Terminal UI 双侧对称新增独立 tooltip 悬浮气泡控件与通用省略号截断策略（默认 ...，非表情，控件可选覆盖开关）；鼠标悬浮静止短时间（建议 400–500ms）后显示完整文本，气泡按窗口左右边界钳制避免被截断；Window 侧 label/button/标题栏/属性网格等接入，Terminal 侧对应控件接入并满足统一 HTML 描述层下的对称性。
**涉及范围：** include/UI/Window/control/model/tooltip.h、include/UI/Terminal/control/tooltip.h、include/UI/Window/control/model/{label.h,button.h}、src/ui_core/window_titlebar.cpp、src/ui_core/property_grid_render.cpp、include/UI/Terminal/control/widgets.h、docs/开发手册/ui/Window/、docs/开发手册/ui/Terminal/、tests/ui/

**质量门：**

- [ ] 双侧均有独立 tooltip 控件与自动 ... 截断，可选覆盖开关有测试覆盖
- [ ] 悬浮延时、鼠标移动即隐藏、左右边界避让均有单测
- [ ] 双侧手册页按 engine 样式同步登记且控件属性对称

### T7 · 最终质量轮（全量独立验收）

**路线：** 路线 1
**改动意图：** 路线 1 共享最终质量轮：全量构建 examples 聚合目标与 test_ui、test_rhi、test_engine 等相关测试，独立复核 T1–T6 全部验收项、STANDARDS §0/§7 合规、手册与代码同步、真机挂账口径；只读不改代码，输出通过/未通过及具体问题。
**涉及范围：** 全仓受影响目标、docs/开发手册、%TEMP%/dsh-checkpoints/<会话标识>/

**质量门：**

- [ ] 构建与 CTest 全绿，裸 GL 计数为 0，新增 RHI 抽象接口在 GL/DX12 后端均有覆盖，双侧 tooltip 与动态绑定测试通过
- [ ] 检查点齐全，质量轮独立复核结论通过，遗留项明确标注真机取证依赖

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
- [s-437e24dd35] 固化全部任务 → 移交载体已在用户授权收尾时删除；全量变更与验收结论以提交 `4a2dc81e`（及 [CHANGELOG.md](../../../CHANGELOG.md) 2026-12-26 条目）为准，检查点原件仅存 `%TEMP%/dsh-checkpoints/` 随系统回收
