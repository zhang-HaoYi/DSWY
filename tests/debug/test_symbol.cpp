#include <debug/test.hpp>

#include <debug/symbol.hpp>

#include <string>

#ifdef _WIN32
#  include <windows.h>
#endif

// ── 空地址解析失败（POSIX dladdr 直接返回 false；Windows 两次查询皆失败） ──
DEBUG_TEST(symbol_suite, null_address_fails) {
    debug::symbol_info info;
    DEBUG_EXPECT_FALSE(debug::resolve_symbol(nullptr, info));
}

// ── 有效代码地址解析：成败取决于符号资产，但两种结果都必须自洽 ──
DEBUG_TEST(symbol_suite, valid_address_resolves) {
    void* address = reinterpret_cast<void*>(&debug::resolve_symbol);
    debug::symbol_info info;
    const bool ok = debug::resolve_symbol(address, info);
    if (ok) {
        // 成功则至少一个字段有内容
        DEBUG_EXPECT_TRUE(!info.function_name.empty() ||
                          !info.file_name.empty());
    } else {
        // 失败不写脏调用方字段（实现口径：查询皆失败时 info 保持原样）
        DEBUG_EXPECT_TRUE(info.function_name.empty() &&
                          info.file_name.empty());
    }
#ifdef _WIN32
    // Windows 正向路径：系统 DLL 导出符号无需 PDB 即可解析。本仓测试 exe 不带
    // 可解析 PDB，自身地址解析与否属符号资产问题，只按上面的自洽口径断言。
    HMODULE module = GetModuleHandleW(L"kernel32.dll");
    void* export_address = module
        ? reinterpret_cast<void*>(GetProcAddress(module, "GetCurrentProcessId"))
        : nullptr;
    if (export_address) {
        debug::symbol_info sys_info;
        DEBUG_EXPECT_TRUE(debug::resolve_symbol(export_address, sys_info));
        DEBUG_EXPECT_FALSE(sys_info.function_name.empty());
    }
#else
    // POSIX：dladdr 对主程序地址总能给出模块路径
    DEBUG_EXPECT_TRUE(ok);
    DEBUG_EXPECT_FALSE(info.file_name.empty());
#endif
}

// ── 解析结果写入调用方提供的 info，重复调用结果稳定 ──
DEBUG_TEST(symbol_suite, repeated_call_is_stable) {
    void* address = reinterpret_cast<void*>(&debug::resolve_symbol);
    debug::symbol_info first;
    debug::symbol_info second;
    const bool ok1 = debug::resolve_symbol(address, first);
    const bool ok2 = debug::resolve_symbol(address, second);
    DEBUG_EXPECT_EQ(ok1, ok2);
    if (ok1) {
        DEBUG_EXPECT_STREQ(first.function_name.c_str(),
                           second.function_name.c_str());
    }
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
