// device.hpp - 设备能力检测统一入口
//
// 汇集 CPU 探测、GPU 可插拔探测与整机信息查询，
// 供上层一次性获取设备能力画像。跨平台。

#pragma once

#include "../../config.hpp"

#include "runtime/device/cpu_info.hpp"
#include "runtime/device/gpu_info.hpp"
#include "runtime/device/hwinfo_snapshot.hpp"
#include "runtime/device/performance_monitor.hpp"
#include "runtime/device/types.hpp"

namespace runtime::device {

// 产出一份完整的设备信息（CPU + GPU 列表 + OS 概况 + 静态清单）
DSWY_API device_info query_device();

// additive 重载：以注入的 hwinfo 快照填充静态清单，供单测覆盖有效与无效口径；
// 原 query_device() 签名与 CPU/GPU/OS 取数语义不变。
DSWY_API device_info query_device(const HwinfoSnapshot& snapshot);

// 获取缓存后的设备信息（首次调用时采集并缓存，线程安全）
DSWY_API const device_info& cached_device();

}  // namespace runtime::device