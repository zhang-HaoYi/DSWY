# ==============================================================================
# DSWY 测试目录
# 按功能模块分目录组织测试程序，使用 debug::test 框架统一运行
#
# 目录结构：
#   tests/
#   ├── ai/            # AI 网络/GPU/卷积/YOLOv8/训练/DAG/模型保存测试
#   ├── message/       # 消息系统测试
#   ├── runtime/       # 运行时/线程池/内存池测试
#   ├── network/       # 网络库测试
#   ├── communication/ # 通信模块测试（adb/python/ffmpeg/docker 等）
#   ├── parser/        # 解析器测试
#   ├── ui/            # UI 模块测试
#   ├── rhi/           # RHI 渲染后端/WebUI 测试
#   ├── cv/            # 计算机视觉测试
#   ├── mycloud/       # my-cloud 私有云系统测试
#   ├── ling_shu/      # 灵枢（examples/灵枢）config 读写测试
#   ├── core/          # 基础模块测试（config/argparse/id/file）
#   ├── misc/          # 独立测试
#   └── (输出至 build/tests/<构建类型>/<模块名>/)
#
# 编译方式：
#   # 一键编译 AI 模块全部测试
#   cmake --build build --target test_ai
#   # 按测试名称选择性编译单个测试
#   cmake --build build --target test_yolov8
# ==============================================================================

# ------------------------------------------------------------------------------
# 依赖预查找（部分测试目标需要外部依赖才启用）
# ------------------------------------------------------------------------------
find_package(httplib QUIET)
find_package(nlohmann_json QUIET)
find_package(OpenCV QUIET)
find_package(OpenGL QUIET)
find_package(glfw3 QUIET)
find_package(SDL2 QUIET)

# ------------------------------------------------------------------------------
# 便捷函数：创建链接 dswy_debug_test 的可执行测试并注册到 CTest
# ------------------------------------------------------------------------------
function(debug_add_test TARGET_NAME)
    add_executable(${TARGET_NAME} ${ARGN})
    target_link_libraries(${TARGET_NAME} PRIVATE dswy_debug_test)
    add_test(NAME ${TARGET_NAME} COMMAND ${TARGET_NAME})
endfunction()

# ------------------------------------------------------------------------------
# 通用辅助：为简单模块测试创建目标并注册 CTest
# 源文件约定：${TARGET_NAME}.cpp 位于调用方所在子目录
# 规范名 dswy_add_simple_test；mylib_add_simple_test 在别名区保留转发。
# ------------------------------------------------------------------------------
function(dswy_add_simple_test TARGET_NAME)
    dswy_add_executable(
        NAME ${TARGET_NAME}
        SOURCES ${TARGET_NAME}.cpp
        DEPENDS ${ARGN}
    )
    add_test(NAME ${TARGET_NAME} COMMAND ${TARGET_NAME})
endfunction()

# 变量别名向后兼容区（mylib_add_simple_test 旧函数名转发到 dswy_add_simple_test）
function(mylib_add_simple_test TARGET_NAME)
    dswy_add_simple_test(${TARGET_NAME} ${ARGN})
endfunction()

# ------------------------------------------------------------------------------
# my-cloud 私有云系统测试公共配置（源文件位于 examples/my-cloud/src）
# ------------------------------------------------------------------------------
set(MYCLOUD_DIR "${CMAKE_SOURCE_DIR}/examples/my-cloud")
set(MYCLOUD_INCLUDE_DIRS
    ${MYCLOUD_DIR}/include
    ${MYCLOUD_DIR}/src
)
set(MYCLOUD_CLIENT_UI_SRC
    ${MYCLOUD_DIR}/src/client/ui/main_window.cpp
    ${MYCLOUD_DIR}/src/client/ui/file_list_widget.cpp
)
set(MYCLOUD_CLIENT_NETWORK_SRC
    ${MYCLOUD_DIR}/src/client/network/api_client.cpp
)
set(MYCLOUD_SERVER_API_SRC
    ${MYCLOUD_DIR}/src/server/api/api_server.cpp
)
set(MYCLOUD_SERVER_STORAGE_SRC
    ${MYCLOUD_DIR}/src/server/storage/storage_manager.cpp
)
set(MYCLOUD_SERVER_DATABASE_SRC
    ${MYCLOUD_DIR}/src/server/database/database.cpp
)

