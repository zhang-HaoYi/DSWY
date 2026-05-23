# communication 模块构建配置
# 进程通信模块（依赖 message, thread）

set(COMMUNICATION_SOURCES
    communication.cpp
    process_pipe.cpp
    shell.cpp
)

add_library(mylib_communication ${COMMUNICATION_SOURCES})

target_include_directories(mylib_communication PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

target_compile_definitions(mylib_communication PRIVATE MYLIB_EXPORTS)

target_link_libraries(mylib_communication PUBLIC mylib_message)

set_target_properties(mylib_communication PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)
