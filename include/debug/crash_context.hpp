#pragma once

#include "../config.hpp"

#include <cstdint>
#include <cstddef>
#include <string>

namespace debug {

/// 访问违例类别，与 Windows EXCEPTION_RECORD.ExceptionInformation[0] 对齐
enum class AccessKind : int {
    none,
    read,
    write,
    dep,
    other,
};

/// 符号服务器可选配置。缺省 enable_symbol_server=false，无网环境零阻断。
struct CrashSymbolOptions {
    bool enable_symbol_server = false;
    std::string cache_dir;
    std::string server_url;
};

/// 崩溃现场报告。进程内 VEH 与 POSIX 信号处理器填充同一组字段。
struct CrashReport {
    std::uint32_t exception_code_ = 0;
    AccessKind access_kind_ = AccessKind::none;
    std::uint64_t fault_address_ = 0;
    bool page_query_ok_ = false;
    std::uint64_t page_state_ = 0;
    std::uint64_t page_protect_ = 0;
    std::uint64_t page_base_ = 0;
    std::uint64_t page_region_size_ = 0;
    std::string faulting_module_;
    std::uint64_t faulting_rva_ = 0;
    std::uint64_t rip_ = 0;
    std::uint64_t rsp_ = 0;
    std::uint64_t rbp_ = 0;
    std::string stack_text_;
    std::string scenario_;

    /// 格式化为多段可读文本，供崩溃安全输出与单测断言复用
    DSWY_API std::string to_string() const;
};

/// 访问违例类别转稳定可读名，供报告与断言共用
DSWY_API const char* access_kind_name(AccessKind kind);

/// 由现场原始字段构建报告。VEH 与单元测试共用同一入口，保证字段口径一致。
/// exception_address 用于解析故障模块与 RVA；栈证据复用 debug::stack_trace。
DSWY_API CrashReport build_crash_report(std::uint32_t exception_code,
                                        int av_kind_code,
                                        std::uint64_t fault_address,
                                        std::uint64_t rip,
                                        std::uint64_t rsp,
                                        std::uint64_t rbp,
                                        const void* exception_address,
                                        const char* scenario);

/// 查询故障地址所在页状态。Windows 走 VirtualQueryEx，POSIX 无等价接口返回 false。
DSWY_API bool query_fault_page(const void* address, CrashReport& report);

/// 栈内存启发式兜底扫描：从栈指针起读取候选返回地址，挑出落在可执行页的值。
/// 仅当常规栈回溯无帧时由 build_crash_report 调用，也可单独使用。
DSWY_API std::string scan_stack_memory(const void* stack_pointer, std::size_t max_words = 160);

/// 可选符号服务器初始化。enable_symbol_server=false 时直接返回 false，不触网。
DSWY_API bool initialize_symbol_server(const CrashSymbolOptions& options);

/// 进程内崩溃语境监视器。Windows 挂 VEH，POSIX 挂信号处理器并拦截 __assert_fail。
/// 处理器保持原崩溃语义（Windows 返回 EXCEPTION_CONTINUE_SEARCH，POSIX 重抛信号），不吞异常。
class DSWY_API CrashContextMonitor {
public:
    explicit CrashContextMonitor(CrashSymbolOptions options = {});
    ~CrashContextMonitor();

    CrashContextMonitor(const CrashContextMonitor&) = delete;
    CrashContextMonitor& operator=(const CrashContextMonitor&) = delete;

    bool install();
    void uninstall();
    bool installed() const noexcept;

    const CrashReport& last_report() const noexcept;
    void clear_report();

    /// 测试注入口：不经真实崩溃即可验证报告字段，供合成现场断言使用
    void capture_synthetic(const CrashReport& report);

private:
    CrashSymbolOptions options_;
    bool installed_ = false;
    CrashReport last_report_;
};

namespace detail {

/// 平台处理器安装与卸载，仅供 CrashContextMonitor 调用
DSWY_API bool install_crash_handler(CrashContextMonitor* monitor) noexcept;
DSWY_API void uninstall_crash_handler() noexcept;

} // namespace detail

} // namespace debug
