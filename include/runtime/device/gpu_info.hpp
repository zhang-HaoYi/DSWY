// gpu_info.hpp - GPU 能力检测接口
//
// 说明：
//   runtime 层不希望引入重型 RHI/图形 API 依赖，因此这里提供“可插拔”的 GPU 探测
//   (GpuProbe) 抽象接口。默认注册 nvidia-smi 探测后端（子进程调用，不链接图形 API、
//   不依赖 CUDA/NVML 开发库）；无 NVIDIA GPU、无驱动或 nvidia-smi 不在 PATH 时优雅降级
//   为空 GPU 列表（available=false），不报错不抛异常。
//   上层（如灵枢资源闸门或非图形场景）仍可实现并注册自有 GpuProbe，即可复用本模块统一的
//   数据结构与查询入口，避免 runtime 与具体图形后端耦合，从而保证跨平台。
//
//   注意与 RHI 职责分工：本模块面向非图形场景提供静态容量（vram_bytes）+ 设备清单 +
//   系统 RAM 可用量，无 used_bytes/usage_pct 实时水位字段；需要上下文绑定（LUID 对齐）
//   的实时显存水位监控请用 rhi 的 dx12/gl/vk_vram_monitor，两者共存并非替换。
//
//   同时该接口天然预留“后期跨平台性能监视”的扩展点：可在 probe 中附带性能采样。

#pragma once

#include "../../config.hpp"

#include "dswy/result.hpp"
#include "runtime/device/types.hpp"

#include <string>
#include <vector>

namespace runtime::device {

// GPU 探测抽象接口（扩展点）
class DSWY_API GpuProbe {
public:
    virtual ~GpuProbe() = default;

    // 探测所支持 GPU 的能力列表
    virtual std::vector<gpu_info> query() const = 0;

    // 探测后端名称（便于调试，如 "d3d12"、"vulkan"、"none"）
    virtual std::string backend_name() const = 0;
};

// GPU 能力探测的服务入口（管理 probe 注册与统一查询）
class DSWY_API GpuProbeService {
public:
    // 注册一个后端探测器；重复注册同名后端返回 already_exists
    static dswy::result<void> register_probe(std::string backend_name,
                                             GpuProbe* probe);

    // 注销指定后端探测器，返回是否注销成功
    static bool unregister_probe(const std::string& backend_name);

    // 查询 GPU 列表：DXGI 优先短路，仅当 DXGI 无结果时回退其余已注册后端
    static std::vector<gpu_info> query_all();

    // 查询当前已注册的探测后端名称
    static std::vector<std::string> registered_backends();
};

}  // namespace runtime::device