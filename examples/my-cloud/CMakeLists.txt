# examples/my-cloud/CMakeLists.txt
cmake_minimum_required(VERSION 3.20)
project(my-cloud VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 公共头文件目录
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src)

# 客户端源文件
set(CLIENT_SOURCES
    src/client/main.cpp
    src/client/ui/main_window.cpp
    src/client/ui/file_list_widget.cpp
    src/client/network/api_client.cpp
)

# 服务器源文件
set(SERVER_SOURCES
    src/server/main.cpp
    src/server/api/api_server.cpp
    src/server/storage/storage_manager.cpp
    src/server/database/database.cpp
)

# 客户端可执行文件
add_executable(my-cloud ${CLIENT_SOURCES})
target_link_libraries(my-cloud PRIVATE
    mylib_ui_core
    mylib_message
    mylib_file
    mylib_network
    mylib_config
    mylib_id
)

# 服务器可执行文件
add_executable(my-cloud-server ${SERVER_SOURCES})
target_link_libraries(my-cloud-server PRIVATE
    mylib_network
    mylib_file
    mylib_thread
    mylib_message
    mylib_config
    mylib_id
)

# 集成测试
add_executable(test_integration tests/test_integration.cpp
    src/client/ui/main_window.cpp
    src/client/ui/file_list_widget.cpp
    src/client/network/api_client.cpp
    src/server/api/api_server.cpp
    src/server/storage/storage_manager.cpp
    src/server/database/database.cpp
)
target_link_libraries(test_integration PRIVATE
    mylib_ui_core
    mylib_message
    mylib_file
    mylib_network
    mylib_config
    mylib_id
)