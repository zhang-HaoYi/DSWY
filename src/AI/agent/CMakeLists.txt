# ==============================================================================
# AI 智能体模块
# 自流转式长跑智能体预设框架：预设装载 + 上下文装配 + 输出解析 + 轮转引擎
#
# 依赖：ai_client（LLM 客户端）、ai_tool（工具通道）、file（读预设/路径）、
#       parser（JSON）、message（日志）、CV（条件：默认感知适配器）
# ==============================================================================

set(AI_AGENT_SOURCES
    preset.cpp
    context_builder.cpp
)

# 仅当源文件存在时加入：后续任务逐个补齐，避免半成品状态阻塞构建
set(_ai_agent_pending
    output_parser.cpp
    perception_cv.cpp
    embedded_tools.cpp
    agent.cpp
    tool_bridge.cpp
)

foreach(_src ${_ai_agent_pending})
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_src}")
        list(APPEND AI_AGENT_SOURCES ${_src})
    endif()
endforeach()

# 条件依赖 CV：
# 默认感知适配器 perception_cv.cpp 是本目录内唯一引用 CV / OpenCV 头的文件，
# Windows 上委托 CV::capture::ScreenCapture 抓屏，符号要链上 mylib_CV 才解析得掉
# （宿主只要用默认适配器，可执行文件就会经它拖出 mylib_CV + OpenCV 符号）。
# 但条件为假时（本次构建没有 OpenCV，或 CV 模块不在源码树）不把 CV 挂进 DEPENDS，
# 只注入 fake 感知实现的调用方不会被强加 CV，agent 自身也保持可配置。
#
# 条件取法沿用仓内既有先例（src/CV、tests、examples 均为 find_package(OpenCV QUIET)
# + if(OpenCV_FOUND) 再条件链接）；不写 if(TARGET mylib_CV) —— MYLIB_MODULES_ADVANCED
# 里 AI 先于 CV 配置，本文件被处理时 mylib_CV 目标尚未创建，该条件恒为假。
find_package(OpenCV QUIET)

set(AI_AGENT_DEPENDS ai_client ai_tool file parser message)
if(OpenCV_FOUND AND EXISTS "${PROJECT_SOURCE_DIR}/src/CV/CMakeLists.txt")
    list(APPEND AI_AGENT_DEPENDS CV)
endif()

mylib_add_library(
    NAME ai_agent
    TYPE STATIC
    DEPENDS ${AI_AGENT_DEPENDS}
    SOURCES ${AI_AGENT_SOURCES}
)

# agent 层内部统一用 nlohmann::json（与 AI/client 一致），
# 与 AI/tool 的 parser::json::json_value 的转换只发生在 tool_bridge.cpp
find_package(nlohmann_json QUIET)
if(nlohmann_json_FOUND)
    target_link_libraries(mylib_ai_agent PUBLIC nlohmann_json::nlohmann_json)
endif()
