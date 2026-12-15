// nvidia_smi_probe.hpp - 基于 nvidia-smi 子进程的 GPU 探测后端
//
// 说明：
//   本后端通过 comm::ProcessPipe 调用 nvidia-smi 查询 GPU 名称与显存容量，
//   不链接任何图形 API，也不依赖 CUDA/NVML 开发库：通过公共 gpu_discovery
//   定位 nvidia-smi（PATH 未包含时还会搜索 System32 与 DriverStore）。
//
//   当测试机没有 NVIDIA GPU、未安装驱动或 nvidia-smi 不可用时，query() 返回
//   空列表（优雅降级），调用方不应将空列表视为错误。
//
// 依赖：communication 模块（comm::ProcessPipe）+ runtime/device/types.hpp。

#pragma once

#include "config.hpp"
#include "runtime/device/gpu_info.hpp"

#include <string>
#include <vector>

namespace runtime::device {

// nvidia-smi 探测后端（实现 GpuProbe 扩展点）
//
// 可执行文件由公共 gpu_discovery 定位器查找（含 DriverStore 回退），查询参数：
//   --query-gpu=name,vendor,memory.total,memory.used,memory.free
//   --format=csv,noheader,nounits
// 显存容量以 MiB 返回，解析后换算为字节填入 gpu_info.vram_bytes。
class MYLIB_API NvidiaSmiProbe : public GpuProbe {
public:
    // 执行 nvidia-smi 子进程并解析其 CSV 输出；失败或不可用时返回空列表。
    std::vector<gpu_info> query() const override;

    // 后端名称，固定为 "nvidia_smi"。
    std::string backend_name() const override;
};

}  // namespace runtime::device
