#include <debug/symbol.hpp>

#include <dlfcn.h>
#include <cxxabi.h>
#include <cstdlib>
#include <cstring>
#include <algorithm>

namespace debug {

bool resolve_symbol(void* address, symbol_info& info) {
    if (!address) return false;

    Dl_info dl_info;
    if (!dladdr(address, &dl_info)) {
        return false;
    }

    // 函数名（demangle C++ 符号）
    if (dl_info.dli_sname) {
        int status = 0;
        char* demangled = abi::__cxa_demangle(
            dl_info.dli_sname, nullptr, nullptr, &status);
        if (demangled) {
            info.function_name = demangled;
            std::free(demangled);
        } else {
            info.function_name = dl_info.dli_sname;
        }
    }

    // 文件路径
    if (dl_info.dli_fname) {
        info.file_name = dl_info.dli_fname;
    }

    // POSIX 的 dladdr 不直接提供行号
    // 后续可通过 addr2line 或 libbfd 扩展
    info.line = 0;

    return true;
}

} // namespace debug
