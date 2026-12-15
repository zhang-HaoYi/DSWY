// gpu_discovery.hpp - 公共 GPU/显存探测能力
//
// 说明：
//   把 nvidia-smi 定位（显式候选 + DriverStore 递归搜索）、nvidia-smi 查询解析、
//   CIM Win32_VideoController 回退统一收敛到 runtime::device，供灵枢资源闸门与
//   ai_cli sysinfo 共用，避免各自维护一套探测逻辑。
//   所有入口不抛异常；命令执行、定位与 CIM 查询均可通过 gpu_discovery_io 注入桩，
//   便于在 PATH 无 nvidia-smi 的环境下覆盖 DriverStore 命中与 CIM 回退路径。
//   命令腿失败（非零退出、空输出、解析不出设备）通过 gpu_usage::probe_failed
//   与 probe_error 上抛给调用方，与「确认无 GPU」区分开。

#pragma once

#include "config.hpp"

#include <functional>
#include <string>
#include <vector>

namespace runtime::device {

// GPU 使用量汇总，单位与 ai_cli 既有口径保持一致（显存 MiB，利用率百分比）
struct gpu_usage {
    float utilization_pct = 0.0f;  // 多卡平均利用率
    float vram_used_mib = 0.0f;    // 已用显存合计
    float vram_total_mib = 0.0f;   // 总显存合计
    int device_count = 0;         // 探测到的 GPU 数量
    // 探测失败信号：一条腿都没给出可用数据，且至少一条腿报错
    // （命令非零退出 / 执行器抛异常 / 有输出但解析不出设备）。
    // 与「确认无 GPU」（probe_failed=false 且 device_count==0，例如无 nvidia-smi
    // 且 CIM 查到 0 个适配器）严格区分，供上层做 fail-closed 与 CPU 回退分流。
    bool probe_failed = false;
    // 失败原因文本，多条腿用中文分号连接。probe_failed 为 true 时必非空；
    // 已探到设备时也可能带部分腿的失败说明，判定一律以 probe_failed 为准。
    std::string probe_error;
};

// 命令执行接缝：入参为完整命令串，返回标准输出。
// 注入的执行器以空串表示「没有输出」；默认执行器失败时抛 std::runtime_error，
// 两种形态都会被 query_gpu_usage 记进 probe_failed / probe_error
using gpu_command_runner = std::function<std::string(const std::string&)>;

// nvidia-smi 定位接缝：返回可执行文件路径（或 PATH 中的命令名），找不到返回空串
using smi_locator = std::function<std::string()>;

// nvidia-smi 搜索配置。默认由 WINDIR/SystemRoot/ProgramFiles 等环境变量派生，
// 不写死绝对路径；bare command（无目录分隔符）作为 PATH 兜底候选。
struct gpu_search_paths {
    std::vector<std::string> smi_candidates;
    std::string driver_store_root;
};

// 注入接缝集合。任一函数为空时使用对应默认实现。
struct gpu_discovery_io {
    smi_locator locate_smi;
    gpu_command_runner run_smi;
    gpu_command_runner run_cim;
    std::string cim_query;  // 空串表示使用默认 CIM 查询
};

// 默认命令执行器：内部调用 comm::shell(command, true)，非零退出码或空输出
// 一律上抛 std::runtime_error（不再吞掉失败返回空串），由 query_gpu_usage
// 逐腿捕获后写入 gpu_usage::probe_failed / probe_error
MYLIB_API std::string default_gpu_command_runner(const std::string& command);

// 默认搜索配置：从环境变量派生显式候选与 DriverStore 根目录
MYLIB_API gpu_search_paths default_gpu_search_paths();

// 用给定配置构造 nvidia-smi 定位器（显式候选 + DriverStore 递归搜索）
MYLIB_API smi_locator make_smi_locator(const gpu_search_paths& paths);

// 默认定位器（使用 default_gpu_search_paths()）
MYLIB_API smi_locator default_smi_locator();

// 默认 CIM 回退查询串（非 Windows 平台返回空串）
MYLIB_API std::string default_cim_vram_query();

// 按平台构造 nvidia-smi 查询命令，参数顺序为利用率、已用显存、总显存
MYLIB_API std::string smi_query_command(const std::string& smi_path);

// 完整探测（默认 IO），不抛异常；探测腿报错时置 probe_failed 并填 probe_error
MYLIB_API gpu_usage query_gpu_usage();

// 完整探测（注入 IO 接缝），不抛异常；探测腿报错时置 probe_failed 并填 probe_error
MYLIB_API gpu_usage query_gpu_usage(const gpu_discovery_io& io);

}  // namespace runtime::device
