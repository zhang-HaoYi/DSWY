# ==============================================================================
# 设备子模块 CMake 配置（runtime/device：设备能力检测 + 性能监视预留接口）
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DSWYDebugConfig.cmake")

set(DSWY_DEVICE_SOURCES
    cpu_info.cpp
    cpu_topology.cpp
    dxgi_gpu_probe.cpp
    gpu_discovery.cpp
    gpu_info.cpp
    nvidia_smi_probe.cpp
    memory_info.cpp
    performance_monitor.cpp
    device.cpp
)

# DXGI 进程内枚举后端：仅 Windows 链接系统 dxgi.lib；非 Windows 不引入该依赖。
if(WIN32)
    set(DSWY_DEVICE_DXGI_LINK TRUE)
else()
    set(DSWY_DEVICE_DXGI_LINK FALSE)
endif()

mylib_add_library(
    NAME runtime_device
    SOURCES ${DSWY_DEVICE_SOURCES}
    HEADERS
        ${CMAKE_SOURCE_DIR}/include/runtime/device/device.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/device/cpu_info.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/device/cpu_topology.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/device/dxgi_gpu_probe.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/device/gpu_discovery.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/device/gpu_info.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/device/nvidia_smi_probe.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/device/memory_info.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/device/performance_monitor.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/device/types.hpp
    # T4 静态清单复用 T1 的 hwinfo 可信字段封装层（非 Windows 不引入外部依赖）
    DEPENDS communication runtime_hwinfo
)

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（其他模块仍可引用 MYLIB_DEVICE_SOURCES / mylib_runtime_device）
# ------------------------------------------------------------------------------
set(MYLIB_DEVICE_SOURCES "${DSWY_DEVICE_SOURCES}")
set(MYLIB_DEVICE_DXGI_LINK "${DSWY_DEVICE_DXGI_LINK}")
add_library(dswy_runtime_device ALIAS mylib_runtime_device)

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 目标名）
# ------------------------------------------------------------------------------
# 根 CMakeLists.txt 在 WIN32 下包装了 target_link_libraries，不支持 ALIAS 名；
# 此处由 dswy_runtime_device 解析真实目标名后再链接。
if(DSWY_DEVICE_DXGI_LINK)
    get_target_property(_DSWY_DEVICE_REAL_TARGET dswy_runtime_device ALIASED_TARGET)
    target_link_libraries(${_DSWY_DEVICE_REAL_TARGET} PUBLIC dxgi)
endif()
