# ==============================================================================
# 游戏引擎基建测试（engine/core）
#   r1：坐标层 test_coordinate（header-only + glm）
#   r2：上下文宿主层 test_context_host（宿主功能）+ test_context_spike（实测探针）
# 可执行程序统一输出至 build/tests/<构建类型>/engine
# ==============================================================================

# ------------------------------------------------------------------------------
# 统一输出至 build/tests/<构建类型>/engine
# ------------------------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/engine")

# ------------------------------------------------------------------------------
# r1 坐标层测试（glm：坐标层唯一第三方依赖，vcpkg 提供 CMake 包）
# 仅头文件层，不建 mylib_engine 库 target；测试目标显式链接 glm 以获得其
# include 路径。缺失时仅告警并跳过该用例（r2 目标不受 glm 门禁影响）。
# ------------------------------------------------------------------------------
find_package(glm CONFIG QUIET)
if(TARGET glm::glm)
    mylib_add_executable(
        NAME test_coordinate
        SOURCES test_coordinate.cpp
        DEPENDS debug_test
    )
    target_link_libraries(test_coordinate PRIVATE glm::glm)
    add_test(NAME test_coordinate COMMAND test_coordinate)
else()
    message(WARNING
        "glm 未找到（find_package(glm CONFIG) 未找到 glm::glm），"
        "engine 坐标测试被跳过：tests/engine 不配置 test_coordinate 目标。")
endif()

# ------------------------------------------------------------------------------
# r2 上下文宿主探针（spike）：GL share group / 线程独占 + DX12 双 device vs
# 单 device 双交换链，原始 API 直测驱动实况（不触 rhi 工厂，无需后端补链）
# ------------------------------------------------------------------------------
if(glfw3_FOUND OR WIN32)
    mylib_add_executable(
        NAME test_context_spike
        SOURCES test_context_spike.cpp
        DEPENDS debug_test
    )
    # GL 探针启用条件 = 三方齐备（GLFW + OpenGL + GLEW），与代码内
    # defined(USE_GLFW) && defined(MYLIB_RHI_HAS_OPENGL) 门禁逐字对应：
    # 只有此时才定义 USE_GLFW 并补 GLEW/GL 链接，避免头/库口径分裂。
    if(glfw3_FOUND AND OpenGL_FOUND AND GLEW_FOUND)
        target_link_libraries(test_context_spike PRIVATE glfw GLEW::GLEW OpenGL::GL)
        target_compile_definitions(test_context_spike PRIVATE USE_GLFW)
    endif()
    if(WIN32)
        target_link_libraries(test_context_spike PRIVATE d3d12 dxgi dxguid)
    endif()
    add_test(NAME test_context_spike COMMAND test_context_spike)
endif()

# ------------------------------------------------------------------------------
# r2 上下文宿主功能测试：归并 / 引用计数 / 多线程提交 / 回滚 / GL 线程纪律
# 触达 context_factory::create ⇒ 按符号面补链口径链接本构建全部已构建后端
# （与 tests/rhi 的 fallback 补链同款）。
# ------------------------------------------------------------------------------
set(_ENGINE_HOST_DEPS engine rhi debug_test message)
if(TARGET mylib_rhi_opengl)
    list(APPEND _ENGINE_HOST_DEPS rhi_opengl)
endif()
if(WIN32 AND TARGET mylib_rhi_dx12)
    list(APPEND _ENGINE_HOST_DEPS rhi_dx12)
endif()
mylib_add_executable(
    NAME test_context_host
    SOURCES test_context_host.cpp
    DEPENDS ${_ENGINE_HOST_DEPS}
)
unset(_ENGINE_HOST_DEPS)
# USE_GLFW 口径须与 mylib_engine 逐字一致（目标存在 + glfw3 找到），
# 否则同一 gl_context 头在两侧 TU 的分支口径分裂。
if(TARGET mylib_rhi_opengl AND glfw3_FOUND)
    target_compile_definitions(test_context_host PRIVATE USE_GLFW)
endif()
add_test(NAME test_context_host COMMAND test_context_host)

# ------------------------------------------------------------------------------
# r3 ui 画布承接通路：canvas 模式 A 承接「变色渐变三角形」（GL 真验证 + DX12
# 预存失败仅链路级）。链接配方对齐 tests/ui（rhi_ui_context 翻译单元引用
# OpenGL/GLEW，ui_rhi 中为 PRIVATE 链接需在此补链）与 examples/大庚剑阵
# （WHOLE_ARCHIVE ui 后端保静态注册器 + SDL2 兼容式 image/ttf）。
# 本测试 TU 不含 SDL/GL/UI 头（桥接头 PIMPL）⇒ 普通 main，不链 SDL2main；
# 亦不定义 USE_GLFW（TU 不含 gl_context.h，无口径分裂面）。
# ------------------------------------------------------------------------------
if(TARGET SDL2::SDL2 AND TARGET mylib_ui_rhi AND TARGET mylib_ui_sdl2 AND
   TARGET mylib_ui_core AND OpenGL_FOUND AND GLEW_FOUND)
    set(_ENGINE_BRIDGE_DEPS engine rhi debug_test message ui_core)
    if(TARGET mylib_rhi_opengl)
        list(APPEND _ENGINE_BRIDGE_DEPS rhi_opengl)
    endif()
    if(WIN32 AND TARGET mylib_rhi_dx12)
        list(APPEND _ENGINE_BRIDGE_DEPS rhi_dx12)
    endif()
    mylib_add_executable(
        NAME test_ui_canvas_bridge
        SOURCES test_ui_canvas_bridge.cpp
        DEPENDS ${_ENGINE_BRIDGE_DEPS}
    )
    unset(_ENGINE_BRIDGE_DEPS)
    # ui 后端整库链接（静态注册器不被剥除）+ rhi_ui_context 引用的 OpenGL/GLEW
    # 补链 + SDL2 图像/字体（目标存在才链，兼容式同 tests/ui）
    target_link_libraries(test_ui_canvas_bridge PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_sdl2>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_rhi>
        SDL2::SDL2
        OpenGL::GL
        GLEW::GLEW
        # SDL2_image / SDL2_ttf 目标名口径同 tests/ui（vcpkg 静态库 -static 后缀回退）
        $<IF:$<TARGET_EXISTS:SDL2_image::SDL2_image>,SDL2_image::SDL2_image,$<IF:$<TARGET_EXISTS:SDL2_image::SDL2_image-static>,SDL2_image::SDL2_image-static,>>
        $<IF:$<TARGET_EXISTS:SDL2_ttf::SDL2_ttf>,SDL2_ttf::SDL2_ttf,$<IF:$<TARGET_EXISTS:SDL2_ttf::SDL2_ttf-static>,SDL2_ttf::SDL2_ttf-static,>>
    )
    if(WIN32)
        target_link_libraries(test_ui_canvas_bridge PRIVATE d3d12 dxgi dxguid)
    endif()
    # 截图产物统一落 build/tests/engine/ui_canvas_bridge_shots/（相对 cwd=build）
    add_test(NAME test_ui_canvas_bridge COMMAND test_ui_canvas_bridge
             WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
else()
    message(WARNING
        "SDL2/ui 后端目标或 OpenGL/GLEW 未齐备，"
        "engine r3 ui 画布承接测试（test_ui_canvas_bridge）被跳过。")
endif()
