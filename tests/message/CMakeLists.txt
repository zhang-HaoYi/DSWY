# ==============================================================================
# 消息系统测试
# 可执行程序统一输出至 tests/release/message
# ==============================================================================

# ------------------------------------------------------------------------------
# 统一输出至 tests/release/message
# ------------------------------------------------------------------------------
foreach(_cfg DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${_cfg} "${CMAKE_SOURCE_DIR}/tests/release/message")
endforeach()
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/tests/release/message")

mylib_add_simple_test(test_message      message)
mylib_add_simple_test(test_message_fmt  message)

# message 进阶测试（依赖 message_node 时启用）
if(TARGET mylib_message_node)
    mylib_add_simple_test(test_message_node message_node)

    mylib_add_executable(
        NAME test_message_bus
        SOURCES test_message_bus.cpp
        DEPENDS message_node
    )
    add_test(NAME test_message_bus COMMAND test_message_bus)
endif()

mylib_add_executable(
    NAME test_message_comprehensive
    SOURCES test_message_comprehensive.cpp
    DEPENDS message
)
target_compile_options(test_message_comprehensive PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
if(TARGET mylib_message_node)
    target_link_libraries(test_message_comprehensive PRIVATE mylib_message_node)
    target_compile_definitions(test_message_comprehensive PRIVATE MYLIB_NODE_ENABLED)
endif()
add_test(NAME test_message_comprehensive COMMAND test_message_comprehensive)
