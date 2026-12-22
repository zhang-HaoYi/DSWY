#include <debug/crash_context.hpp>
#include <debug/stacktrace.hpp>
#include <debug/symbol.hpp>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dbghelp.h>

#include <cstdio>
#include <cstring>
#include <string>

namespace debug {
namespace {

CrashContextMonitor* g_active_monitor = nullptr;
void* g_veh_handle = nullptr;
volatile LONG g_in_handler = 0;

AccessKind to_access_kind(int av_kind_code) {
    switch (av_kind_code) {
        case 0: return AccessKind::read;
        case 1: return AccessKind::write;
        case 8: return AccessKind::dep;
        default: return av_kind_code < 0 ? AccessKind::none : AccessKind::other;
    }
}

void fill_module_and_rva(const void* address, CrashReport& report) {
    if (!address) return;
    HMODULE module = nullptr;
    const BOOL got = GetModuleHandleExA(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
        GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCSTR>(address), &module);
    if (!got || !module) return;
    char path[MAX_PATH] = {};
    if (GetModuleFileNameA(module, path, MAX_PATH) == 0) return;
    const char* slash = std::strrchr(path, '\\');
    report.faulting_module_ = slash ? slash + 1 : path;
    const auto delta = reinterpret_cast<std::uintptr_t>(address) -
                       reinterpret_cast<std::uintptr_t>(module);
    report.faulting_rva_ = static_cast<std::uint64_t>(delta);
}

LONG CALLBACK crash_veh_handler(PEXCEPTION_POINTERS ep) {
    if (!ep || !ep->ExceptionRecord || !ep->ContextRecord) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    const DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION &&
        code != EXCEPTION_STACK_OVERFLOW &&
        code != EXCEPTION_IN_PAGE_ERROR &&
        code != EXCEPTION_ILLEGAL_INSTRUCTION) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    if (InterlockedCompareExchange(&g_in_handler, 1, 0) != 0) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    int av_kind_code = -1;
    std::uint64_t fault_address = 0;
    if (code == EXCEPTION_ACCESS_VIOLATION &&
        ep->ExceptionRecord->NumberParameters >= 2) {
        av_kind_code = static_cast<int>(
            ep->ExceptionRecord->ExceptionInformation[0]);
        fault_address = static_cast<std::uint64_t>(
            ep->ExceptionRecord->ExceptionInformation[1]);
    }

    const CONTEXT* ctx = ep->ContextRecord;
#ifdef _WIN64
    const std::uint64_t rip = static_cast<std::uint64_t>(ctx->Rip);
    const std::uint64_t rsp = static_cast<std::uint64_t>(ctx->Rsp);
    const std::uint64_t rbp = static_cast<std::uint64_t>(ctx->Rbp);
#else
    const std::uint64_t rip = static_cast<std::uint64_t>(ctx->Eip);
    const std::uint64_t rsp = static_cast<std::uint64_t>(ctx->Esp);
    const std::uint64_t rbp = static_cast<std::uint64_t>(ctx->Ebp);
#endif
    CrashReport report = build_crash_report(
        static_cast<std::uint32_t>(code), av_kind_code, fault_address,
        rip, rsp, rbp, ep->ExceptionRecord->ExceptionAddress, "veh");

    if (g_active_monitor) {
        g_active_monitor->capture_synthetic(report);
    }
    const std::string text = report.to_string();
    detail::crash_safe_print(text.c_str());

    InterlockedExchange(&g_in_handler, 0);
    return EXCEPTION_CONTINUE_SEARCH;
}

} // anonymous namespace

bool query_fault_page(const void* address, CrashReport& report) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (address && VirtualQueryEx(GetCurrentProcess(), address, &mbi,
                                  sizeof(mbi)) == sizeof(mbi)) {
        report.page_query_ok_ = true;
        report.page_state_ = static_cast<std::uint64_t>(mbi.State);
        report.page_protect_ = static_cast<std::uint64_t>(mbi.Protect);
        report.page_base_ = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
        report.page_region_size_ = static_cast<std::uint64_t>(mbi.RegionSize);
        return true;
    }
    report.page_query_ok_ = false;
    return false;
}

