# 示例程序构建配置
# 仅保留真正的示例程序，测试程序已统一迁移到 tests/ 目录

# 终端 UI 可视化展示
add_executable(example_terminal_demo demo_terminal_ui.cpp)
target_include_directories(example_terminal_demo PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(example_terminal_demo PRIVATE mylib_message)

# ai_cli — AI 统一命令行工具（含终端 UI 模式）
add_executable(ai_cli ai_cli/main.cpp)
target_compile_options(ai_cli PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
target_include_directories(ai_cli PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}
)
target_link_libraries(ai_cli PRIVATE
    mylib_message
    mylib_ai_network
    mylib_ai_network_gpu
    mylib_AI
    mylib_rhi_opengl
)

# docker-helper — Docker 容器管理平台（前端+后端架构）
add_subdirectory(docker-helper)

# my-cloud 私有云系统（客户端/服务器示例，测试已迁出）
add_subdirectory(my-cloud)
