// gpu_discovery.hpp - 公共 GPU/显存探测能力
//
// 说明：
//   把 DXGI 进程内枚举（静态显存总量/卡数/是否 NVIDIA）、nvidia-smi 条件化查询
//   （利用率/已用显存）、命令执行与定位统一收敛到 runtime::device，供灵枢资源闸门
//   与 ai_cli sysinfo 共用，避免各自维护一套探测逻辑。
//   旧 WMI 回退腿与主路径 DriverStore 递归已移除；兼容定位器仍保留。
//   所有入口不抛异常；DXGI 枚举、命令执行与定位均可通过 gpu_discovery_io 注入桩。
//   命令腿失败（非零退出、空输出、解析不出设备）与 DXGI 枚举异常通过
//   gpu_usage::probe_failed 与 probe_error 上抛给调用方，与「确认无 GPU」区分开；
//   additive 诊断字段只暴露上下文与疑似环境拦截信号，不参与 probe_failed 判定。

#pragma once

#include "config.hpp"
#include "runtime/device/dxgi_gpu_probe.hpp"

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
    // （命令非零退出 / 执行器抛异常 / 有输出但解析不出设备 / DXGI 枚举异常）。
    // 与「确认无 GPU」（probe_failed=false 且 device_count==0，例如 DXGI 枚举成功
    // 返回 0 个适配器且无异常）严格区分，供上层做 fail-closed 与 CPU 回退分流。
    bool probe_failed = false;
    // 失败原因文本，多条腿用中文分号连接。probe_failed 为 true 时必非空；
    // 已探到设备时也可能带部分腿的失败说明，判定一律以 probe_failed 为准。
    std::string probe_error;

    // additive 诊断字段：只暴露上下文，不参与 probe_failed 判定（C1）
    // 判定规则恒为 device_count == 0 && !probe_error.empty()，与下列字段完全解耦。
    bool dxgi_available_ = false;           // DXGI 进程内枚举是否成功完成
    bool nvidia_driver_detected_ = false;   // 本机是否检出 NVIDIA 驱动（由 DXGI 识别）
    // 疑似环境拦截信号：子进程被拒/输出被拦/解析不出设备/DXGI 异常时置 true。
    // 未定位到 nvidia-smi 仅写 diagnostic_detail_，不置本标志（兼容 WOW64/未安装）。
    bool env_intercept_suspected_ = false;
    // 诊断上下文：非空时必含「本机 NVIDIA 驱动检出=是/否」，并附拦截或旁路原因；
    // 与 probe_error 互相独立，供受限上下文取证，不作为上层分流依据。
    std::string diagnostic_detail_;
};

// 命令执行接缝：入参为完整命令串，返回标准输出。
// 注入的执行器以空串表示「没有输出」；默认执行器失败时抛 std::runtime_error，
// 两种形态都会被 query_gpu_usage 记进 probe_failed / probe_error
using gpu_command_runner = std::function<std::string(const std::string&)>;

// nvidia-smi 定位接缝：返回可执行文件路径（或 PATH 中的命令名），找不到返回空串
using smi_locator = std::function<std::string()>;

// DXGI 静态清单接缝：返回进程内枚举的卡数/显存总量/是否 NVIDIA（additive）
using DxgiInventoryProbe = std::function<DxgiStaticInventory()>;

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
    gpu_command_runner run_cim;  // 保留字段兼容：CIM 腿已移除，新编排不再调用
    std::string cim_query;       // 保留字段兼容：CIM 腿已移除，新编排不再调用
    DxgiInventoryProbe probe_dxgi_;  // additive：空指针表示使用默认 DXGI 后端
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

// 默认 CIM 回退查询串：CIM 腿已移除，保留签名兼容，恒返回空串
MYLIB_API std::string default_cim_vram_query();

// 默认 DXGI 静态清单接缝（additive），供 query_gpu_usage 使用
MYLIB_API DxgiInventoryProbe default_dxgi_inventory_probe();

// 轻量定位器：仅显式候选 + PATH，不做 DriverStore 递归（主路径口径）
MYLIB_API smi_locator make_lightweight_smi_locator(const gpu_search_paths& paths);

// 按平台构造 nvidia-smi 查询命令，参数顺序为利用率、已用显存、总显存
MYLIB_API std::string smi_query_command(const std::string& smi_path);

// 完整探测（默认 IO），不抛异常；探测腿报错时置 probe_failed 并填 probe_error
MYLIB_API gpu_usage query_gpu_usage();

// 完整探测（注入 IO 接缝），不抛异常；探测腿报错时置 probe_failed 并填 probe_error
MYLIB_API gpu_usage query_gpu_usage(const gpu_discovery_io& io);

}  // namespace runtime::device
