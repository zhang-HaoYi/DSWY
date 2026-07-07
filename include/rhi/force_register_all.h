#pragma once

/**
 * @file force_register_all.h
 * @brief 统一直渲染后端注册入口
 *
 * 提供平台无关的 force_register_all() 接口，
 * 确保所有可用的 RHI 后端在静态库链接时被包含。
 * 调用方无需了解具体后端类型。
 */

#include "backend_registry.h"

namespace rhi {

// 各后端 force_register 前向声明
namespace opengl { void force_register(); }
#ifdef _WIN32
namespace directx12 { void force_register(); }
#endif

// 注册所有可用后端，返回已注册的后端数量
inline int force_register_all() {
    int count = 0;

    // OpenGL 始终可用
    opengl::force_register();
    count++;

#ifdef _WIN32
    // Windows 上注册 DX12
    directx12::force_register();
    count++;
#endif

    return count;
}

} // namespace rhi
