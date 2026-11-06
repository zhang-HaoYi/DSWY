# ==============================================================================
# RHI 渲染后端 / WebUI 测试
# 可执行程序统一输出至 build/tests/<构建类型>/rhi
# ==============================================================================

# ------------------------------------------------------------------------------
# 统一输出至 build/tests/<构建类型>/rhi
# ------------------------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/rhi")

mylib_add_simple_test(test_rhi              rhi)
mylib_add_simple_test(test_resource_manager rhi)
mylib_add_simple_test(test_webui_types      rhi)
mylib_add_simple_test(test_webui_buffer     rhi)
mylib_add_simple_test(test_webui_texture    rhi)
mylib_add_simple_test(test_webui_device     rhi)
mylib_add_simple_test(test_http_server      rhi)
mylib_add_simple_test(test_websocket_server rhi)
mylib_add_simple_test(test_command_queue    rhi)
mylib_add_simple_test(test_command_bridge   rhi)

# RHI WebUI 后端可视化测试
mylib_add_executable(
    NAME test_rhi_web
    SOURCES test_rhi_web.cpp
    DEPENDS rhi message
)
target_include_directories(test_rhi_web PRIVATE ${CMAKE_SOURCE_DIR}/include)
add_test(NAME test_rhi_web COMMAND test_rhi_web)

# RHI DirectX12 后端（Windows 专用）
if(WIN32)
    mylib_add_simple_test(test_rhi_dx12 rhi_dx12 debug_test)
endif()

# 显式注册防剥离回退测试（兜底口径）：
# 普通链接（无 WHOLE_ARCHIVE）、全程不调 force_register_all，依赖
# backend_registry::instance() 首用防御注册。触达 instance() 的目标须链接
# 本构建全部已构建后端（符号声明在头/实现随库/最终 exe 解析的拓扑推论）。
set(_RHI_FALLBACK_DEPS rhi debug_test)
if(TARGET mylib_rhi_opengl)
    list(APPEND _RHI_FALLBACK_DEPS rhi_opengl)
endif()
if(WIN32 AND TARGET mylib_rhi_dx12)
    list(APPEND _RHI_FALLBACK_DEPS rhi_dx12)
endif()
list(LENGTH _RHI_FALLBACK_DEPS _RHI_FALLBACK_LEN)
if(_RHI_FALLBACK_LEN GREATER 2)  # 至少链接到一个后端才有测试意义
    mylib_add_simple_test(test_rhi_register_fallback ${_RHI_FALLBACK_DEPS})
endif()

# RHI OpenGL 后端
if(OpenGL_FOUND AND glfw3_FOUND)
    mylib_add_simple_test(test_rhi_opengl rhi_opengl)

    # GL 绑定状态镜像 ↔ GL 实际状态 一致性探针（P5）
    # 需要真实 GL 上下文（gl_context 的 GLFW 隐藏窗口分支）：USE_GLFW 是
    # mylib_rhi_opengl 的 PRIVATE 定义，不传递给消费者 ⇒ 本目标须自行定义。
    mylib_add_simple_test(test_gl_bind_state rhi_opengl debug_test)
    target_compile_definitions(test_gl_bind_state PRIVATE USE_GLFW)

    # P6-B R1：GL 原生 half 扩展矩阵 + DX12 DXC 可用性探针（无参秒级；GL 65542
    # 按 G-2 口径真空跑 SKIP 绿——同 test_gl_bind_state 的 GLFW 隐藏窗口夹具）
    mylib_add_simple_test(test_rhi_fp16_ext_probe rhi_opengl debug_test)
    target_compile_definitions(test_rhi_fp16_ext_probe PRIVATE USE_GLFW)

    # GL 缓冲池溢出模式状态机单测（纯逻辑，无需 GL 上下文；回归 2026-11-01
    # 显存假告警：采样失败不得借 85/80 滞回自激振荡）
    mylib_add_simple_test(test_gl_buffer_pool_overflow rhi_opengl debug_test)
else()
    mylib_add_simple_test(test_rhi_opengl message)
endif()

# DX12 显存缓冲池单元测试（Windows + DX12 目标可用时）
if(WIN32 AND TARGET mylib_rhi_dx12)
    mylib_add_executable(
        NAME test_dx12_buffer_pool
        SOURCES test_dx12_buffer_pool.cpp
        DEPENDS rhi rhi_dx12 debug_test message
    )
    add_test(NAME test_dx12_buffer_pool COMMAND test_dx12_buffer_pool)