# my-cloud 通用 UI 后端链接辅助
function(_mycloud_link_ui_backend TARGET_NAME)
    if(SDL2_FOUND OR TARGET SDL2::SDL2)
        target_link_libraries(${TARGET_NAME} PRIVATE
            $<LINK_LIBRARY:WHOLE_ARCHIVE,dswy_ui_sdl2>
        )
        target_compile_definitions(${TARGET_NAME} PRIVATE MYLIB_UI_SDL2_ENABLED)
    elseif(TARGET dswy_ui_rhi)
        target_link_libraries(${TARGET_NAME} PRIVATE
            $<LINK_LIBRARY:WHOLE_ARCHIVE,dswy_ui_rhi>
        )
        target_compile_definitions(${TARGET_NAME} PRIVATE MYLIB_UI_RHI_ENABLED)
    endif()
endfunction()

# ------------------------------------------------------------------------------
# 灵枢系统测试公共配置（源文件位于 examples/灵枢/src）
# ------------------------------------------------------------------------------
set(LINGSHU_DIR "${CMAKE_SOURCE_DIR}/examples/灵枢")
set(LINGSHU_INCLUDE_DIRS ${LINGSHU_DIR}/src)
set(LINGSHU_CONFIG_SRC
    ${LINGSHU_DIR}/src/config/lingshu_config.cpp
)
set(LINGSHU_MODEL_SCOPE_SRC
    ${LINGSHU_DIR}/src/model_scope/sha256.cpp
    ${LINGSHU_DIR}/src/model_scope/http_fetch.cpp
    ${LINGSHU_DIR}/src/model_scope/model_scope_client.cpp
)
set(LINGSHU_INVENTORY_SRC
    ${LINGSHU_DIR}/src/commands/model_inventory.cpp
    ${LINGSHU_DIR}/src/commands/model_cache.cpp
)
set(LINGSHU_REPLY_FORMAT_SRC
    ${LINGSHU_DIR}/src/roles/reply_format.cpp
)
set(LINGSHU_RUNTIME_PARAMS_SRC
    ${LINGSHU_DIR}/src/commands/runtime_params.cpp
    ${LINGSHU_DIR}/src/config/lingshu_config.cpp
    ${LINGSHU_DIR}/src/config/model_config.cpp
    ${LINGSHU_DIR}/src/commands/model_inventory.cpp
    ${LINGSHU_DIR}/src/commands/model_cache.cpp
)
set(LINGSHU_LLAMA_REPO_SRC
    ${LINGSHU_DIR}/src/llama_repo/llama_repo_client.cpp
)
set(LINGSHU_FRONTEND_SRC
    ${LINGSHU_DIR}/src/roles/frontend_protocol.cpp
    ${LINGSHU_DIR}/src/cli/cli_parser.cpp
)
set(LINGSHU_SEARCH_CACHE_SRC
    ${LINGSHU_DIR}/src/commands/search_cache.cpp
)
set(LINGSHU_REGISTRY_SRC
    ${LINGSHU_DIR}/src/registry/run_registry.cpp
)
set(LINGSHU_RESOURCE_GATE_SRC
    ${LINGSHU_DIR}/src/resource/resource_gate.cpp
    ${LINGSHU_RUNTIME_PARAMS_SRC}
)
# T7：--run 启动计划（run_plan.cpp 复用模型清单与魔搭目录口径，
# 故必须带上 model_inventory/model_cache 与 model_scope 的 model_dir_name）
set(LINGSHU_RUN_PLAN_SRC
    ${LINGSHU_DIR}/src/commands/run_plan.cpp
    ${LINGSHU_DIR}/src/commands/model_inventory.cpp
    ${LINGSHU_DIR}/src/commands/model_cache.cpp
    ${LINGSHU_DIR}/src/model_scope/sha256.cpp
    ${LINGSHU_DIR}/src/model_scope/http_fetch.cpp
    ${LINGSHU_DIR}/src/model_scope/model_scope_client.cpp
)
# T8：模型目录口径唯一实现（--run / /api/resource/query / 业务命令三处共用）
set(LINGSHU_MODEL_RESOLVE_SRC
    ${LINGSHU_DIR}/src/commands/model_resolve.cpp
)
list(APPEND LINGSHU_RUN_PLAN_SRC ${LINGSHU_MODEL_RESOLVE_SRC})
# T6：/api/resource/* 端点实现与依赖（合并追加，不改 T4/T5 既有登记）
set(LINGSHU_RESOURCE_API_SRC
    ${LINGSHU_DIR}/src/resource/resource_api.cpp
    ${LINGSHU_DIR}/src/server/ctl_file.cpp
    ${LINGSHU_RESOURCE_GATE_SRC}
    ${LINGSHU_REGISTRY_SRC}
    ${LINGSHU_MODEL_SCOPE_SRC}
    ${LINGSHU_MODEL_RESOLVE_SRC}
)

