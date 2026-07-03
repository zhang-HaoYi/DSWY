# examples/my-cloud/CMakeLists.txt
cmake_minimum_required(VERSION 3.20)
project(my-cloud VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include_directories(${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src)

find_package(SDL2 QUIET)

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

if(SDL2_FOUND OR TARGET SDL2::SDL2)
    target_link_libraries(my-cloud PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_sdl2>
    )
    target_compile_definitions(my-cloud PRIVATE MYLIB_UI_SDL2_ENABLED)
elseif(TARGET mylib_ui_rhi)
    target_link_libraries(my-cloud PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_rhi>
    )
    target_compile_definitions(my-cloud PRIVATE MYLIB_UI_RHI_ENABLED)
endif()

# 服务器可执行文件
add_executable(my-cloud-server ${SERVER_SOURCES})
target_link_libraries(my-cloud-server PRIVATE
    mylib_network
    mylib_file
    mylib_thread
    mylib_message
    mylib_config
    mylib_id
    mylib_rhi
    mylib_rhi_opengl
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
    mylib_rhi
    mylib_rhi_opengl
)

if(SDL2_FOUND OR TARGET SDL2::SDL2)
    target_link_libraries(test_integration PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_sdl2>
    )
    target_compile_definitions(test_integration PRIVATE MYLIB_UI_SDL2_ENABLED)
elseif(TARGET mylib_ui_rhi)
    target_link_libraries(test_integration PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_rhi>
    )
    target_compile_definitions(test_integration PRIVATE MYLIB_UI_RHI_ENABLED)
endif()

# UI 初始化测试（逐步定位崩溃）
add_executable(test_ui_init tests/test_ui_init.cpp)
target_link_libraries(test_ui_init PRIVATE
    mylib_ui_core
    mylib_message
)
if(SDL2_FOUND OR TARGET SDL2::SDL2)
    target_link_libraries(test_ui_init PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_sdl2>
    )
    target_compile_definitions(test_ui_init PRIVATE MYLIB_UI_SDL2_ENABLED)
elseif(TARGET mylib_ui_rhi)
    target_link_libraries(test_ui_init PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_rhi>
    )
    target_compile_definitions(test_ui_init PRIVATE MYLIB_UI_RHI_ENABLED)
endif()