# 示例程序构建配置
# 仅保留真正的示例程序，测试程序已统一迁移到 tests/ 目录

# 终端 UI 可视化展示
add_executable(example_terminal_demo demo_terminal_ui.cpp)
target_include_directories(example_terminal_demo PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(example_terminal_demo PRIVATE mylib_message)

# 终端 UI HTML 控件文本解析演示（统一控件树 -> 终端 UI，交互式）
add_executable(example_terminal_html_demo demo_terminal_html.cpp)
target_include_directories(example_terminal_html_demo PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(example_terminal_html_demo PRIVATE mylib_message mylib_ui_core)

# 终端 UI HTML 控件文本解析可视化验证（非交互，真彩渲染 + 文本快照）
add_executable(example_terminal_html_visual visual_terminal_html.cpp)
target_include_directories(example_terminal_html_visual PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(example_terminal_html_visual PRIVATE mylib_message mylib_ui_core)

# docker-helper — Docker 容器管理平台（前端+后端架构）
add_subdirectory(docker-helper)

# ai_cli — 统一 AI 命令行工具（前端+后端架构，Phase 1 模拟数据）
add_subdirectory(ai_cli)

# my-cloud 私有云系统（客户端/服务器示例，测试已迁出）
add_subdirectory(my-cloud)

# 大庚剑阵 —— WindowUI(SDL2) 复刻 three.js 飞剑粒子群动画
add_subdirectory(大庚剑阵)

# yolov8_train —— YOLOv8 交互式训练配置和启动程序
add_subdirectory(yolov8_demo)
