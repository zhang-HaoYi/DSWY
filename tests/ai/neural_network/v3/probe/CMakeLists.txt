# ==============================================================================
# T10.0 探针（只加探针代码与数据，不改生产代码）
#
# 方案：docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md §6 T10.0 / §7。
# 口径：
#   - 独立可执行探针：**不进 ctest**（无 add_test），**不进默认构建**
#     （目标属性 EXCLUDE_FROM_ALL ⇒ 默认构建与 CMakeCache 均不变，无新增 -D/option）；
#   - 链接配方照抄 tests/ai/neural_network/CMakeLists.txt 的 test_op_parity_operators 块
#     （DEPENDS + WHOLE_ARCHIVE opengl + WIN32 dx12 + if(TARGET mylib_rhi_vulkan) +
#      SOURCE_DIR + MSVC /bigobj）；
#   - 定向构建：
#       cmake --build build --config Release --target t10_gpu_probe
# ==============================================================================
mylib_add_executable(
    NAME t10_gpu_probe
    SOURCES t10_gpu_probe.cpp
    DEPENDS ai_neural_network_v3_executor ai_neural_network_v3 ai_neural_network debug_test
)
# 不进默认构建（无 option、不改缓存）：显式 --target t10_gpu_probe 才构建
set_target_properties(t10_gpu_probe PROPERTIES EXCLUDE_FROM_ALL TRUE)

