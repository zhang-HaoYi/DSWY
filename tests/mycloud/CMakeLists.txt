# ==============================================================================
# my-cloud 私有云系统测试（源文件位于 examples/my-cloud/src）
# 公共配置（MYCLOUD_* 变量与 _mycloud_link_ui_backend 函数）在顶层 tests/CMakeLists.txt 定义
# 可执行程序统一输出至 tests/release/mycloud
# ==============================================================================

# ------------------------------------------------------------------------------
# 统一输出至 tests/release/mycloud
# ------------------------------------------------------------------------------
foreach(_cfg DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${_cfg} "${CMAKE_SOURCE_DIR}/tests/release/mycloud")
endforeach()
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/tests/release/mycloud")

# 集成测试
mylib_add_executable(
    NAME test_integration
    SOURCES test_integration.cpp
        ${MYCLOUD_CLIENT_UI_SRC}
        ${MYCLOUD_CLIENT_NETWORK_SRC}
        ${MYCLOUD_SERVER_API_SRC}
        ${MYCLOUD_SERVER_STORAGE_SRC}
        ${MYCLOUD_SERVER_DATABASE_SRC}
    DEPENDS ui_core message file network config id rhi rhi_opengl
)
target_include_directories(test_integration PRIVATE ${MYCLOUD_INCLUDE_DIRS})
_mycloud_link_ui_backend(test_integration)
add_test(NAME test_integration COMMAND test_integration)

# UI 初始化测试
mylib_add_executable(
    NAME test_ui_init
    SOURCES test_ui_init.cpp
    DEPENDS ui_core message
)
target_include_directories(test_ui_init PRIVATE ${MYCLOUD_INCLUDE_DIRS})
_mycloud_link_ui_backend(test_ui_init)
add_test(NAME test_ui_init COMMAND test_ui_init)

# API 服务器测试
mylib_add_executable(
    NAME test_api
    SOURCES test_api.cpp
        ${MYCLOUD_SERVER_API_SRC}
        ${MYCLOUD_SERVER_STORAGE_SRC}
        ${MYCLOUD_SERVER_DATABASE_SRC}
    DEPENDS network file config message runtime id rhi
)
target_include_directories(test_api PRIVATE ${MYCLOUD_INCLUDE_DIRS})
add_test(NAME test_api COMMAND test_api)

# 客户端网络测试
mylib_add_executable(
    NAME test_client_network
    SOURCES test_client_network.cpp
        ${MYCLOUD_CLIENT_NETWORK_SRC}
    DEPENDS network message config
)
target_include_directories(test_client_network PRIVATE ${MYCLOUD_INCLUDE_DIRS})
add_test(NAME test_client_network COMMAND test_client_network)

# 客户端 UI 测试
mylib_add_executable(
    NAME test_client_ui
    SOURCES test_client_ui.cpp
        ${MYCLOUD_CLIENT_UI_SRC}
        ${MYCLOUD_CLIENT_NETWORK_SRC}
    DEPENDS ui_core message file config id
)
target_include_directories(test_client_ui PRIVATE ${MYCLOUD_INCLUDE_DIRS})
_mycloud_link_ui_backend(test_client_ui)
add_test(NAME test_client_ui COMMAND test_client_ui)

# 数据库测试
mylib_add_executable(
    NAME test_database
    SOURCES test_database.cpp
        ${MYCLOUD_SERVER_DATABASE_SRC}
    DEPENDS message runtime
)
target_include_directories(test_database PRIVATE ${MYCLOUD_INCLUDE_DIRS})
if(TARGET nlohmann_json::nlohmann_json)
    target_link_libraries(test_database PRIVATE nlohmann_json::nlohmann_json)
endif()
add_test(NAME test_database COMMAND test_database)

# 存储管理测试
mylib_add_executable(
    NAME test_storage
    SOURCES test_storage.cpp
        ${MYCLOUD_SERVER_STORAGE_SRC}
        ${MYCLOUD_SERVER_DATABASE_SRC}
    DEPENDS file message runtime config
)
target_include_directories(test_storage PRIVATE ${MYCLOUD_INCLUDE_DIRS})
add_test(NAME test_storage COMMAND test_storage)
