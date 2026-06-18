#include <debug/symbol.hpp>

#include <windows.h>
#include <dbghelp.h>

#pragma comment(lib, "dbghelp.lib")

namespace debug {
namespace {

    bool ensure_symbol_engine() {
        static bool initialized = false;
        static bool success = false;
        if (!initialized) {
            initialized = true;
            HANDLE hProcess = GetCurrentProcess();
            SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS
                          | SYMOPT_LOAD_LINES);
            success = SymInitialize(hProcess, NULL, TRUE);
        }
        return success;
    }

} // anonymous namespace

bool resolve_symbol(void* address, symbol_info& info) {
    if (!ensure_symbol_engine()) {
        return false;
    }

    HANDLE hProcess = GetCurrentProcess();
    DWORD64 addr = reinterpret_cast<DWORD64>(address);

    // 函数名解析
    char sym_buffer[sizeof(SYMBOL_INFO) + 256] = {};
    SYMBOL_INFO* sym_info = reinterpret_cast<SYMBOL_INFO*>(sym_buffer);
    sym_info->SizeOfStruct = sizeof(SYMBOL_INFO);
    sym_info->MaxNameLen = 255;

    // 源码位置解析
    IMAGEHLP_LINE64 line_info;
    line_info.SizeOfStruct = sizeof(IMAGEHLP_LINE64);
    DWORD line_displacement = 0;

    bool sym_ok  = SymFromAddr(hProcess, addr, nullptr, sym_info);
    bool line_ok = SymGetLineFromAddr64(hProcess, addr,
                                        &line_displacement, &line_info);

    if (sym_ok) {
        info.function_name = sym_info->Name;
    }
    if (line_ok) {
        info.file_name = line_info.FileName;
        info.line      = static_cast<unsigned>(line_info.LineNumber);
    }

    return sym_ok || line_ok;
}

} // namespace debug
