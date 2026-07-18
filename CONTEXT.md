# My_lib 项目上下文

C++ 工具库，含 AI网络、RHI渲染、Audio音频、CV视觉、兼容层、UI 六大模块。

## 里程碑

| 阶段 | 状态 | 要点 |
|------|------|------|
| docker-helper Linux 兼容 | ✅ | ProcessPipe Linux 实现、系统库链接修复、信号处理 sigaction、端口参数修复、Windows 构建与功能测试通过 |
| AI 客户端框架 v2 | ✅ | 5后端统一HTTPS、SSE解析器、LRU缓存、并发池、注册式工厂 |
| DX12 Compute Shader 全零诊断 | ✅ | fence同步修复、shader边界保护、诊断日志系统、确认问题在命令执行层 |
| RHI 抽象去后端词汇 | ✅ | Step 9-10：GPU后端隔离、字形图集、公有头GL泄漏修复 |
| Window UI 审查修复 | ✅ | P0-P3共20+项：布局引擎、Sidebar、控件API重构、Mock渲染器 |
| Window UI 动画引擎 | ✅ | 阶段C：easing函数、tween补间、animation_manager，6项引导式测试 |
| Window UI 控制台输出 | ✅ | 阶段D：console_output控件、环形缓冲、ANSI色、精确搜索高亮 |
| Window UI Markdown优化 | ✅ | 阶段E：代码块渲染优化、块展开动画、标题装饰线/阴影/引用块 |
| Window UI 控件动画增强 | ✅ | 阶段F：button/checkbox/slider/progress_bar/popup/text_editor动画 |
| Window UI TreeView 控件 | ✅ | Sidebar阶段3：tree_view控件、多级节点、键盘导航、搜索过滤 |
| Window UI 测试优化 | ✅ | 30项验收测试、导航跳转界面、Sidebar/TreeView测试 |
| 终端 UI 重构 | ✅ | 代码量-53%，Canvas差异渲染，8组单元测试 |
| CV 图像哈希子模块 | ✅ | 4种哈希算法、二进制持久化、并行搜索、素材库管理 |
| AI CLI 终端UI模式 | ✅ | 交互式主菜单+参数表单，方向键导航 |
| YOLOv8 功能完善 | ✅ | 真实数据集训练、推理接口、GPU后端 |
| RHI 文本渲染增强 | ✅ | text_metrics wrap_text/align_x、字体fallback链、SDF圆角矩形+文本渲染 |
| GPU 反向传播完整实现 | ✅ | 7种backward着色器、dispatch调用、CPU/GPU基准测试、编译修复 |
| GPU 后端链接修复 | ✅ | AI_GPU_ENABLED宏、RHI OpenGL链接、BOM修复 |
| RHI 描述符集修复 | ✅ | gpu_dispatch.h create_and_bind_descriptor_set，GPU dispatch不再回退CPU |
| Message Node 第三方库剥离 | ✅ | httplib替换为自实现网络库、组播发现、跨进程通信、14项测试通过 |
| RHI WebUI 后端重写 | ✅ | 分层架构(core/protocol/bridge/resources)、网络模块集成、WebGL 2.0命令翻译、可视化测试 |
| my-cloud 私有云系统 | ✅ | 分离架构(客户端+服务器)、自定义轻量级数据库、文件系统存储、仿百度网盘UI |
| Window UI control_base 职责拆分 | ✅ | Mixin 组合模式重构、6个独立职责模块、单一职责原则、向后兼容、编译测试通过 |
| MSVC 警告等级提升 /W3 零警告 | ✅ | 全项目 Rebuild 无 warning C / error C；修复 network result 化残留、未引用参数、标准库 int→float 隐式转换等真实警告 |
| CMake 构建优化 | ✅ | 默认启用 MSVC /MP 多线程编译、修复 winsock/链接错误 |
| file 模块 result 化 | ✅ | `mkdir`/`where` 迁移到 `mylib::result<T, E>`，ADL 错误描述，旧 API 兼容 |
| 头文件循环依赖清理 | ✅ | AI/network、UI/Window control 双向循环解除；RHI shader_loader Pimpl 化 |
| config 模块 result 化 | ✅ | `ConfigManager`/`LanguageManager` 接入 `mylib::result<T, config::error>`，调用方与文档同步更新 |
| network/platform 模块 result 化 | ✅ | `platform::detail` 返回 `platform_result<T>`，`socket_result`/`network_init_result` 内部包装新 result，保持向后兼容 |
| AI/client 模块 result 化 | ✅ | `client_error`/`client_result<T>` 新增；`llm_cache` 持久化与 `llm_config_manager::load` 接入 result；`extended_call` 默认实现不再抛异常 |
| communication 模块 result 化 | ✅ | `communication_error`/`comm_result<T>` 新增；核心 API（`Communication::write`、`ProcessPipe::start`、Python 环境设置、Whisper 模型下载、FFmpeg `get_media_info`）接入 result；状态查询函数保持 `bool` |
| 全局 result 化迁移（5 模块） | ✅ | config / network/platform / ai_network / AI/client / communication 全部完成；ADL 中文错误描述；example_config / example_network / example_communication 集成测试通过 |
| 日志归档逻辑修复 | ✅ | `src/message/print.cpp` 严格匹配 `type_str.txt` / `type_str_YYYY-MM-DD.txt`，排除 `log_manager.txt` 误归档；启动时截断 `log_manager.txt`；CMake 编译通过 |
| CV_frame C++20 Concepts API | ✅ | ReadableImage/ContiguousImage concept、cv::Mat适配器、GpuImage容器、All-or-Nothing GPU回退、场景切换检测纯函数、模板化超分/插帧API |
| debug::test 单元测试框架 | ✅ | 复用 debug 模块 stacktrace/symbol 设施，自动注册、EXPECT_*/ASSERT_* 宏族、全局崩溃拦截、死亡测试；51 个测试程序从 examples 迁移到 tests/（示例程序保留） |
| 终端 UI 控件扩展（Spinner/ListView/TreeView） | ✅ | 新增 spinner 加载指示器、list_view 列表视图、tree_view_terminal 树形视图三个控件；11/11 Spinner 测试、17/17 ListView 测试、18/18 TreeView 测试通过 |
| Dock 停靠系统（Sidebar 阶段 4） | ✅ | 新增 dock_system 可拖拽停靠面板、dock_layout JSON 布局持久化；17/17 Dock 测试通过；集成现有 split_panel |
| 主题动画恢复与兼容验证 | ✅ | 解除动画限制代码（项目中无残留 HACK），验证 animation_manager 与 theme_manager 切换兼容性；8/8 主题动画测试通过 |
| 测试报告生成器 | ✅ | 新增 test_report_generator，支持文本/HTML 格式报告输出；6/6 报告生成器测试通过 |
| parser 文本解析模块 | ✅ | 统一解析层：HTML 宽容解析/DOM 树/序列化、JS 桥接（QuickJS 条件编译）、通用文本流、JSON 预留；31 项测试通过；开发手册 docs/development/parser/ |
| Window UI HTML 布局保存/加载器 | ✅ | HTML 文本化布局桥接层、样式同步、容器子控件嵌套序列化、自绘制标题栏可视化测试；13/13 单元测试通过 |
| Docker IPC 子模块 | ✅ | 仿 aria2c 架构 Docker 进程间通信，字符串命令透传 + 容器/镜像/网络封装；Linux 完整实现、Windows 空桩；单一 docker 字段、危险模式过滤、sudo 白名单；统一 `mylib::result<T, docker_error>` |
| argparse 模块完整迁移 | ✅ | 在 `parser::argparse` 下实现完整命令行解析器、支持位置参数/选项/类型转换/默认值/必选检查/布尔标志/帮助信息、30项测试通过、向后兼容、ai_cli验证通过 |
| JSON 本地化 + QuickJS-ng 引擎集成 | ✅ | parser::json 完整实现（json_value + 递归下降解析器 + 50项测试）、QuickJS-ng[libc] 桥接（quickjs_ng_context + JSClass 回调机制）、JS 动画桥接器（js_animation_bridge）、事件循环集成（execute_pending_jobs）、dock_layout 迁移至 parser::json、nlohmann_compat.h 兼容层；71项测试通过 |
| Windows 编译修复 | ✅ | platform.hpp 添加 Windows socklen_t typedef，result.hpp/parser_error.hpp 添加 MSVC 警告抑制；docker-helper Windows 构建零 error 零 warning |

