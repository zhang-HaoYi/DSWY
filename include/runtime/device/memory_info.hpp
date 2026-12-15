// memory_info.hpp - 系统内存可用量查询接口
//
// 说明：
//   提供整机物理内存容量与当前可用量的单一取数口。Windows 下由
//   GlobalMemoryStatusEx 实现；其它平台接口保留但 valid=false，调用方应据此
//   降级处理（不抛异常、不崩溃）。
//
// 依赖：仅标准库 + config.hpp；无第三方依赖。

#pragma once

#include "config.hpp"

#include <cstdint>

namespace runtime::device {

// 系统物理内存快照
struct memory_usage {
    std::uint64_t total_bytes = 0;      // 物理内存总量（字节）
    std::uint64_t available_bytes = 0;  // 当前可用物理内存（字节）
    // 提交上限（字节）：物理内存 + 页面文件的总提交额度，Windows 取
    // GlobalMemoryStatusEx 的 ullTotalPageFile（它本身就是物理+页面文件之和）；
    // 非 Windows 平台为 0 表示未知，调用方应跳过提交上限判定。
    std::uint64_t commit_limit_bytes = 0;
    bool valid = false;                 // 查询是否成功（失败/不支持为 false）
};

// 查询系统内存可用量；Windows 下经 GlobalMemoryStatusEx 实现。
// 失败时返回 valid=false、各字节数为 0 的快照。
MYLIB_API memory_usage query_memory_usage();

}  // namespace runtime::device
