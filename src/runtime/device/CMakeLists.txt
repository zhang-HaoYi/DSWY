# 设备子模块 CMake 配置（runtime/device：设备能力检测 + 性能监视预留接口）

set(MYLIB_DEVICE_SOURCES
    cpu_info.cpp
    cpu_topology.cpp
    gpu_discovery.cpp
    gpu_info.cpp
    nvidia_smi_probe.cpp
    memory_info.cpp
    performance_monitor.cpp
    device.cpp
)

mylib_add_library(
    NAME runtime_device
    SOURCES ${MYLIB_DEVICE_SOURCES}
    HEADERS
        ${CMAKE_SOURCE_DIR}/include/runtime/device/device.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/device/cpu_info.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/device/cpu_topology.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/device/gpu_discovery.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/device/gpu_info.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/device/nvidia_smi_probe.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/device/memory_info.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/device/performance_monitor.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/device/types.hpp
    DEPENDS communication
)