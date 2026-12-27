# ==============================================================================
# RHI 渲染后端 / WebUI 测试
# 可执行程序统一输出至 build/tests/<构建类型>/rhi（子分支 hook 输出至 rhi/hook）
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DSWYDebugConfig.cmake")

# ------------------------------------------------------------------------------
# 统一输出至 build/tests/<构建类型>/rhi
# ------------------------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/rhi")

# 子目录测试源（tests/rhi/hook/）相对 CMAKE_CURRENT_SOURCE_DIR 解析：
# dswy_add_executable 的 SOURCES 是相对路径，显式给出 hook/ 前缀即可。

# ------------------------------------------------------------------------------
# 聚合构建目标 test_rhi 的目标收集列表（STANDARDS §4.6）
# ------------------------------------------------------------------------------
# 本目录实际创建的全部测试目标，按「创建点」逐段追加到本列表，文件末尾统一
# add_custom_target(test_rhi DEPENDS ${_RHI_ALL_TEST_TARGETS})。
#
# 条件目标（WIN32 / TARGET dswy_rhi_dx12 / TARGET dswy_rhi_vulkan /
# OpenGL_FOUND AND glfw3_FOUND / TARGET dswy_ui_rhi ...）必须在本段真正创建它
# 的同一条件分支内追加，不得在末尾硬写目标名：硬写一个未创建的目标名会让
# CMake 在配置期（未建目标）或构建期报错。tests/ai 的 test_ai 先例是硬写名单，
# 本文件不沿用该写法。
#
# 新增目标必须同步追加到本列表，否则聚合目标漏构建（见文件末尾 R2 接入点）。
set(_RHI_ALL_TEST_TARGETS)

dswy_add_simple_test(test_resource_manager rhi debug_test)
dswy_add_simple_test(test_webui_types      rhi debug_test)
dswy_add_simple_test(test_webui_buffer     rhi debug_test)
dswy_add_simple_test(test_webui_texture    rhi debug_test)
dswy_add_simple_test(test_webui_device     rhi debug_test)
dswy_add_simple_test(test_http_server      rhi debug_test)
dswy_add_simple_test(test_websocket_server rhi debug_test)
dswy_add_simple_test(test_command_queue    rhi debug_test)
dswy_add_simple_test(test_command_bridge   rhi debug_test)
list(APPEND _RHI_ALL_TEST_TARGETS
    test_resource_manager test_webui_types test_webui_buffer test_webui_texture
    test_webui_device test_http_server test_websocket_server
    test_command_queue test_command_bridge)

# RHI DirectX12 后端（Windows 专用）
if(WIN32)
    dswy_add_simple_test(test_rhi_dx12 rhi_dx12 debug_test)
    list(APPEND _RHI_ALL_TEST_TARGETS test_rhi_dx12)

    # T16：Agility SDK 1.621 / DXC 1.10 / SM 6.10 静态准备（导出 + 运行时版本 +
    # profile 参数化 + cs_6_10 dx/linalg 静态编译 + 选择层独立能力轴；无驱动门）
    dswy_add_simple_test(test_rhi_dx12_toolchain rhi_dx12 debug_test)
    list(APPEND _RHI_ALL_TEST_TARGETS test_rhi_dx12_toolchain)
endif()

# 显式注册防剥离回退测试（兜底口径）：
# 普通链接（无 WHOLE_ARCHIVE）、全程不调 force_register_all，依赖
# backend_registry::instance() 首用防御注册。触达 instance() 的目标须链接
# 本构建全部已构建后端（符号声明在头/实现随库/最终 exe 解析的拓扑推论）。
set(_RHI_FALLBACK_DEPS rhi debug_test)
if(TARGET dswy_rhi_opengl)
    list(APPEND _RHI_FALLBACK_DEPS rhi_opengl)
endif()
if(WIN32 AND TARGET dswy_rhi_dx12)
    list(APPEND _RHI_FALLBACK_DEPS rhi_dx12)
