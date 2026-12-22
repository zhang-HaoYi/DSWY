#include <debug/crash_context.hpp>
#include <debug/stacktrace.hpp>
#include <debug/symbol.hpp>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <cstddef>

#if defined(__linux__) || defined(__APPLE__)
#  include <dlfcn.h>
#  include <ucontext.h>
#endif

namespace debug {
namespace {

CrashContextMonitor* g_active_monitor = nullptr;
std::atomic<long> g_in_handler{0};
struct sigaction g_old_actions[8] = {};
bool g_actions_installed = false;

const int kHandledSignals[] = {
    SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT
};

void fill_module_and_rva(const void* address, CrashReport& report) {
#if defined(__linux__) || defined(__APPLE__)
    if (!address) return;
    Dl_info info{};
    if (dladdr(address, &info) == 0) return;
    if (info.dli_fname) {
        const char* slash = std::strrchr(info.dli_fname, '/');
        report.faulting_module_ = slash ? slash + 1 : info.dli_fname;
    }
    if (info.dli_fbase) {
        const auto delta = reinterpret_cast<std::uintptr_t>(address) -
                           reinterpret_cast<std::uintptr_t>(info.dli_fbase);
        report.faulting_rva_ = static_cast<std::uint64_t>(delta);
    }
#else
    (void)address;
    (void)report;
#endif
}

void crash_signal_handler(int sig, siginfo_t* info, void* ucontext) {
    if (g_in_handler.exchange(1) != 0) return;

    std::uint64_t fault_address = 0;
    if (info) {
        fault_address = static_cast<std::uint64_t>(
            reinterpret_cast<std::uintptr_t>(info->si_addr));
    }

    std::uint64_t rip = 0;
    std::uint64_t rsp = 0;
    std::uint64_t rbp = 0;
#if defined(__x86_64__) && defined(__linux__)
    if (ucontext) {
        auto* ctx = static_cast<ucontext_t*>(ucontext);
        rip = static_cast<std::uint64_t>(ctx->uc_mcontext.gregs[REG_RIP]);
        rsp = static_cast<std::uint64_t>(ctx->uc_mcontext.gregs[REG_RSP]);
        rbp = static_cast<std::uint64_t>(ctx->uc_mcontext.gregs[REG_RBP]);
    }
#else
    (void)ucontext;
#endif

    CrashReport report = build_crash_report(
        static_cast<std::uint32_t>(sig), -1, fault_address,
        rip, rsp, rbp, nullptr, "signal");
    if (g_active_monitor) {
        g_active_monitor->capture_synthetic(report);
    }
    const std::string text = report.to_string();
    detail::crash_safe_print(text.c_str());

    g_in_handler.store(0);
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}

#if defined(__GLIBC__)
using AssertFailFn = void (*)(const char*, const char*, unsigned int, const char*);

AssertFailFn real_assert_fail() {
    static AssertFailFn fn = nullptr;
    if (!fn) {
        fn = reinterpret_cast<AssertFailFn>(dlsym(RTLD_NEXT, "__assert_fail"));
    }
    return fn;
}
#endif

} // anonymous namespace

bool query_fault_page(const void* address, CrashReport& report) {
    (void)address;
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
    report.access_kind_ = av_kind_code < 0 ? AccessKind::none : AccessKind::other;
    report.fault_address_ = fault_address;
    report.rip_ = rip;
    report.rsp_ = rsp;
    report.rbp_ = rbp;
    report.scenario_ = scenario ? scenario : "";
    fill_module_and_rva(exception_address, report);

    stack_trace trace(2, 32);
    report.stack_text_ = trace.to_string();
    return report;
}

std::string scan_stack_memory(const void* stack_pointer, std::size_t max_words) {
    (void)stack_pointer;
    (void)max_words;
    return std::string();
}

bool initialize_symbol_server(const CrashSymbolOptions& options) {
    (void)options;
    return false;
}

namespace detail {

bool install_crash_handler(CrashContextMonitor* monitor) noexcept {
    g_active_monitor = monitor;
    if (g_actions_installed) return true;
    struct sigaction action{};
    action.sa_sigaction = crash_signal_handler;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_SIGINFO | SA_NODEFER;
    const std::size_t count = sizeof(kHandledSignals) / sizeof(kHandledSignals[0]);
    for (std::size_t i = 0; i < count; ++i) {
        if (sigaction(kHandledSignals[i], &action, &g_old_actions[i]) != 0) {
            return false;
        }
    }
    g_actions_installed = true;
    return true;
}

void uninstall_crash_handler() noexcept {
    if (g_actions_installed) {
        const std::size_t count = sizeof(kHandledSignals) / sizeof(kHandledSignals[0]);
        for (std::size_t i = 0; i < count; ++i) {
            sigaction(kHandledSignals[i], &g_old_actions[i], nullptr);
        }
        g_actions_installed = false;
    }
    g_active_monitor = nullptr;
}

} // namespace detail

} // namespace debug

#if defined(__GLIBC__)
extern "C" void __assert_fail(const char* assertion,
                              const char* file,
                              unsigned int line,
                              const char* function) {
    char buf[1024];
    std::snprintf(buf, sizeof(buf),
                  "[CRASH-CTX] __assert_fail: %s at %s:%u in %s\n",
                  assertion ? assertion : "?", file ? file : "?", line,
                  function ? function : "?");
    debug::detail::crash_safe_print(buf);
    auto fn = debug::real_assert_fail();
    if (fn) {
        fn(assertion, file, line, function);
    }
    std::abort();
}
#endif
