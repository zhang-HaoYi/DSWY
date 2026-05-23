# thread 模块构建配置
# 线程池模块（依赖 message）

set(THREAD_SOURCES pool.cpp)

add_library(mylib_thread ${THREAD_SOURCES})

target_include_directories(mylib_thread PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

target_compile_definitions(mylib_thread PRIVATE MYLIB_EXPORTS)

target_link_libraries(mylib_thread PUBLIC mylib_message)

set_target_properties(mylib_thread PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)