endif()

# DX12 三硬件队列重叠专项测试（L2-A：DIRECT/COMPUTE/COPY 队列 + 独立 fence + 衔接）
if(WIN32 AND TARGET mylib_rhi_dx12)
    mylib_add_executable(
        NAME test_command_queue_triple
        SOURCES test_command_queue_triple.cpp
        DEPENDS rhi rhi_dx12 debug_test message
    )
    add_test(NAME test_command_queue_triple COMMAND test_command_queue_triple)
endif()

# DX12 COPY vs DIRECT 上传/读回最小隔离实验（定位 DEVICE_REMOVED 根因，手工运行用）
if(WIN32 AND TARGET mylib_rhi_dx12)
    mylib_add_executable(
        NAME test_copy_isolate
        SOURCES test_copy_isolate.cpp
        DEPENDS rhi rhi_dx12 debug_test message
    )
endif()

# T2-A：批尾延迟等待 API 测试（end_batch_submit_deferred / wait_deferred，GL+DX12 双后端）
# USE_GLFW：真实 GL 上下文（gl_context 隐藏窗口分支）——该宏为 mylib_rhi_opengl 的
# PRIVATE 定义不传递给消费者，与 test_gl_bind_state 同款须本目标自行定义。
set(_DEFERRED_SUBMIT_DEPS rhi debug_test message)
if(OpenGL_FOUND AND glfw3_FOUND AND TARGET mylib_rhi_opengl)
    list(APPEND _DEFERRED_SUBMIT_DEPS rhi_opengl)
endif()
mylib_add_executable(
    NAME test_rhi_deferred_submit
    SOURCES test_rhi_deferred_submit.cpp
    DEPENDS ${_DEFERRED_SUBMIT_DEPS}
)
unset(_DEFERRED_SUBMIT_DEPS)
target_compile_definitions(test_rhi_deferred_submit PRIVATE USE_GLFW)
add_test(NAME test_rhi_deferred_submit_gl COMMAND test_rhi_deferred_submit --opengl)
if(WIN32)
    add_test(NAME test_rhi_deferred_submit_dx12 COMMAND test_rhi_deferred_submit --dx12)
endif()

# HLSL 编译工具（开发辅助程序，不注册 CTest）
if(WIN32 AND MSVC)
    add_executable(test_hlsl_compile test_hlsl_compile.cpp)
    target_link_libraries(test_hlsl_compile PRIVATE d3dcompiler)
endif()

# ------------------------------------------------------------------------------
# 符号面补链（RHI 显式注册改造，2026-10）
# ------------------------------------------------------------------------------
# 全局存在性宏（MYLIB_RHI_HAS_OPENGL / MYLIB_RHI_HAS_DX12，顶层 CMake 定义）下，
# 凡触达 backend_registry::instance() / context_factory::create 的 TU 会引用
# 「本构建全部已构建后端」的 register_backend 符号——符号声明在头、实现随后端库、
# 最终 exe 解析（拓扑见 rhi/backend_registry.h 顶部注释）。
# 单后端目标（如 test_rhi_dx12 只链 dx12）与纯 rhi 目标因此需补链缺失后端；
# 未触达 instance() 的目标链上也不会拉入任何后端 obj（静态库按符号惰性拉入，零成本）。
set(_RHI_ALL_TESTS
    test_rhi test_resource_manager test_webui_types test_webui_buffer
    test_webui_texture test_webui_device test_http_server test_websocket_server
    test_command_queue test_command_bridge test_rhi_web
    test_rhi_dx12 test_rhi_register_fallback test_rhi_opengl test_gl_bind_state
    test_dx12_buffer_pool test_command_queue_triple test_copy_isolate
    test_rhi_deferred_submit test_rhi_fp16_ext_probe test_gl_buffer_pool_overflow)
foreach(_t ${_RHI_ALL_TESTS})
    if(TARGET ${_t})
        if(TARGET mylib_rhi_opengl)
            target_link_libraries(${_t} PRIVATE mylib_rhi_opengl)
        endif()
        if(WIN32 AND TARGET mylib_rhi_dx12)
            target_link_libraries(${_t} PRIVATE mylib_rhi_dx12)
        endif()
    endif()
endforeach()
unset(_RHI_ALL_TESTS)
