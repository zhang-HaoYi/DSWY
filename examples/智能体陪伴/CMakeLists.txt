# examples/智能体陪伴/CMakeLists.txt
# 智能体陪伴 —— AI::agent 自流转轮转引擎控制台 demo
#   启动即加载主/外援 llm_config 与 <exe>/config 预设，start() 后自行轮转；
#   stdin 线程读用户输入 submit，回调打印每轮工具调用 / 摘要 / 回答；
#   Ctrl+C 或 /quit 走 stop() → 轮次边界的干净停机。
#
# 构建：cmake --build build --target agent_companion --config Release
# 运行：build/bin/<配置>/智能体陪伴/agent_companion.exe（建议以 exe 目录为工作目录）

set(AGENT_COMPANION_SOURCES
    main.cpp
)

add_executable(agent_companion ${AGENT_COMPANION_SOURCES})

target_include_directories(agent_companion PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}
)

# 链接：只声明智能体模块与其客户端、日志。
# mylib_ai_agent 的 DEPENDS 里带条件依赖的 mylib_CV（默认感知适配器 perception_cv.cpp
# 经它拿到 CV/OpenCV 符号），本文件不直接写 CV 或 OpenCV。
target_link_libraries(agent_companion PRIVATE
    mylib_ai_agent
    mylib_ai_client
    mylib_message
)

# 输出目录：对齐项目约定（bin/<配置>/智能体陪伴/）
set_target_properties(agent_companion PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/智能体陪伴"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/Debug/智能体陪伴"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release/智能体陪伴"
)

# res/llm_config.json → exe 旁 res/（与 灵枢 同款做法：AI::llm::llm_config 的
# get_config_path() 是相对当前工作目录的 res/llm_config.json，运行时以 exe 目录启动即可读到；
# 文件缺失不致命 —— llm_config::load 容错回落默认值，再由 LLM_* 环境变量覆盖）
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/res")
    add_custom_command(TARGET agent_companion POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/res"
            "$<TARGET_FILE_DIR:agent_companion>/res"
        COMMENT "Copying 智能体陪伴 res..."
    )
endif()

# OpenCV DLL：默认感知适配器经 mylib_cv_screenshot 使用 CV::capture::screenshot 的新截图 API，
# 运行期需要 opencv_*.dll 在 exe 旁（复制口径与 tests/ai/demo 一致；
# vcpkg 工具链的 applocal 也会复制一份，这里作为无 vcpkg 环境的兜底）
find_package(OpenCV QUIET)
if(OpenCV_FOUND AND WIN32)
    get_filename_component(_agent_opencv_root "${OpenCV_DIR}/../.." ABSOLUTE)
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        set(_agent_opencv_bin "${_agent_opencv_root}/debug/bin")
    else()
        set(_agent_opencv_bin "${_agent_opencv_root}/bin")
    endif()
    if(EXISTS "${_agent_opencv_bin}")
        file(GLOB _agent_opencv_dlls "${_agent_opencv_bin}/opencv_*.dll")
        foreach(_dll ${_agent_opencv_dlls})
            add_custom_command(TARGET agent_companion POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_dll}" "$<TARGET_FILE_DIR:agent_companion>"
                COMMENT "Copying OpenCV runtime DLL..."
            )
        endforeach()
    endif()
endif()

# ---- MSVC 运行时 DLL 构建后自动复制（与 脚本管理器 同款：只读引用 大庚剑阵 脚本）----
if(MSVC)
    set(_AGENT_RUNTIME_SCRIPT "${CMAKE_SOURCE_DIR}/examples/大庚剑阵/copy_msvc_runtime.cmake")
    add_custom_command(TARGET agent_companion POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DOUTPUT_DIR=$<TARGET_FILE_DIR:agent_companion>
            -DMSVC_TOOLS_DIR=${CMAKE_CXX_COMPILER}
            -P "${_AGENT_RUNTIME_SCRIPT}"
        COMMENT "Copying MSVC runtime DLLs..."
    )
endif()
