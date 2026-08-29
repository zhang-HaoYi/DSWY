// device.hpp - 设备能力检测统一入口
//
// 汇集 CPU 探测、GPU 可插拔探测与整机信息查询，
// 供上层一次性获取设备能力画像。跨平台。

#pragma once

#include "runtime/device/cpu_info.hpp"
#include "runtime/device/gpu_info.hpp"
#include "runtime/device/performance_monitor.hpp"
#include "runtime/device/types.hpp"

namespace runtime::device {

// 产出一份完整的设备信息（CPU + GPU 列表 + OS 概况）
device_info query_device();

// 获取缓存后的设备信息（首次调用时采集并缓存，线程安全）
const device_info& cached_device();

}  // namespace runtime::device