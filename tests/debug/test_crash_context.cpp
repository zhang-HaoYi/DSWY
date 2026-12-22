#include <debug/test.hpp>

#include <debug/crash_context.hpp>

#include <cstdint>
#include <string>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

// ── 访问违例类别名的稳定映射（报告与断言共用） ──
DEBUG_TEST(crash_context_suite, access_kind_names) {
    DEBUG_EXPECT_STREQ(debug::access_kind_name(debug::AccessKind::read), "READ");
    DEBUG_EXPECT_STREQ(debug::access_kind_name(debug::AccessKind::write), "WRITE");
    DEBUG_EXPECT_STREQ(debug::access_kind_name(debug::AccessKind::dep), "DEP");
    DEBUG_EXPECT_STREQ(debug::access_kind_name(debug::AccessKind::other), "OTHER");
    DEBUG_EXPECT_STREQ(debug::access_kind_name(debug::AccessKind::none), "NONE");
}

// ── Windows AV 现场字段断言：读/写/DEP 走同一 build_crash_report 入口 ──
DEBUG_TEST(crash_context_suite, av_scene_fields) {
    const void* code_address = reinterpret_cast<const void*>(
        &debug::build_crash_report);
    const debug::CrashReport read_report = debug::build_crash_report(
        0xC0000005u, 0, 0x48ull,
        0x1234ull, 0x5678ull, 0x9ABCull, code_address, "unit_read");

    DEBUG_EXPECT_EQ(read_report.exception_code_, 0xC0000005u);
    DEBUG_EXPECT_TRUE(read_report.access_kind_ == debug::AccessKind::read);
    DEBUG_EXPECT_EQ(read_report.fault_address_, 0x48ull);
    DEBUG_EXPECT_EQ(read_report.rip_, 0x1234ull);
    DEBUG_EXPECT_EQ(read_report.rsp_, 0x5678ull);
    DEBUG_EXPECT_EQ(read_report.rbp_, 0x9ABCull);
    DEBUG_EXPECT_FALSE(read_report.faulting_module_.empty());
    DEBUG_EXPECT_STREQ(read_report.scenario_.c_str(), "unit_read");

    const debug::CrashReport write_report = debug::build_crash_report(
        0xC0000005u, 1, 0x8ull, 0, 0, 0, code_address, "unit_write");
    DEBUG_EXPECT_TRUE(write_report.access_kind_ == debug::AccessKind::write);

    const debug::CrashReport dep_report = debug::build_crash_report(
        0xC0000005u, 8, 0x0ull, 0, 0, 0, code_address, "unit_dep");
    DEBUG_EXPECT_TRUE(dep_report.access_kind_ == debug::AccessKind::dep);

    const std::string text = read_report.to_string();
    DEBUG_EXPECT_TRUE(text.find("AV READ") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("Rip=") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("faulting:") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("unit_read") != std::string::npos);
}

// ── 故障页状态查询：Windows 走 VirtualQueryEx（0x8 为 MEM_FREE 探针），POSIX 明确返回 false ──
DEBUG_TEST(crash_context_suite, fault_page_query) {
    debug::CrashReport report;
    const void* free_page_probe = reinterpret_cast<const void*>(
        static_cast<std::uintptr_t>(0x8));
    const bool queried = debug::query_fault_page(free_page_probe, report);
#ifdef _WIN32
    DEBUG_EXPECT_TRUE(queried);
    DEBUG_EXPECT_TRUE(report.page_query_ok_);
    DEBUG_EXPECT_EQ(report.page_state_, static_cast<std::uint64_t>(MEM_FREE));
#else
    DEBUG_EXPECT_FALSE(queried);
    DEBUG_EXPECT_FALSE(report.page_query_ok_);
#endif
    const std::string text = report.to_string();
    DEBUG_EXPECT_TRUE(text.find("AV NONE") != std::string::npos);
}

// ── 栈内存启发式兜底扫描：合法栈区只读探测不崩溃 ──
DEBUG_TEST(crash_context_suite, stack_scan_smoke) {
    std::uintptr_t words[16] = {};
    const std::string scanned = debug::scan_stack_memory(words, 16);
    DEBUG_EXPECT_TRUE(scanned.size() < 8192);
    DEBUG_EXPECT_TRUE(debug::scan_stack_memory(nullptr, 16).empty());
}

// ── 符号服务器默认关闭：无网环境零阻断 ──
DEBUG_TEST(crash_context_suite, symbol_server_is_optional) {
    debug::CrashSymbolOptions defaults;
    DEBUG_EXPECT_FALSE(defaults.enable_symbol_server);
    DEBUG_EXPECT_FALSE(debug::initialize_symbol_server(defaults));

    debug::CrashSymbolOptions enabled;
    enabled.enable_symbol_server = true;
    enabled.cache_dir.clear();
    enabled.server_url.clear();
    (void)debug::initialize_symbol_server(enabled);
}

// ── 监视器安装/卸载与合成现场注入，不经真实崩溃验证字段闭环 ──
DEBUG_TEST(crash_context_suite, monitor_lifecycle_and_capture) {
    debug::CrashContextMonitor monitor;
    DEBUG_EXPECT_FALSE(monitor.installed());

    debug::CrashReport synthetic;
    synthetic.exception_code_ = 0xC0000005u;
    synthetic.access_kind_ = debug::AccessKind::write;
    synthetic.fault_address_ = 0x10ull;
    synthetic.scenario_ = "synthetic";
    monitor.capture_synthetic(synthetic);
    DEBUG_EXPECT_EQ(monitor.last_report().fault_address_, 0x10ull);
    DEBUG_EXPECT_TRUE(monitor.last_report().access_kind_ ==
                      debug::AccessKind::write);

    DEBUG_EXPECT_TRUE(monitor.install());
    DEBUG_EXPECT_TRUE(monitor.installed());
    monitor.uninstall();
    DEBUG_EXPECT_FALSE(monitor.installed());

    monitor.clear_report();
    DEBUG_EXPECT_EQ(monitor.last_report().exception_code_, 0u);
    DEBUG_EXPECT_STREQ(monitor.last_report().scenario_.c_str(), "");
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
