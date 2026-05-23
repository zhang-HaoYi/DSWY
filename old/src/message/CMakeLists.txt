# message 模块构建配置
# 日志输出模块（基础模块，无依赖）

# 源文件
set(MESSAGE_SOURCES
    console.cpp
    print.cpp
)

# 创建静态/动态库
add_library(mylib_message ${MESSAGE_SOURCES})

# 设置 C++17 标准
target_compile_features(mylib_message PUBLIC cxx_std_17)

# 包含目录
target_include_directories(mylib_message
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

# 编译定义
target_compile_definitions(mylib_message
    PRIVATE
        MYLIB_EXPORTS
)

# 设置库属性
set_target_properties(mylib_message PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

# 依赖：无（message 是基础模块）
