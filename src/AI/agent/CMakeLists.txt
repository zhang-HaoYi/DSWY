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

# 条件依赖 CV 截图库：
# 默认感知适配器 perception_cv.cpp 是本目录内唯一引用 CV / OpenCV 头的文件，
# Windows 上委托 CV::capture::screenshot::grab_screenshot 抓屏，符号要链上
# mylib_cv_screenshot 才解析得掉（宿主只要用默认适配器，可执行文件就会经它拖出
# mylib_cv_screenshot + OpenCV 符号）。CV 截图库是独立 STATIC 目标（T1），
# 不再经 mylib_CV 的旧桌面复制截图路径。
# 但条件为假时（本次构建没有 OpenCV，或 CV 模块不在源码树）不把截图库挂进 DEPENDS，
# 只注入 fake 感知实现的调用方不会被强加 CV，agent 自身也保持可配置。
#
# 条件取法沿用仓内既有先例（src/CV、tests、examples 均为 find_package(OpenCV QUIET)
# + if(OpenCV_FOUND) 再条件链接）；不写 if(TARGET mylib_cv_screenshot) ——
# MYLIB_MODULES_ADVANCED 里 AI 先于 CV 配置，本文件被处理时该目标尚未创建，条件恒为假。
# CMake 在 generate 阶段解析 target_link_libraries 的目标名，此时已全部定义，故可直引。
find_package(OpenCV QUIET)

set(AI_AGENT_DEPENDS ai_client ai_tool file parser message)
set(AI_AGENT_SCREENSHOT_LINK "")
if(OpenCV_FOUND AND EXISTS "${PROJECT_SOURCE_DIR}/src/CV/CMakeLists.txt")
    set(AI_AGENT_SCREENSHOT_LINK ON)
endif()

mylib_add_library(
    NAME ai_agent
    TYPE STATIC
    DEPENDS ${AI_AGENT_DEPENDS}
    SOURCES ${AI_AGENT_SOURCES}
)

# 截图库链接用 BUILD_INTERFACE 包装：CMake generate 阶段 mylib_cv_screenshot
# 已定义（src/CV 在 src/AI 之后配置），故普通 target_link_libraries 可直引；
# 但 mylib_cv_screenshot 的 install(EXPORT) 登记由 T3 负责，本轮不碰
# cmake/InstallRules.cmake，故用 BUILD_INTERFACE 隔离安装树导出，避免
# install(EXPORT) 报「requires target not in any export set」。
if(AI_AGENT_SCREENSHOT_LINK AND TARGET mylib_cv_screenshot)
    target_link_libraries(mylib_ai_agent PUBLIC $<BUILD_INTERFACE:mylib_cv_screenshot>)
elseif(AI_AGENT_SCREENSHOT_LINK)
    target_link_libraries(mylib_ai_agent PUBLIC $<BUILD_INTERFACE:mylib_cv_screenshot>)
endif()

# agent 层内部统一用 nlohmann::json（与 AI/client 一致），
# 与 AI/tool 的 parser::json::json_value 的转换只发生在 tool_bridge.cpp
find_package(nlohmann_json QUIET)
if(nlohmann_json_FOUND)
    target_link_libraries(mylib_ai_agent PUBLIC nlohmann_json::nlohmann_json)
endif()
