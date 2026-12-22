#include <debug/crash_context.hpp>
#include <debug/stacktrace.hpp>

#include <cstdio>

namespace debug {

const char* access_kind_name(AccessKind kind) {
    switch (kind) {
        case AccessKind::read:  return "READ";
        case AccessKind::write: return "WRITE";
        case AccessKind::dep:   return "DEP";
        case AccessKind::other: return "OTHER";
        default:                return "NONE";
    }
}

std::string CrashReport::to_string() const {
    char buf[512];
    std::string out;
    out.reserve(1024);

    std::snprintf(buf, sizeof(buf), "[CRASH-CTX] code=0x%08X scenario=%s\n",
                  static_cast<unsigned>(exception_code_), scenario_.c_str());
    out += buf;
    std::snprintf(buf, sizeof(buf), "[CRASH-CTX] AV %s addr=0x%llX\n",
                  access_kind_name(access_kind_),
                  static_cast<unsigned long long>(fault_address_));
    out += buf;

    if (page_query_ok_) {
        std::snprintf(buf, sizeof(buf),
                      "[CRASH-CTX] page State=0x%llX Protect=0x%llX Base=0x%llX Size=%llu\n",
                      static_cast<unsigned long long>(page_state_),
                      static_cast<unsigned long long>(page_protect_),
                      static_cast<unsigned long long>(page_base_),
                      static_cast<unsigned long long>(page_region_size_));
        out += buf;
    }

    std::snprintf(buf, sizeof(buf), "[CRASH-CTX] faulting: %s+0x%llX\n",
                  faulting_module_.c_str(),
                  static_cast<unsigned long long>(faulting_rva_));
    out += buf;
    std::snprintf(buf, sizeof(buf), "[CRASH-CTX] Rip=0x%llX Rsp=0x%llX Rbp=0x%llX\n",
                  static_cast<unsigned long long>(rip_),
                  static_cast<unsigned long long>(rsp_),
                  static_cast<unsigned long long>(rbp_));
    out += buf;

    out += "[CRASH-CTX] ---- stack (debug::stacktrace) ----\n";
    out += stack_text_;
    out += "[CRASH-CTX] ============================================\n";
    return out;
}

CrashContextMonitor::CrashContextMonitor(CrashSymbolOptions options)
    : options_(options) {}

CrashContextMonitor::~CrashContextMonitor() {
    uninstall();
}

bool CrashContextMonitor::install() {
    if (installed_) return true;
    if (options_.enable_symbol_server) {
        initialize_symbol_server(options_);
    }
    installed_ = detail::install_crash_handler(this);
    return installed_;
}

void CrashContextMonitor::uninstall() {
    if (!installed_) return;
    detail::uninstall_crash_handler();
    installed_ = false;
}

bool CrashContextMonitor::installed() const noexcept {
    return installed_;
}

const CrashReport& CrashContextMonitor::last_report() const noexcept {
    return last_report_;
}

void CrashContextMonitor::clear_report() {
    last_report_ = CrashReport{};
}

void CrashContextMonitor::capture_synthetic(const CrashReport& report) {
    last_report_ = report;
}

} // namespace debug