endif()
# T3 Vulkan 目标门禁（依赖/开关发现）：目标仅在 DSWY_RHI_WITH_VULKAN=ON 且
# find_package(Vulkan) 成功时存在（与 DSWY_RHI_HAS_VULKAN 宏同源同值），
# 门禁用 TARGET 存在性即等价于"依赖 + 开关"发现，无需重复 find_package。
if(TARGET dswy_rhi_vulkan)
    list(APPEND _RHI_FALLBACK_DEPS rhi_vulkan)
endif()
list(LENGTH _RHI_FALLBACK_DEPS _RHI_FALLBACK_LEN)
if(_RHI_FALLBACK_LEN GREATER 2)  # 至少链接到一个后端才有测试意义
    dswy_add_simple_test(test_rhi_register_fallback ${_RHI_FALLBACK_DEPS})

    # T10.2（C9 修复）：设备选择回退矩阵（假后端模拟 dx12 不可用 / vk 已注册但
    # initialize 失败 / gl 可用 / 显式排除 vk）；用例名 fallback_no_vk_throw。
    # 与上面同一链接要求（触达 backend_registry::instance() ⇒ 链全部已构建后端）。
    dswy_add_simple_test(test_rhi_fallback_matrix ${_RHI_FALLBACK_DEPS})
    list(APPEND _RHI_ALL_TEST_TARGETS
        test_rhi_register_fallback test_rhi_fallback_matrix)
endif()

# T10.2（G8）：设备能力查询 API 单元测试（DX12 真机；无 DX12 环境运行期
# SKIP exit 77 + 打印原因，经 CTest SKIP_RETURN_CODE=77 记为 skip 而非失败）。
if(WIN32 AND TARGET dswy_rhi_dx12)
    dswy_add_simple_test(test_device_caps rhi rhi_dx12 debug_test)
    set_tests_properties(test_device_caps PROPERTIES SKIP_RETURN_CODE 77)
    list(APPEND _RHI_ALL_TEST_TARGETS test_device_caps)
endif()

# ------------------------------------------------------------------------------
# T4 Vulkan device 核心测试（门禁：目标存在 = 依赖 + 开关发现，同 T3 口径）
# ------------------------------------------------------------------------------
# - 链接 Vulkan::Vulkan：测试直接消费 <vulkan/vulkan.h> 头与 loader 符号
#   （dswy_rhi_vulkan 对 Vulkan 是 PRIVATE/LINK_ONLY，不向消费者传播 include）
# - ENVIRONMENT DSWY_RHI_VK_VALIDATION=1：C15 门禁——Release 构建也强制开
#   validation（debug 构建本就默认开）；layer 发现由 vk_ensure_layer_search_path
#   按 vulkan-1.dll 同目录注入 VK_LAYER_PATH
# - 仍需加入文件末尾的 _RHI_ALL_TEST_TARGETS 补链 foreach（触达
#   backend_registry::instance() 的 TU 须链接本构建全部已构建后端）
# - 同时逐个追加进聚合目标收集列表（循环变量 ${_vk}，不得硬写 4 个名字）
if(TARGET dswy_rhi_vulkan)
    # layer 搜索路径：exe 按名加载到系统 loader（System32\vulkan-1.dll）时其同目录
    # 无 vcpkg layer manifest ⇒ 以 VK_LAYER_PATH 显式指向 vcpkg bin（release +
    # debug 双目录；字面 ';' 用 \; 转义防 CMake 列表切分）。目录由 find_package(Vulkan)
    # 的 Vulkan_LIBRARY 推导（不硬编码环境路径）。
    get_filename_component(_vk_prefix "${Vulkan_LIBRARY}" DIRECTORY)   # .../x64-windows/lib
    get_filename_component(_vk_prefix "${_vk_prefix}" DIRECTORY)       # .../x64-windows
    set(_RHI_VK_LAYER_PATH "${_vk_prefix}/bin\;${_vk_prefix}/debug/bin")

    set(_RHI_VK_TESTS
        test_rhi_vk_context
        test_rhi_vk_resources
        test_rhi_vk_buffer_pool
        test_rhi_vk_device_info
    )
    foreach(_vk ${_RHI_VK_TESTS})
        dswy_add_simple_test(${_vk} rhi_vulkan debug_test message)
        if(TARGET Vulkan::Vulkan)
            target_link_libraries(${_vk} PRIVATE Vulkan::Vulkan)
        elseif(TARGET Vulkan::Loader)
            target_link_libraries(${_vk} PRIVATE Vulkan::Loader)
        endif()
        # C15：DSWY_RHI_VK_VALIDATION=1 —— Release 也强制开 validation
        # （debug 构建本就默认开）；VK_LAYER_PATH —— layer 发现（见上）
        set_tests_properties(${_vk} PROPERTIES
            ENVIRONMENT "DSWY_RHI_VK_VALIDATION=1;VK_LAYER_PATH=${_RHI_VK_LAYER_PATH}")
        list(APPEND _RHI_ALL_TEST_TARGETS ${_vk})
    endforeach()
    unset(_RHI_VK_TESTS)
    unset(_vk)
    unset(_vk_prefix)
