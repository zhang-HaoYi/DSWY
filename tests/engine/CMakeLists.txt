# ==============================================================================
# 游戏引擎基建测试（engine/core）
#   r1：坐标层 test_coordinate（header-only + glm）
#   r2：上下文宿主层 test_context_host（宿主功能）+ test_context_spike（实测探针）
#   r4：runtime 接线 test_engine_runtime（注册表条目 + 引擎主循环）
#   r5：ECS 全阶段 test_ecs（实体/存储/视图/系统调度/注册表条目，8 金标，纯 CPU 无门禁）
#   r6：模型层 T6 test_model_dispatcher（分发器 13 基线 + pmx 增补 4 例，纯 CPU 无门禁）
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
# T3 相机初始水平 / 操作模式 / 地面与 90° 上限测试
#   test_orbit_camera：engine/core/orbit_camera.h 通用语义 + 可选地面约束
#   test_camera_input：examples/Robot Control 的 camera_pose / camera_input
# 两者均为 header-only（glm + debug::test + ui_event），无需 GL / 窗口后端；
# 测试目标 include examples/Robot Control/src 以复用示例真实初值口径。
# ------------------------------------------------------------------------------
if(TARGET glm::glm)
    foreach(_t3_cam_test test_orbit_camera test_camera_input)
        mylib_add_executable(
            NAME ${_t3_cam_test}
            SOURCES ${_t3_cam_test}.cpp
            DEPENDS debug_test
        )
        target_link_libraries(${_t3_cam_test} PRIVATE glm::glm)
        target_include_directories(${_t3_cam_test} PRIVATE
            "${CMAKE_SOURCE_DIR}/examples/Robot Control/src")
        add_test(NAME ${_t3_cam_test} COMMAND ${_t3_cam_test})
    endforeach()
    unset(_t3_cam_test)
else()
    message(WARNING
        "glm 未找到，T3 相机初值 / 输入模式测试被跳过："
        "tests/engine 不配置 test_orbit_camera / test_camera_input 目标。")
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

# ------------------------------------------------------------------------------
# r4 runtime 接线：引擎子系统注册表条目（TypeRegistry）+ 引擎主循环脚手架
# （线程池更新任务 / 异步资源加载 / 内存令牌记账）。纯 CPU 路径（注册表、
# 线程池、MemoryToken），宿主激活仅装 rhi 提供器钩子，不触 GPU/GL 窗口；
# 渲染管线条目创建 uiCanvasBridge 默认实例（PIMPL，未 create 不开窗口）。
# 补链口径：触达 contextHost::activate/计数（backend_registry 符号面）按
# test_context_host 先例补链已构建后端；触达 ui_canvas_bridge.o（引擎注册表
# 条目）按 test_ui_canvas_bridge 先例携带 ui/SDL/GL 链接面。
# 本 TU 不含 gl_context.h ⇒ 不定义 USE_GLFW（同 bridge 口径，无分裂面）。
#
# 【P2-2 修复】目标创建条件与测试自身补链条件对齐（择「条件不足不建目标」）：
# mylib_engine 侧桥接门禁（MYLIB_ENGINE_HAS_UI_BRIDGE）=仅 SDL2::SDL2，一旦
# 桥接源编入，engine_registry.o 即引用 uiCanvasBridge 符号 ⇒ 本测试必须携带
# 完整 ui/SDL/GL 链接面；SDL2 有而 ui 后端/OpenGL/GLEW 不齐的构型下无法补链，
# 若仍创建目标必然链接失败——故参照 r3 bridge 的 else WARNING 模式，条件
# 不足时整体跳过本目标（含 add_test），使「建目标」与「补链」两条件自洽。
# ------------------------------------------------------------------------------
set(_ENGINE_RT_CAN_BUILD TRUE)
if(TARGET SDL2::SDL2)
    # 补链条件（与下方 target_link_libraries 的 if 逐字同源）：四项齐备才算完整
    set(_ENGINE_RT_FULL_UI FALSE)
    if(TARGET mylib_ui_rhi AND TARGET mylib_ui_sdl2 AND TARGET mylib_ui_core AND
       OpenGL_FOUND AND GLEW_FOUND)
        set(_ENGINE_RT_FULL_UI TRUE)
    endif()
    if(NOT _ENGINE_RT_FULL_UI)
        set(_ENGINE_RT_CAN_BUILD FALSE)
    endif()
    unset(_ENGINE_RT_FULL_UI)