## 进行中

- 无

## 待完成

### 高优先
- 无

### 中优先
- 剩余 GLSL 着色器 uniform 命名迁移（concat/dfl_decode/sort/batchnorm/layernorm forward shaders）

### 已知问题
- **DX12 compute shader 输出全零**：DX12 后端（NVIDIA RTX 5060 Laptop GPU）能正常编译/调度 compute shader，upload/download 流程无 error，但 GPU 计算结果全部为零。D3D12 调试层无 validation error。经过系统诊断（commit 963880f），确认：①所有 UAV 描述符创建成功；②根签名反射与 push_constants 数量匹配；③即使 shader 直接写常量值 42.0f，输出仍然全零。问题已缩小到命令列表提交/GPU fence 同步的执行层，建议使用 PIX 或 NSight 进一步诊断。
- **quickjs-ng 静态库链接**：vcpkg 安装的 quickjs-ng 包名是 `qjs`（非 `quickjs-ng`），Debug 库路径为 `debug/lib/qjs.lib`。CMake 需显式 `target_link_libraries` + `target_link_directories`，且必须用 PUBLIC 链接以传递给所有 parser 消费者。`JS_NewClassID` 参数顺序为 `(JSRuntime*, JSClassID*)`。`JS_NewCFunction` 回调中 `this_val` 是全局对象，需用 `JSClassDef.call` handler 实现回调绑定。
- **JS 动画桥接待完善**：on_click 绑定未生效（bridge 能通过 find_control 找到子控件，但点击回调未触发）；QuickJS-ng 无内置 setTimeout/setInterval；container 坐标转换导致子控件 hit_test 偏移（偏下一个控件高度）；set_style 动画效果未完全验证。