endif()

# ------------------------------------------------------------------------------
# rhi_ui_renderer 批处理 × 裁剪 / 圆角填充 回归测试（反哺：缺陷 A 深色带、缺陷 B 圆角缺墨）
#
# test_ui_rhi_batch    —— 纯逻辑（记录期裁剪语义 + 圆角瓦片几何），无图形依赖，
#                         与生产路径共用 src/UI/rhi/ui_rhi_draw_state.h 的实现。
# test_ui_rhi_batch_gl —— 出图像素回归（GLFW 隐藏窗口 + FBO 离屏读回），需要
#                         dswy_ui_rhi 与 OpenGL/GLEW；无 GL 上下文时真空跑 PASS
#                         并打印自描述汇总行（口径同 test_gl_bind_state）。
# ------------------------------------------------------------------------------
dswy_add_simple_test(test_ui_rhi_batch ui_rhi ui_core debug_test message)
list(APPEND _RHI_ALL_TEST_TARGETS test_ui_rhi_batch)
if(TARGET OpenGL::GL)
    target_link_libraries(test_ui_rhi_batch PRIVATE OpenGL::GL)
endif()

if(TARGET dswy_ui_rhi AND OpenGL_FOUND AND GLEW_FOUND)
    dswy_add_executable(
        NAME test_ui_rhi_batch_gl
        SOURCES test_ui_rhi_batch_gl.cpp
        DEPENDS ui_rhi ui_core debug_test message
    )
    if(TARGET OpenGL::GL)
        target_link_libraries(test_ui_rhi_batch_gl PRIVATE OpenGL::GL)
    endif()
    if(TARGET GLEW::GLEW)
        target_link_libraries(test_ui_rhi_batch_gl PRIVATE GLEW::GLEW)
    endif()
    # 真实 GL 上下文走 gl_context 的 GLFW 隐藏窗口分支：USE_GLFW 是
    # dswy_rhi_opengl 的 PRIVATE 定义、不向消费者传播，须本目标自行定义
    # （与 test_gl_bind_state 同一配方）。
    target_compile_definitions(test_ui_rhi_batch_gl PRIVATE USE_GLFW)
    add_test(NAME test_ui_rhi_batch_gl COMMAND test_ui_rhi_batch_gl)
    list(APPEND _RHI_ALL_TEST_TARGETS test_ui_rhi_batch_gl)
endif()

# T4 反哺：RHI 抽象缺口跨后端验收（float/vec4 uniform、动态状态/拓扑、
# uniform location 与编译日志、sampler 绑定、附件化 framebuffer）
dswy_add_executable(
    NAME test_rhi_graphics_state
    SOURCES test_rhi_graphics_state.cpp
    DEPENDS rhi ui_rhi ui_core debug_test message
)
target_compile_definitions(test_rhi_graphics_state PRIVATE USE_GLFW)
if(TARGET OpenGL::GL)
    target_link_libraries(test_rhi_graphics_state PRIVATE OpenGL::GL)
endif()
if(TARGET GLEW::GLEW)
    target_link_libraries(test_rhi_graphics_state PRIVATE GLEW::GLEW)