target_link_libraries(t10_gpu_probe PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(t10_gpu_probe PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(t10_gpu_probe PRIVATE mylib_rhi_vulkan)
endif()
target_compile_definitions(t10_gpu_probe PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
if(MSVC)
    # 探针单 TU 含 13 键 IR 构造 + DXGI/D3D12 查询，目标文件较大
    target_compile_options(t10_gpu_probe PRIVATE /bigobj)
endif()

# ==============================================================================
# T10.3 验收探针：V3 单帧 GPU 执行器（office ONNX/JSON × DX12）
#
# 方案 §6 T10.3；不进 ctest、不进默认构建（EXCLUDE_FROM_ALL）。定向：
#   cmake --build build --config Release --target t10_3_gpu_exec
#   build\tests\Release\neural_network\t10_3_gpu_exec.exe
# 链接配方照抄 t10_gpu_probe（DEPENDS + WHOLE_ARCHIVE opengl + WIN32 dx12 +
# if(TARGET mylib_rhi_vulkan) + SOURCE_DIR + MSVC /bigobj）。
# ==============================================================================
mylib_add_executable(
    NAME t10_3_gpu_exec
    SOURCES t10_3_gpu_exec.cpp
    DEPENDS ai_neural_network_v3_executor ai_neural_network_v3_frontend
            ai_neural_network_v3 ai_neural_network debug_test
)
set_target_properties(t10_3_gpu_exec PROPERTIES EXCLUDE_FROM_ALL TRUE)

target_link_libraries(t10_3_gpu_exec PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(t10_3_gpu_exec PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(t10_3_gpu_exec PRIVATE mylib_rhi_vulkan)
endif()
target_compile_definitions(t10_3_gpu_exec PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
if(MSVC)
    target_compile_options(t10_3_gpu_exec PRIVATE /bigobj)
endif()

# ==============================================================================
# T10 阶段 2 取证探针：真实 pose 单帧逐节点墙钟（profile 层）
#
# 方案 docs/compose/plans/2026-11-29-yolov8-pose-原生接入与提速.md §6 T10；
# 口径 §1 C8：只报数不判 FAIL。不进 ctest、不进默认构建（EXCLUDE_FROM_ALL）。定向：
#   cmake --build build --config Release --target t10_pose_prof
#   build\tests\Release\neural_network\t10_pose_prof.exe
#
# 与 t10_gpu_probe / t10_3_gpu_exec 的差别：
#   - 本 target 原先用 COMPILE_DEFS 带 MYLIB_V3_PROFILE=1；T2 起目标级私带已移除
#     （C3：调试开关禁止目标级 COMPILE_DEFS 传播，ODR 混态清零），开态取证改走
#     统一 cmake 入口：先 cmake -S . -B build -DMYLIB_DEBUG_LAYER=ON 配置（全局
#     -DMYLIB_V3_PROFILE=1），再定向构建本探针——探针与其链接的库同值无分叉，
#     同样不改任何生产头；入口关闭时按构型缺省（Debug 开 / Release 关）；
#   - 为了让库侧 V3PROF_* 插桩也真正展开，把 executor.cpp 与 profile_layer.cpp
#     **直接编进本 target**（两个 TU 都不依赖 rhi，已核对），因此 DEPENDS 里
#     **不写 ai_neural_network_v3_executor**（否则 run::Session 符号重复）。
#     好处：不重编 mylib_ai_neural_network_v3_executor 库，不干扰并行会话的构建态。
# ==============================================================================
mylib_add_executable(
    NAME t10_pose_prof
    SOURCES t10_pose_prof.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/v3/run/executor.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/v3/run/profile_layer.cpp
    DEPENDS ai_neural_network_v3_processors ai_neural_network_v3_frontend
            ai_neural_network_v3 ai_neural_network
)
set_target_properties(t10_pose_prof PROPERTIES EXCLUDE_FROM_ALL TRUE)

# 链接侧与 t10_gpu_probe / t10_3_gpu_exec 完全同形（它们也这么写）：ai_neural_network
# 的 compute_context_vram.obj 引 glew* 符号，GLEW::GLEW 是经 mylib_rhi_opengl 的
# PUBLIC 依赖传递进来的。**不是**为了启用 GPU——本探针全程 CPU。
target_link_libraries(t10_pose_prof PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(t10_pose_prof PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(t10_pose_prof PRIVATE mylib_rhi_vulkan)
endif()

target_compile_definitions(t10_pose_prof PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
if(MSVC)
    target_compile_options(t10_pose_prof PRIVATE /bigobj)
endif()

# ==============================================================================
# T16 取证探针：设备发布时机 / 幂等 / 生命周期 / 无设备安全
#
# 不进 ctest、不进默认构建（EXCLUDE_FROM_ALL）；无 option、不改缓存。定向：
#   cmake --build build --config Release --target t16_active_device
#   build\tests\Release\neural_network\t16_active_device.exe
# 链接配方与 t10_gpu_probe 同形（WHOLE_ARCHIVE opengl 仅为其 compute_context_vram
# 的 glew 符号来源；WIN32 加 dx12 以取得真实 DX12 设备）。
# ==============================================================================
mylib_add_executable(
    NAME t16_active_device
    SOURCES t16_active_device.cpp
    DEPENDS ai_neural_network ai_neural_network_v3
)
set_target_properties(t16_active_device PROPERTIES EXCLUDE_FROM_ALL TRUE)

target_link_libraries(t16_active_device PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(t16_active_device PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(t16_active_device PRIVATE mylib_rhi_vulkan)
endif()
if(MSVC)
    target_compile_options(t16_active_device PRIVATE /bigobj)
endif()

# ==============================================================================
# T16 取证探针：GPU 时间轴端到端产出（v3 纯 compute 路径）
#
# 不进 ctest、不进默认构建（EXCLUDE_FROM_ALL）；无 option、不改缓存。定向：
#   cmake --build build --config Release --target t16_timeline
#   build\tests\Release\neural_network\t16_timeline.exe [profile_dir]
#
# 与 bench 同形：直接用 ai_neural_network_v3_executor（其 profile_layer.cpp 与本
# target 共享同一 debug 层开关，来自中立头 ⇒ 不需要把 TU 再编一遍，否则符号重复）。
# ==============================================================================
mylib_add_executable(
    NAME t16_timeline
    SOURCES t16_timeline.cpp
    DEPENDS ai_neural_network_v3_executor ai_neural_network_v3_frontend
            ai_neural_network_v3 ai_neural_network
)
set_target_properties(t16_timeline PROPERTIES EXCLUDE_FROM_ALL TRUE)

target_link_libraries(t16_timeline PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(t16_timeline PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(t16_timeline PRIVATE mylib_rhi_vulkan)
endif()
target_compile_definitions(t16_timeline PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
if(MSVC)
    target_compile_options(t16_timeline PRIVATE /bigobj)
endif()

# ==============================================================================
# T17 取证探针：sample 口径学习率标定（方案 1 的必付代价）
#
# 不进 ctest、不进默认构建（EXCLUDE_FROM_ALL）；无 option、不改缓存。定向：
#   cmake --build build --config Release --target t17_lr_sweep
#   build\tests\Release\neural_network\t17_lr_sweep.exe [annotations.json] [images_dir]
#
# 依赖面与 test_v3_trainer 同形（v3 train 库 + v3 库 + ai_neural_network 的 v1 损失/
# 优化器/调度器/数据集）；不需要 GPU 符号面（纯 CPU 训练）。
# ==============================================================================
mylib_add_executable(
    NAME t17_lr_sweep
    SOURCES t17_lr_sweep.cpp
    DEPENDS ai_neural_network_v3_train ai_neural_network_v3 ai_neural_network
)
set_target_properties(t17_lr_sweep PROPERTIES EXCLUDE_FROM_ALL TRUE)
target_compile_definitions(t17_lr_sweep PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(t17_lr_sweep PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(t17_lr_sweep PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(t17_lr_sweep PRIVATE mylib_rhi_vulkan)
endif()
if(MSVC)
    target_compile_options(t17_lr_sweep PRIVATE /bigobj)
endif()

# ==============================================================================
# T8 调试层采证探针：开态（MYLIB_V3_PROFILE=1，连带 RHI_DEBUG_ENABLE）真实训练
# CPU / DX12 两臂性能产物 + 调试层开销证据（2026-12-16 追加）
#
# 不进 ctest、不进默认构建（EXCLUDE_FROM_ALL）；无 option、不改缓存。定向：
#   cmake --build build --config Release --target train_profile_probe
#   build\tests\Release\neural_network\train_profile_probe.exe
#       --dataset examples/model/res/datasets/123 --out build/profile_evidence/cpu_123
#       --device cpu|dx12 [--batch 1] [--img 640] [--epochs 1] [--seed 42] [--take 1]
#
# 配方照 tests/ai/neural_network/CMakeLists.txt 的 test_v3_train_profile（镜像开态）：
#   T2 起开态由统一 cmake 入口提供（原目标级 COMPILE_DEFS MYLIB_V3_PROFILE=1 已按
#   C3 移除：调试开关禁止目标级私带，ODR 混态清零）——取证前先
#   cmake -S . -B build -DMYLIB_DEBUG_LAYER=ON 配置，全局 -DMYLIB_V3_PROFILE=1
#   同时作用于探针与其链接的生产库（同值无分叉，同样不改公共头）；
#   把 v3/train 的 7 个 TU 与本探针一起编（不链接
#   ai_neural_network_v3_train，否则同名符号重复）；依赖面与 TEST_TRAIN_PROFILE 同形。
# ==============================================================================
mylib_add_executable(
    NAME train_profile_probe
    SOURCES train_profile_probe.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/v3/loss/loss.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/v3/train/train_plan.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/v3/train/train_runner.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/v3/run/train_session.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/v3/train/loss_bridge.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/v3/train/trainer.cpp
            ${CMAKE_SOURCE_DIR}/src/AI/neural_network/v3/train/train_profile.cpp
    DEPENDS ai_neural_network_v3_frontend ai_neural_network_v3 ai_neural_network debug_test
)
set_target_properties(train_profile_probe PROPERTIES EXCLUDE_FROM_ALL TRUE)

target_link_libraries(train_profile_probe PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(train_profile_probe PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(train_profile_probe PRIVATE mylib_rhi_vulkan)
endif()
target_compile_definitions(train_profile_probe PRIVATE
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
if(MSVC)
    target_compile_options(train_profile_probe PRIVATE /bigobj)
endif()