endif()

if(_ENGINE_RT_CAN_BUILD)
    set(_ENGINE_RT_DEPS engine rhi runtime debug_test message)
    if(TARGET mylib_rhi_opengl)
        list(APPEND _ENGINE_RT_DEPS rhi_opengl)
    endif()
    if(WIN32 AND TARGET mylib_rhi_dx12)
        list(APPEND _ENGINE_RT_DEPS rhi_dx12)
    endif()
    if(TARGET SDL2::SDL2 AND TARGET mylib_ui_rhi AND TARGET mylib_ui_sdl2 AND
       TARGET mylib_ui_core AND OpenGL_FOUND AND GLEW_FOUND)
        list(APPEND _ENGINE_RT_DEPS ui_core)
    endif()
    mylib_add_executable(
        NAME test_engine_runtime
        SOURCES test_engine_runtime.cpp
        DEPENDS ${_ENGINE_RT_DEPS}
    )
    unset(_ENGINE_RT_DEPS)
    # 渲染管线条目（MYLIB_ENGINE_HAS_UI_BRIDGE，随 mylib_engine PUBLIC 传播）触达
    # ui_canvas_bridge.o ⇒ 与 test_ui_canvas_bridge 同款携带 ui/SDL/GL 链接面
    # （WHOLE_ARCHIVE 保 ui 静态注册器 + SDL2 图像/字体兼容式目标名）。
    if(TARGET SDL2::SDL2 AND TARGET mylib_ui_rhi AND TARGET mylib_ui_sdl2 AND
       TARGET mylib_ui_core AND OpenGL_FOUND AND GLEW_FOUND)
        target_link_libraries(test_engine_runtime PRIVATE
            $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_sdl2>
            $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_rhi>
            SDL2::SDL2
            OpenGL::GL
            GLEW::GLEW
            $<IF:$<TARGET_EXISTS:SDL2_image::SDL2_image>,SDL2_image::SDL2_image,$<IF:$<TARGET_EXISTS:SDL2_image::SDL2_image-static>,SDL2_image::SDL2_image-static,>>
            $<IF:$<TARGET_EXISTS:SDL2_ttf::SDL2_ttf>,SDL2_ttf::SDL2_ttf,$<IF:$<TARGET_EXISTS:SDL2_ttf::SDL2_ttf-static>,SDL2_ttf::SDL2_ttf-static,>>
        )
        if(WIN32)
            target_link_libraries(test_engine_runtime PRIVATE d3d12 dxgi dxguid)
        endif()
    endif()
    # WORKING_DIRECTORY 按 bridge 先例（相对 cwd=build，自描述汇总行口径一致）
    add_test(NAME test_engine_runtime COMMAND test_engine_runtime
             WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
else()
    message(WARNING
        "SDL2 已找到但 ui 后端目标或 OpenGL/GLEW 未齐备："
        "engine r4 runtime 接线测试（test_engine_runtime）被跳过"
        "（桥接条目符号无法补链，目标创建条件 = 补链条件）。")
endif()
unset(_ENGINE_RT_CAN_BUILD)

# ------------------------------------------------------------------------------
# r5 ECS 全阶段测试（test_ecs）：实体生命周期 / 组件 add-get-remove 迁移 /
# archetype 签名分组 / 组合查询视图 / 规模冒烟 / 系统调度 / loop 打通 /
# 注册表条目，共 8 金标。纯 CPU（实体/桶/行迁移/系统表），无 SDL/GUI/GPU
# 门禁——与 r1–r2 同款无条件配置（区别于 r4 的 _ENGINE_RT_CAN_BUILD 补链门禁）。
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_ecs
    SOURCES test_ecs.cpp
    DEPENDS engine runtime debug_test message
)
add_test(NAME test_ecs COMMAND test_ecs)
# r5.4 链接面注：test_ecs ⑧ 触达 engine_registry.o（engine.ecs_world 登记），
# 而桥接源编入时（MYLIB_ENGINE_HAS_UI_BRIDGE）该对象引用 uiCanvasBridge 符号
# ⇒ 按 test_engine_runtime 先例条件携带 ui/SDL/GL 链接面。测试代码本身仍为
# 纯 CPU、无运行期 GUI/GPU 门禁（区别于 r4 的「条件不足不建目标」）。
if(TARGET SDL2::SDL2 AND TARGET mylib_ui_rhi AND TARGET mylib_ui_sdl2 AND
   TARGET mylib_ui_core AND OpenGL_FOUND AND GLEW_FOUND)
    target_link_libraries(test_ecs PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_sdl2>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_rhi>
        mylib_ui_core
        SDL2::SDL2
        OpenGL::GL
        GLEW::GLEW
        $<IF:$<TARGET_EXISTS:SDL2_image::SDL2_image>,SDL2_image::SDL2_image,$<IF:$<TARGET_EXISTS:SDL2_image::SDL2_image-static>,SDL2_image::SDL2_image-static,>>
        $<IF:$<TARGET_EXISTS:SDL2_ttf::SDL2_ttf>,SDL2_ttf::SDL2_ttf,$<IF:$<TARGET_EXISTS:SDL2_ttf::SDL2_ttf-static>,SDL2_ttf::SDL2_ttf-static,>>
    )
    if(WIN32)
        target_link_libraries(test_ecs PRIVATE d3d12 dxgi dxguid)
    endif()
