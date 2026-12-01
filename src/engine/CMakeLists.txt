# ==============================================================================
# 游戏引擎基建模块构建配置（engine/core；r1 坐标层为 header-only，r2 起建库）
# r2 上下文宿主层：物理上下文池 + rhi 工厂透明接入提供器（context_host.cpp）
# r3 ui 画布承接层：canvas 模式 A 承接渐变三角形（ui_canvas_bridge.cpp）
# r4 runtime 接线：引擎子系统注册表 + 主循环脚手架（engine_registry/engine_loop）
# r5 ECS 全阶段：实体/存储/视图/系统调度/世界门面（ecs/storage.cpp、
#      ecs/view.cpp、ecs/system.cpp、ecs/world.cpp；头源分离——模板薄封装在
#      include/engine/ecs/，非模板核心落 .cpp，纯 CPU 无门禁）
# asset/model 模型层：engine 自研 glTF/GLB/OBJ/PMX/STL 解析 + 懒加载共享缓存分发器
#      （asset/model/*.cpp 七个 TU；模型层零 rhi 依赖 D11；DEPENDS 按 D12 追加 parser）
# ==============================================================================

# SDL2 仅作为桥接层（r3）的编译期头依赖（include 路径注入，不进链接接口）：
# 链接面全部由 test_ui_canvas_bridge 目标携带，避免 LINK_ONLY 把 SDL 拖进
# coordinate/spike/host 等其它 engine 消费者。缺失时 r3 源不编入（告警降级）。
find_package(SDL2 QUIET)
set(_ENGINE_SOURCES context_host.cpp engine_registry.cpp engine_loop.cpp
                     ecs/storage.cpp ecs/system.cpp ecs/view.cpp ecs/world.cpp
                     asset/model/model_format.cpp asset/model/model.cpp
                     asset/model/gltf_model.cpp asset/model/obj_model.cpp
                     asset/model/pmx_model.cpp asset/model/pmx_texture.cpp
                     asset/model/stl_model.cpp
                     asset/model/model_dispatcher.cpp)
if(TARGET SDL2::SDL2)
    list(APPEND _ENGINE_SOURCES ui_canvas_bridge.cpp)
else()
    message(WARNING
        "SDL2 未找到（find_package(SDL2) 未找到 SDL2::SDL2），"
        "engine r3 桥接层（ui_canvas_bridge.cpp）不编入 mylib_engine。")
endif()

# 引擎核心库：r1 仅头文件层未建 target；r2 宿主带物理池状态与宿主上下文类，
# 收敛为静态库 mylib_engine（暴露头仍为 include/engine/core/context_host.h）。
# r4 起新增 runtime（线程池/内存令牌/注册表实现）为直接依赖。
# asset/model 模型层起 +parser（D12：glTF 的 JSON 走自研 parser::json::json_value；
# 用户授权豁免「DEPENDS 不变」，仅此一项）。
mylib_add_library(
    NAME engine
    SOURCES ${_ENGINE_SOURCES}
    DEPENDS rhi message runtime parser
)
unset(_ENGINE_SOURCES)

# SDL2 头路径（编译期 PRIVATE 注入；target 创建后挂载，不链接、不传播）
if(TARGET SDL2::SDL2)
    get_target_property(_ENGINE_SDL2_INCLUDE SDL2::SDL2 INTERFACE_INCLUDE_DIRECTORIES)
    if(_ENGINE_SDL2_INCLUDE)
        target_include_directories(mylib_engine PRIVATE ${_ENGINE_SDL2_INCLUDE})
    endif()
    unset(_ENGINE_SDL2_INCLUDE)
    # r4 桥接条目门禁宏：注册表 engine_registry.cpp 与消费方测试按同一宏
    # 判定 engine.ui_canvas_bridge 条目是否登记（与源编入条件逐字一致，
    # PUBLIC 仅传播宏本身，SDL 链接面仍归测试目标携带）。
    target_compile_definitions(mylib_engine PUBLIC MYLIB_ENGINE_HAS_UI_BRIDGE=1)
endif()

# ── 后端补链与 USE_GLFW（与 tests/rhi 同款口径）──────────────────────────────
# 1) 触达 backend_registry::instance() 的 TU 在全局存在性宏下引用「本构建全部
#    已构建后端」的 register_backend 符号 ⇒ 逐个补链已存在的后端目标。
# 2) USE_GLFW 是 mylib_rhi_opengl 的 PRIVATE 定义不传递；本目标编译 gl 隐藏
#    共享窗口分支须自行定义，且条件须与其一致（目标存在 + glfw3 找到），
#    否则宿主 GL 分支与 rhi_opengl 的 gl_context 实现口径分裂。
if(TARGET mylib_rhi_opengl)
    target_link_libraries(mylib_engine PRIVATE mylib_rhi_opengl)
    find_package(glfw3 QUIET)
    if(glfw3_FOUND)
        target_compile_definitions(mylib_engine PRIVATE USE_GLFW)
    endif()
endif()
if(WIN32 AND TARGET mylib_rhi_dx12)
    target_link_libraries(mylib_engine PRIVATE mylib_rhi_dx12)
endif()