CrashReport build_crash_report(std::uint32_t exception_code,
                               int av_kind_code,
                               std::uint64_t fault_address,
                               std::uint64_t rip,
                               std::uint64_t rsp,
                               std::uint64_t rbp,
                               const void* exception_address,
                               const char* scenario) {
    CrashReport report;
    report.exception_code_ = exception_code;
    report.access_kind_ = to_access_kind(av_kind_code);
    report.fault_address_ = fault_address;
    report.rip_ = rip;
    report.rsp_ = rsp;
    report.rbp_ = rbp;
    report.scenario_ = scenario ? scenario : "";

    query_fault_page(reinterpret_cast<const void*>(
        static_cast<std::uintptr_t>(fault_address)), report);
    fill_module_and_rva(exception_address, report);

    stack_trace trace(2, 32);
    report.stack_text_ = trace.to_string();
    if (report.stack_text_.empty()) {
        const void* stack_pointer = reinterpret_cast<const void*>(
            static_cast<std::uintptr_t>(rsp));
        report.stack_text_ = "[CRASH-CTX] dbghelp 无帧，栈内存启发式兜底：\n" +
                             scan_stack_memory(stack_pointer);
    }
    return report;
}

std::string scan_stack_memory(const void* stack_pointer, std::size_t max_words) {
    std::string out;
    if (!stack_pointer) return out;
    constexpr std::size_t kMaxWords = 160;
    if (max_words > kMaxWords) max_words = kMaxWords;

    MEMORY_BASIC_INFORMATION stack_mbi{};
    if (VirtualQueryEx(GetCurrentProcess(), stack_pointer, &stack_mbi,
                       sizeof(stack_mbi)) != sizeof(stack_mbi)) {
        return out;
    }
    if (stack_mbi.State != MEM_COMMIT ||
        reinterpret_cast<std::uintptr_t>(stack_pointer) <
            reinterpret_cast<std::uintptr_t>(stack_mbi.AllocationBase)) {
        return out;
    }

    const std::uintptr_t* words = static_cast<const std::uintptr_t*>(stack_pointer);
    char buf[300];
    int shown = 0;
    for (std::size_t i = 0; i < max_words && shown < 24; ++i) {
        const void* candidate = reinterpret_cast<const void*>(words[i]);
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQueryEx(GetCurrentProcess(), candidate, &mbi,
                           sizeof(mbi)) != sizeof(mbi)) {
            continue;
        }
        constexpr DWORD kExecutable = PAGE_EXECUTE | PAGE_EXECUTE_READ |
                                      PAGE_EXECUTE_READWRITE |
                                      PAGE_EXECUTE_WRITECOPY;
        if ((mbi.Protect & kExecutable) == 0) continue;
        std::string candidate_module;
        std::uint64_t candidate_rva = 0;
        HMODULE module = nullptr;
        if (GetModuleHandleExA(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCSTR>(candidate), &module) && module) {
            char path[MAX_PATH] = {};
            if (GetModuleFileNameA(module, path, MAX_PATH) != 0) {
                const char* slash = std::strrchr(path, '\\');
                candidate_module = slash ? slash + 1 : path;
            }
            candidate_rva = static_cast<std::uint64_t>(
                reinterpret_cast<std::uintptr_t>(candidate) -
                reinterpret_cast<std::uintptr_t>(module));
        }
        std::snprintf(buf, sizeof(buf), "  [stack/%03zu] %s+0x%llX\n", i,
                      candidate_module.empty() ? "?" : candidate_module.c_str(),
                      static_cast<unsigned long long>(candidate_rva));
        out += buf;
        ++shown;
    }
    return out;
}

bool initialize_symbol_server(const CrashSymbolOptions& options) {
    if (!options.enable_symbol_server) return false;
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME |
                  SYMOPT_DEFERRED_LOADS | SYMOPT_FAIL_CRITICAL_ERRORS |
                  SYMOPT_NO_PROMPTS);
    std::string path = "srv*";
    if (!options.cache_dir.empty()) {
        path += options.cache_dir;
        path += "*";
    }
    path += options.server_url.empty()
        ? "https://msdl.microsoft.com/download/symbols"
        : options.server_url.c_str();
    const BOOL ok = SymInitialize(GetCurrentProcess(), path.c_str(), TRUE);
    if (ok) {
        SymRefreshModuleList(GetCurrentProcess());
    }
    return ok != FALSE;
}

namespace detail {

bool install_crash_handler(CrashContextMonitor* monitor) noexcept {
    g_active_monitor = monitor;
    if (!g_veh_handle) {
        g_veh_handle = AddVectoredExceptionHandler(1, crash_veh_handler);
    }
    return g_veh_handle != nullptr;
}

void uninstall_crash_handler() noexcept {
    if (g_veh_handle) {
        RemoveVectoredExceptionHandler(g_veh_handle);
        g_veh_handle = nullptr;
    }
    g_active_monitor = nullptr;
}

} // namespace detail

} // namespace debug
