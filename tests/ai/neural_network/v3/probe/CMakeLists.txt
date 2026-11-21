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
