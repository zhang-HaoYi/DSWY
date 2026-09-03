# tests/ui —— UI 模块测试与验收 Demo

本目录汇集 Window UI / 终端 UI / 声明式重构各阶段测试程序。

## 交互式验收 Demo：window_ui_demo

`window_ui_demo.cpp` 是 WindowUI「声明式 + 无阻塞重构」的交互式验收程序，
**启动时在终端用 `std::cin` 选择渲染后端**，覆盖声明式层 S0–S4.5 + T1/T2 全量能力。

### 构建
```bat
cmake --build build --target window_ui_demo
```
产物：`build/tests/<构建类型>/ui/window_ui_demo.exe`

### 运行与验收（SDL2 路径推荐，命令行可交互）
```bat
build\tests\Debug\ui\window_ui_demo.exe
```
1. 终端出现后端选择菜单，输入 `1` = SDL2（推荐）、`2` = RHI(OpenGL)、`3` = RHI(DirectX12)。
   后端未编译启用时会打印「不可用」并回退到 SDL2。
2. SDL2 路径创建一个**无边框 + 自绘标题栏**窗口，内含声明的控件树：
   - 声明式 UI：内联 DSL 构建 `ui_node` 树 → `declarative::view` 挂载 → flex 布局排版，
     窗口 **resize 自动重排**，自绘标题栏占画布被抹除（view 已处理）。
   - 常用控件：button（点击回调）、label、text_input（输入 + 回车回显）、容器 container，
     并以主题令牌（`${pal.background}` / `${pal.primary}` …）着色。
   - 主题：按 **T** 键在 Fluent / Material 明暗间切换，控件随当前调色板刷新。
   - 异步无阻塞：点击「启动后台任务」→ 后台线程经 `async::post_to_ui` 回投更新进度；
     完成后经 `async::post` + 回投计算 `20!`，主循环不阻塞。
   - 数据绑定：`@{platformName}` 经 `state_env` 回填。
   - 无边框外壳：拖动标题栏移动、双击最大化、标题栏关闭按钮。
   - 文档退出：**ESC** 或关闭按钮 → 关窗清理（验证 T2 SDL2 析构安全不崩溃）。
3. RHI 路径（OpenGL / DX12）经 `window_manager::register_window(adapter)` 接入，
   代码路径完整；需 **GPU / 图形桌面会话**，无头/CI 下打印说明优雅退出，需手动验收。