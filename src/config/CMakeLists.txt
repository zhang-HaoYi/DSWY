# config 模块构建配置
# 配置管理模块（依赖 message, nlohmann_json）

# 查找依赖
find_package(nlohmann_json QUIET)

# 源文件
set(CONFIG_SOURCES
    config.cpp
)

# 创建静态/动态库
add_library(mylib_config ${CONFIG_SOURCES})

# 设置 C++17 标准
target_compile_features(mylib_config PUBLIC cxx_std_17)

# 包含目录
target_include_directories(mylib_config
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

# 依赖 message 模块和 nlohmann_json
target_link_libraries(mylib_config
    PUBLIC
        mylib_message
)

if(nlohmann_json_FOUND)
    target_link_libraries(mylib_config PUBLIC nlohmann_json::nlohmann_json)
endif()

# 编译定义
target_compile_definitions(mylib_config
    PRIVATE
        MYLIB_EXPORTS
)

# 设置库属性
set_target_properties(mylib_config PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)