endif()
add_test(NAME test_rhi_graphics_state_gl COMMAND test_rhi_graphics_state)
if(WIN32)
    add_test(NAME test_rhi_graphics_state_dx12 COMMAND test_rhi_graphics_state)
endif()
list(APPEND _RHI_ALL_TEST_TARGETS test_rhi_graphics_state)

# RHI OpenGL 后端
if(OpenGL_FOUND AND glfw3_FOUND)
    # GL 绑定状态镜像 ↔ GL 实际状态 一致性探针（P5）
    # 需要真实 GL 上下文（gl_context 的 GLFW 隐藏窗口分支）：USE_GLFW 是
    # dswy_rhi_opengl 的 PRIVATE 定义，不传递给消费者 ⇒ 本目标须自行定义。
    dswy_add_simple_test(test_gl_bind_state rhi_opengl debug_test)
    target_compile_definitions(test_gl_bind_state PRIVATE USE_GLFW)

    # P6-B R1：GL 原生 half 扩展矩阵 + DX12 DXC 可用性探针（无参秒级；GL 65542
    # 按 G-2 口径真空跑 SKIP 绿——同 test_gl_bind_state 的 GLFW 隐藏窗口夹具）
    dswy_add_simple_test(test_rhi_fp16_ext_probe rhi_opengl debug_test)
    target_compile_definitions(test_rhi_fp16_ext_probe PRIVATE USE_GLFW)

    # GL 缓冲池溢出模式状态机单测（纯逻辑，无需 GL 上下文；回归 2026-11-01
    # 显存假告警：采样失败不得借 85/80 滞回自激振荡）
    dswy_add_simple_test(test_gl_buffer_pool_overflow rhi_opengl debug_test)

    # T1：device_info 的共享内存（LDS）上限字段探针——钉住 GL 后端确实查询并上报
    # GL_MAX_COMPUTE_SHARED_MEMORY_SIZE（0x8262），真值独立重查、不取自被测方。
    # 需真实 GL 上下文（同 test_gl_bind_state 的 GLFW 隐藏窗口夹具）。
    dswy_add_simple_test(test_gl_device_lds rhi_opengl debug_test)
    target_compile_definitions(test_gl_device_lds PRIVATE USE_GLFW)

    # T2：RHI 整数纹理格式（r32_uint / r32g32_uint）探针——钉住三后端映射表齐备、
    # 整数格式强制 GL_NEAREST（线性过滤在整数格式上行为未定义）、非整数格式不受影响。
    # 需真实 GL 上下文（同 test_gl_bind_state 的 GLFW 隐藏窗口夹具）。
    dswy_add_simple_test(test_rhi_int_format rhi_opengl debug_test)
    target_compile_definitions(test_rhi_int_format PRIVATE USE_GLFW)

    # GL 唯一执行线程（提交执行器）：原地投递 / 跨线程投递 / 设备级创建 /
    # 执行权交接 / 无执行线程拒绝 五用例；需真实 GL 上下文（同上夹具）
    dswy_add_simple_test(test_gl_submit_executor rhi_opengl debug_test)
    target_compile_definitions(test_gl_submit_executor PRIVATE USE_GLFW)

    # T5 修复轮：GL 命令缓冲段末 scissor/深度状态归还与 view_renderer uniform 回归
    dswy_add_simple_test(test_gl_frame_state rhi_opengl debug_test)
    target_compile_definitions(test_gl_frame_state PRIVATE USE_GLFW)

    list(APPEND _RHI_ALL_TEST_TARGETS
        test_gl_bind_state test_rhi_fp16_ext_probe test_gl_buffer_pool_overflow
        test_gl_device_lds test_rhi_int_format test_gl_submit_executor
        test_gl_frame_state)
endif()
# 说明：原 else() 分支只创建一个 OpenGL 后端冒烟目标（纯 print、无断言），已按
# STANDARDS §4.2/§4.6 于 2026-12-01 摘除（源文件与目标一并删除，见方案 §7.6）。
# 该分支删除后本段其余 3 个目标在无 GL 构型下不构建，故不再设 else()——聚合
# 目标 test_rhi 相应只收本段已创建者。

