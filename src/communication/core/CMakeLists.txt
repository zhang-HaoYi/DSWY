# communication 核心模块构建配置
# 进程通信核心功能（依赖 message）

add_library(mylib_communication
    communication.cpp
    process_pipe.cpp
    shell.cpp
    ../shared_detail.cpp
)

target_include_directories(mylib_communication PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

target_compile_definitions(mylib_communication PRIVATE MYLIB_EXPORTS)

target_link_libraries(mylib_communication PUBLIC mylib_message)

# communication_module.hpp 包含 docker/docker_ipc.hpp，后者间接引用 nlohmann/json，
# 需要将 nlohmann_json 的 include 路径传递给所有 communication 模块的消费者
find_package(nlohmann_json QUIET)
if(nlohmann_json_FOUND)
    target_link_libraries(mylib_communication PUBLIC nlohmann_json::nlohmann_json)
endif()

set_target_properties(mylib_communication PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)