# ------------------------------------------------------------------------------
# T3 Vulkan 符号面补链（目录级，覆盖 tests/ 全部子目录目标）
# ------------------------------------------------------------------------------
# 全局存在性宏 MYLIB_RHI_HAS_VULKAN 下，凡触达 force_register_all() /
# ensure_backends_registered() / backend_registry::instance() /
# context_factory::create 的 TU 都会引用 rhi::vulkan::register_backend
# （符号声明在 include/rhi/backend_registry.h、实现随 dswy_rhi_vulkan、
# 最终 exe 解析）⇒ 该 exe 须链接本构建全部已构建后端，否则 LNK2001。
# tests/rhi 内部另有逐目标 foreach 补链（dx12/opengl/vulkan，见其 CMakeLists
# 末段）；此处以目录级 link_libraries 一次性兜底 tests/ 其余子目录——语义等价
# 于对每个目标逐条补链（静态库未触达的符号不会拉入任何 obj，零运行时开销）。
if(TARGET dswy_rhi_vulkan)
    link_libraries(dswy_rhi_vulkan)
endif()

# ------------------------------------------------------------------------------
# T6 ASAN 自拉起管道（C10）：启用态以 WHOLE_ARCHIVE 挂入独立目标
# dswy_debug_test_asan，令其静态初始化注册父实例拉起钩子；测试 main 零修改。
# 关闭态该目标不存在，链接集与现状一致。
# ------------------------------------------------------------------------------
if(TARGET dswy_debug_test_asan)
    link_libraries($<LINK_LIBRARY:WHOLE_ARCHIVE,dswy_debug_test_asan>)
endif()

# ------------------------------------------------------------------------------
# 按功能模块引入各测试子目录
# ------------------------------------------------------------------------------
add_subdirectory(ai)
add_subdirectory(message)
add_subdirectory(runtime)
add_subdirectory(network)
add_subdirectory(communication)
add_subdirectory(parser)
add_subdirectory(dataset_annotator)
add_subdirectory(ui)
add_subdirectory(rhi)
add_subdirectory(cv)
add_subdirectory(mycloud)
add_subdirectory(ling_shu)
add_subdirectory(core)
add_subdirectory(id)
add_subdirectory(file)
add_subdirectory(audio)
add_subdirectory(config)
add_subdirectory(mylib)   # mylib 基础结果类型测试（tests/mylib/，聚合目标 test_mylib）
add_subdirectory(misc)
add_subdirectory(debug)   # debug 分支测试（tests/debug/，聚合目标 test_debug）
add_subdirectory(engine)

# ------------------------------------------------------------------------------
# 手动探针（不注册 CTest）
# ------------------------------------------------------------------------------
# 真机验证工具：逐项实测 docs/开发手册/cv/camera/realsense_camera.md §8 待确认表，
# 供手册写回使用。探针是一次性验证工具，不是单元/基准测试，不注册 add_test，
# 直接运行：build/tests/<配置>/cv/realsense_probe.exe [--quick] [--display]
# 与 cv/ 测试同目录输出（探针源码放 tests/manual/，运行产物与既有 cv 测试并列，
# 便于真机联调时在同一路径取用）。
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/cv")
dswy_add_executable(
    NAME realsense_probe
    SOURCES manual/realsense_probe.cpp
    DEPENDS CV debug_test
)
