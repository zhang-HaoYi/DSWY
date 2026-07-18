#pragma once

#include "device.h"

namespace rhi {

/// 全局活跃 RHI 设备指针
/// 服务定位器模式：解决字体、纹理等内部组件无法通过构造函数接收 device* 的问题
/// 设置时机：每个 RHI context 初始化完毕后调用 set_active_device()
device* get_active_device();
void set_active_device(device* dev);

/// 便捷查询当前后端类型
inline backend_type get_active_backend_type() {
    auto* dev = get_active_device();
    return dev ? dev->get_backend_type() : backend_type::none;
}

} // namespace rhi