### 长期
- popup 多实例支持 / split_panel 完善

## 技术架构

```
音频: audio_manager → audio_factory → audio_backend_registry → audio_system
GPU:  compatible_gpu_manager → gpu_dispatch_helper → compute_shader_dispatcher → GPU后端
RHI WebUI: webui_context → webui_device → command_bridge → network::tcp_server
Window UI: 窗口适配器 → 核心抽象 → 控件体系 → 主题系统 → 动画引擎
终端 UI: terminal_ui_manager → canvas → primitives → control
Parser: text_stream → html_parser → dom_node → serializer
Parser JS: js_bridge → quickjs_ng_context → js_animation_bridge → animation_manager
```

## 关键文件

| 模块 | 文件 |
|------|------|
| AI客户端 | `include/AI/client/client.h`, `include/AI/client/llm_http_client.h`, `src/AI/client/llm_http_client.cpp` |
| GPU兼容层 | `include/AI/network/Compatible/gpu_dispatch.h`, `include/AI/network/Compatible/compatible_gpu_backend.h` |
| GPU backward | `include/AI/network/gpu/compute_shaders.h` (backward着色器) |
| RHI | `include/rhi/compute_shader.h`, `include/UI/Window/backend/glyph_atlas.h`, `include/UI/Window/core/text_metrics.h` |
| RHI WebUI | `include/rhi/webui/core/webui_context.h`, `include/rhi/webui/core/webui_device.h`, `include/rhi/webui/bridge/command_bridge.h`, `include/rhi/webui/protocol/http_server.h` |
| 音频 | `include/audio/audio_factory.h`, `include/audio/sdl2/sdl2_audio.h` |
| Window UI | `include/UI/Window/core/animation.h`, `control/base.h` (Mixin组合), `control/mixin/*.h` (6个职责模块), `scene.h`, `control/model/console_output.h`, `control/model/tree_view.h` |
| 终端UI | `include/UI/Terminal/terminal_ui.h`, `canvas.h`, `control/text_input.h` |
| CV哈希 | `include/CV_frame/image_hash/image_hash.h`, `hash_database.h` |
| CV Concepts | `include/CV_frame/concepts/image_concepts.h`, `cv_mat_adapter.h`, `gpu_image.h` |
| Message Node | `include/message/node/http_transport.h`, `src/message/node/http_transport.cpp`, `include/network/core/multicast_discovery.hpp` |
| Parser | `include/parser/parser_error.hpp`、`include/parser/core/text_stream.h`、`include/parser/html/dom_node.h`、`html_parser.h`、`js_bridge.h`、`serializer.h` |
| Parser JS | `include/parser/html/js_bridge.h`、`include/parser/html/quickjs_ng_context.h`、`include/UI/Window/html/js_animation_bridge.h` |
| 测试 | `tests/test_*.cpp`（52 个测试程序）、`include/debug/test.hpp`（debug::test 框架入口）、`include/debug/test/test_assertions.h` |
| Docker IPC | `include/communication/docker/docker_ipc.hpp`、`include/communication/docker/docker_error.hpp`、`include/communication/docker/detail/docker_transport.hpp`、`src/communication/docker/docker_ipc.cpp` |

## 开发环境

- **编译器**: MSVC 14.44 / GCC (MinGW64)
- **包管理**: vcpkg (`E:\Environment\c++\vcpkg`)
- **构建**: CMake 3.20+, C++20
- **规范**: 全中文注释、任务完成即提交、README/CHANGELOG 同步更新

## 相关文档

- [CHANGELOG](./CHANGELOG.md)
- [Window UI 审查报告](./docs/window_ui_code_review_2026-06-16.md)
- [Window UI 开发日志](./docs/window_ui_dev_log.md)
- [Sidebar 设计文档](./docs/sidebar_dock_design.md)
- [AI network](./include/AI/network/README.md) | [RHI](./include/rhi/README.md) | [Audio](./include/audio/README.md) | [Window UI](./include/UI/Window/README.md) | [Terminal UI](./include/UI/Terminal/README.md) | [Debug 测试框架](./docs/debug_dev_log.md)