endif()

# ------------------------------------------------------------------------------
# r7 T7 CV 内参适配头测试（test_depth_backproject_cv）：depth_backproject_cv.h 的
# 双向逐字段转换、往返一致、便捷重载与 engine 重载逐点一致、全 0 内参不产生脏值。
#
# 目录归属：被测头是 engine/core 的（include/engine/core/depth_backproject_cv.h），
# 按 STANDARDS §4.3「层级镜像 include/src」放 tests/engine，不因它需要 CV 头就挪
# 到 tests/cv——测试的归属由被测单元决定，不由链接面决定。
#
# 链接面：本 TU 必须看见 CV::CameraIntrinsics（定义在 CV/camera/camera_base.h）与
# glm，故目标显式链接 mylib_CV（PUBLIC 传递 OpenCV include 路径与 glm 无关部分）
# 并补 glm::glm。C8「engine 对 CV 零依赖」只约束 mylib_engine 库目标本身，不约束
# 测试目标：mylib_engine 的 DEPENDS 与源文件一行不改，本头在库内不被编译。
# 缺 CV 或 glm 时告警跳过（不阻断全仓配置，与 test_coordinate 的 glm 门禁同款）。
# ------------------------------------------------------------------------------
find_package(OpenCV QUIET)
if(TARGET glm::glm AND TARGET mylib_CV AND OpenCV_FOUND)
    mylib_add_executable(
        NAME test_depth_backproject_cv
        SOURCES test_depth_backproject_cv.cpp
        DEPENDS CV debug_test
    )
    target_link_libraries(test_depth_backproject_cv PRIVATE glm::glm)
    add_test(NAME test_depth_backproject_cv COMMAND test_depth_backproject_cv)
else()
    message(WARNING
        "glm 或 OpenCV/mylib_CV 未齐备，engine T7 CV 内参适配头测试被跳过："
        "tests/engine 不配置 test_depth_backproject_cv 目标。")
endif()

# ------------------------------------------------------------------------------
# r6 模型层 T6 验收测试（test_model_dispatcher）：模型分发器 13 条基线用例 +
# 第四轮 pmx 增补（单模型 / 目录组 / 中文路径 UTF-8 / 空目录组）。纯 CPU
# （模型解析 + 缓存分发），无 SDL/GUI/GPU 门禁——与 r1–r2/r5 同款无条件配置。
# 链接口径：触达 modelDispatcher（engine 库内）+ file 模块路径工具（exe 旁
# res 定位），engine 已 PUBLIC 传递 rhi message runtime parser，无需补链后端。
# D15：构建后把 tests/engine/res/ 复制到 exe 旁 res/（与 config/language.h 的
# exe_dir/res 惯例一致）；测试经 <exe_dir>/res/models 定位 fixture，中文目录
# 名随 copy_directory 原样复制。
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_model_dispatcher
    SOURCES test_model_dispatcher.cpp
    DEPENDS engine debug_test message
)
add_test(NAME test_model_dispatcher COMMAND test_model_dispatcher)
# D15 res 复制规则：tests/engine/res → exe 旁 res/（仅追加，贴 tests/ai/tool
# 的 add_custom_command(TARGET ... POST_BUILD copy_directory) 先例）
add_custom_command(TARGET test_model_dispatcher POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/res"
        "$<TARGET_FILE_DIR:test_model_dispatcher>/res"
    COMMENT "复制 tests/engine/res 到测试输出目录（test_model_dispatcher）"
)