# DX12 显存缓冲池单元测试（Windows + DX12 目标可用时）
if(WIN32 AND TARGET dswy_rhi_dx12)
    dswy_add_executable(
        NAME test_dx12_buffer_pool
        SOURCES test_dx12_buffer_pool.cpp
        DEPENDS rhi rhi_dx12 debug_test message
    )
    add_test(NAME test_dx12_buffer_pool COMMAND test_dx12_buffer_pool)
    list(APPEND _RHI_ALL_TEST_TARGETS test_dx12_buffer_pool)
endif()

# DX12 三硬件队列重叠专项测试（L2-A：DIRECT/COMPUTE/COPY 队列 + 独立 fence + 衔接）
if(WIN32 AND TARGET dswy_rhi_dx12)
    dswy_add_executable(
        NAME test_command_queue_triple
        SOURCES test_command_queue_triple.cpp
        DEPENDS rhi rhi_dx12 debug_test message
    )
    add_test(NAME test_command_queue_triple COMMAND test_command_queue_triple)
    list(APPEND _RHI_ALL_TEST_TARGETS test_command_queue_triple)
endif()

# DX12 COPY vs DIRECT 上传/读回最小隔离实验（定位 DEVICE_REMOVED 根因，手工运行用）
# 无 add_test，但它是本目录的构建目标（main 内有 verify() 真校验），故纳入聚合列表。
if(WIN32 AND TARGET dswy_rhi_dx12)
    dswy_add_executable(
        NAME test_copy_isolate
        SOURCES test_copy_isolate.cpp
        DEPENDS rhi rhi_dx12 debug_test message
    )
    list(APPEND _RHI_ALL_TEST_TARGETS test_copy_isolate)
endif()

# T2-A：批尾延迟等待 API 测试（end_batch_submit_deferred / wait_deferred，GL+DX12 双后端）
# USE_GLFW：真实 GL 上下文（gl_context 隐藏窗口分支）——该宏为 dswy_rhi_opengl 的
# PRIVATE 定义不传递给消费者，与 test_gl_bind_state 同款须本目标自行定义。
set(_DEFERRED_SUBMIT_DEPS rhi debug_test message)
if(OpenGL_FOUND AND glfw3_FOUND AND TARGET dswy_rhi_opengl)
    list(APPEND _DEFERRED_SUBMIT_DEPS rhi_opengl)
