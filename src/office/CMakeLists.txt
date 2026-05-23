# office 模块构建配置
# 办公文档模块（依赖 message, config, file）

add_library(mylib_office INTERFACE)

target_include_directories(mylib_office INTERFACE
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

# 依赖
target_link_libraries(mylib_office INTERFACE 
    mylib_message 
    mylib_config 
    mylib_file
)

# Windows 平台需要链接 OLE 库
if(WIN32)
    target_link_libraries(mylib_office INTERFACE ole32 oleaut32)
endif()
