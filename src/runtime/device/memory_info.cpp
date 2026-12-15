// memory_info.cpp - 系统内存可用量查询实现
//
// Windows 下使用 GlobalMemoryStatusEx 获取物理内存总量与可用量。
// 其它平台保留接口但返回 valid=false（调用方据此降级，不抛异常）。

#include "runtime/device/memory_info.hpp"

#ifdef MYLIB_PLATFORM_WINDOWS
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>
#endif

namespace runtime::device {

memory_usage query_memory_usage() {
    memory_usage usage;
#ifdef MYLIB_PLATFORM_WINDOWS
    MEMORYSTATUSEX status;
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status)) {
        usage.total_bytes = static_cast<std::uint64_t>(status.ullTotalPhys);
        usage.available_bytes = static_cast<std::uint64_t>(status.ullAvailPhys);
        // ullTotalPageFile 即物理内存 + 全部页面文件的提交上限（C4 拒绝线）
        usage.commit_limit_bytes = static_cast<std::uint64_t>(status.ullTotalPageFile);
        usage.valid = true;
    }
#endif
    return usage;
}

}  // namespace runtime::device