endif()
dswy_add_executable(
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
list(APPEND _RHI_ALL_TEST_TARGETS test_rhi_deferred_submit)

# RHI 调试层（R2 接线与退出报告）行为测试
# 门禁：纯 rhi + debug_test，不需要任何真实后端（用例用假 context 验证包装转发）。
# 两态兜底：Debug 构型 RHI_DEBUG_ENABLE=1（用例走启用态分支），Release=0
# （走关闭态分支），两态都必须编过 —— 见 tests/rhi/test_rhi_debug_layer.cpp。
dswy_add_simple_test(test_rhi_debug_layer rhi debug_test)
list(APPEND _RHI_ALL_TEST_TARGETS test_rhi_debug_layer)

# ------------------------------------------------------------------------------
# T2：rhi::hook present 抓帧钩子测试（源码在 tests/rhi/hook/ 子分支）
# ------------------------------------------------------------------------------
# 门禁：rhi_hook + debug_test，不需要真实 GPU（用例用假 context 覆盖默认透明、
# 换槽、backend_type 映射、软失败与 runtime 缓冲所有权）。
# 两态兜底：Debug 构型 RHI_HOOK_ENABLE=1（钩子 API 存在），Release=0（整头为空）；
# 本测试两态都编得过、都跑。子目录源不能用 dswy_add_simple_test（它按当前目录
# 找 <target>.cpp），故显式 dswy_add_executable + add_test，并追加到聚合列表。
dswy_add_executable(
    NAME test_rhi_hook
    SOURCES hook/test_rhi_hook.cpp
    DEPENDS rhi_hook rhi debug_test runtime runtime_memory
)
add_test(NAME test_rhi_hook COMMAND test_rhi_hook)
# 子分支输出路径：build/tests/<构建类型>/rhi/hook（与源码目录 tests/rhi/hook 镜像）
dswy_set_output_directory(test_rhi_hook KIND test MODULE rhi/hook)
list(APPEND _RHI_ALL_TEST_TARGETS test_rhi_hook)

# ------------------------------------------------------------------------------
# 变量别名兼容与调试宏默认值测试（新增库行为验收）
# ------------------------------------------------------------------------------
dswy_add_simple_test(test_rhi_compat rhi debug_test)
list(APPEND _RHI_ALL_TEST_TARGETS test_rhi_compat)

# 旧键 MYLIB_PERF_TIMELINE 优先级 + perf_timeline.h 先于 debug_config.hpp 的包含顺序验收
# （两个目标分别以旧键 =1 / =0 编译，断言 DSWY_PERF_TIMELINE 跟随旧键且无重复定义）
dswy_add_executable(
    NAME test_rhi_compat_perf_legacy_on
    SOURCES test_rhi_compat_perf_legacy.cpp
    DEPENDS rhi debug_test
)
target_compile_definitions(test_rhi_compat_perf_legacy_on PRIVATE
    MYLIB_PERF_TIMELINE=1 RHI_COMPAT_EXPECT_PERF_TIMELINE=1)
add_test(NAME test_rhi_compat_perf_legacy_on COMMAND test_rhi_compat_perf_legacy_on)
list(APPEND _RHI_ALL_TEST_TARGETS test_rhi_compat_perf_legacy_on)

dswy_add_executable(
    NAME test_rhi_compat_perf_legacy_off
    SOURCES test_rhi_compat_perf_legacy.cpp
    DEPENDS rhi debug_test
)
target_compile_definitions(test_rhi_compat_perf_legacy_off PRIVATE
    MYLIB_PERF_TIMELINE=0 RHI_COMPAT_EXPECT_PERF_TIMELINE=0)
add_test(NAME test_rhi_compat_perf_legacy_off COMMAND test_rhi_compat_perf_legacy_off)
list(APPEND _RHI_ALL_TEST_TARGETS test_rhi_compat_perf_legacy_off)

# ------------------------------------------------------------------------------
# 跨后端抽象一致性测试（同一测试体仅初始化配置的 backend 字段不同）
# 本构建预期已构建后端 = DSWY_RHI_HAS_OPENGL / DSWY_RHI_HAS_DX12 / DSWY_RHI_HAS_VULKAN；
# 预期后端必须全部注册并真实初始化跑通（无 SKIP 退出码）。
# WebUI 仅为保留枚举、当前未接入注册面，不在此注册永久 SKIP 用例。
# ------------------------------------------------------------------------------
dswy_add_executable(
    NAME test_rhi_backend_consistency
    SOURCES test_rhi_backend_consistency.cpp
    DEPENDS rhi debug_test message
)
# GL 上下文隐藏窗口分支：USE_GLFW 为 dswy_rhi_opengl 的 PRIVATE 定义，不向消费者传播
target_compile_definitions(test_rhi_backend_consistency PRIVATE USE_GLFW)
add_test(NAME test_rhi_backend_consistency_auto COMMAND test_rhi_backend_consistency)
if(WIN32 AND TARGET dswy_rhi_dx12)
    add_test(NAME test_rhi_backend_consistency_dx12 COMMAND test_rhi_backend_consistency --backend=directx12)
    endif()
if(TARGET dswy_rhi_opengl)
    add_test(NAME test_rhi_backend_consistency_opengl COMMAND test_rhi_backend_consistency --backend=opengl)
    endif()
if(TARGET dswy_rhi_vulkan)
    add_test(NAME test_rhi_backend_consistency_vulkan COMMAND test_rhi_backend_consistency --backend=vulkan)
    endif()
list(APPEND _RHI_ALL_TEST_TARGETS test_rhi_backend_consistency)
if(TARGET dswy_rhi_vulkan)
    # 与 Vulkan 专项测试同一环境：Debug 构型默认请求 validation，需注入 layer 搜索路径
    foreach(_cons test_rhi_backend_consistency_auto test_rhi_backend_consistency_vulkan)
        set_tests_properties(${_cons} PROPERTIES
            ENVIRONMENT "DSWY_RHI_VK_VALIDATION=1;VK_LAYER_PATH=${_RHI_VK_LAYER_PATH}")
    endforeach()
    unset(_cons)
endif()

# ------------------------------------------------------------------------------
# 符号面补链（RHI 显式注册改造，2026-10；T3 增 Vulkan 后端）
# ------------------------------------------------------------------------------
# 全局存在性宏（DSWY_RHI_HAS_OPENGL / DSWY_RHI_HAS_DX12 / DSWY_RHI_HAS_VULKAN，
# 顶层 CMake 定义）下，
# 凡触达 backend_registry::instance() / context_factory::create 的 TU 会引用
# 「本构建全部已构建后端」的 register_backend 符号——符号声明在头、实现随后端库、
# 最终 exe 解析（拓扑见 rhi/backend_registry.h 顶部注释）。
# 单后端目标（如 test_rhi_dx12 只链 dx12）与纯 rhi 目标因此需补链缺失后端；
# 未触达 instance() 的目标链上也不会拉入任何后端 obj（静态库按符号惰性拉入，零成本）。
# 既有 DX12/GL 门禁与补链逻辑保持不动，vk 仅新增（T3）。
# 目标名单直接复用上方按条件收集的 _RHI_ALL_TEST_TARGETS（单一事实来源）：
# 原硬写名单里的 3 个已摘除目标（纯 print 冒烟 ×2 + 未注册 CTest 的 HLSL 辅助
# 程序）已按 STANDARDS §4.2/§4.6 于 2026-12-01 移除，详见方案 §7.6；
# target 存在性仍由 if(TARGET ...) 兜底。
foreach(_t ${_RHI_ALL_TEST_TARGETS})
    if(TARGET ${_t})
        if(TARGET dswy_rhi_opengl)
            target_link_libraries(${_t} PRIVATE dswy_rhi_opengl)
        endif()
        if(WIN32 AND TARGET dswy_rhi_dx12)
            target_link_libraries(${_t} PRIVATE dswy_rhi_dx12)
        endif()
        if(TARGET dswy_rhi_vulkan)
            target_link_libraries(${_t} PRIVATE dswy_rhi_vulkan)
        endif()
    endif()
endforeach()

# ------------------------------------------------------------------------------
# test_rhi 聚合目标（STANDARDS §4.6）
# ------------------------------------------------------------------------------
# 一键编译本目录全部测试，对应 STANDARDS §4.6 的「库代码改动后回归构建受影响的
# test_<主分支>」；前缀沿用 test_（先例 tests/ai/CMakeLists.txt 的 test_ai）。
# 新增目标必须同步追加到本文件上方的 _RHI_ALL_TEST_TARGETS 收集列表，否则聚合
# 目标漏构建该测试。
#
# R2 接入点：R2 新增 test_rhi_debug_layer 已在文件上方（符号面补链段之前）
# 同步追加到 _RHI_ALL_TEST_TARGETS，聚合目标 test_rhi 会一并构建它。
list(LENGTH _RHI_ALL_TEST_TARGETS _RHI_ALL_TEST_TARGETS_LEN)
if(_RHI_ALL_TEST_TARGETS_LEN EQUAL 0)
    message(WARNING "tests/rhi: _RHI_ALL_TEST_TARGETS 为空，聚合目标 test_rhi 未创建（本目录未创建任何测试目标，检查上方条件段与配置）")
else()
    add_custom_target(test_rhi DEPENDS ${_RHI_ALL_TEST_TARGETS})
    message(STATUS "tests/rhi: 聚合目标 test_rhi 覆盖 ${_RHI_ALL_TEST_TARGETS_LEN} 个测试目标")
endif()
unset(_RHI_ALL_TEST_TARGETS_LEN)
# 注意：_RHI_ALL_TEST_TARGETS 不在此 unset——聚合目标与补链 foreach 已消费完，
# 但保留变量便于配置期 message 排查（无副作用，子目录作用域，不污染父作用域）。
unset(_t)
