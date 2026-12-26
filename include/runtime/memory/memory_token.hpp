#pragma once

#include "../../config.hpp"
#include <cstddef>
#include <string>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace runtime::memory {

// 内存令牌：绑定模块生命周期，提供预算控制
// 支持分层创建子令牌
// 线程安全：所有公开方法都使用互斥锁保护
class DSWY_API MemoryToken {
public:
    // 构造：使用名称和预算创建令牌
    MemoryToken(const char* name, size_t budget);

    // 移动构造函数
    MemoryToken(MemoryToken&& other) noexcept;

    // 移动赋值运算符
    MemoryToken& operator=(MemoryToken&& other) noexcept;

    // 禁止拷贝
    MemoryToken(const MemoryToken&) = delete;
    MemoryToken& operator=(const MemoryToken&) = delete;

    // 创建子令牌（分层），预算从父令牌扣除
    MemoryToken create_child(const char* name, size_t budget);

    // 扩容预算（不缩容），空间不够时自动向父令牌请求
    bool expand_budget(size_t extra);

    // 分配内存（在预算内），失败返回 nullptr
    void* allocate(size_t size, size_t alignment = alignof(std::max_align_t));
    // 释放内存，归还预算
    void  deallocate(void* ptr, size_t size);

    // 获取可读名称
    const char* name() const { return name_.c_str(); }
    // 获取总预算
    size_t budget() const { return budget_; }
    // 获取已分配量（线程安全快照）
    size_t allocated() const;
    // 获取可用量 = budget - allocated
    size_t available() const;

    // 析构函数
    ~MemoryToken();

private:
    // 供子令牌调用，归还预算
    void reclaim_budget(size_t amount);
    // 供子令牌调用，请求更多预算（级联向上）
    bool give_budget_to(size_t extra);

    std::string name_;              // 可读名称
    size_t budget_;                 // 总预算
    size_t allocated_ = 0;          // 已分配量
    std::unique_ptr<std::mutex> mtx_;  // 保护 allocated_ 的互斥锁
    MemoryToken* parent_ = nullptr;    // 父令牌指针（非拥有）
    std::unordered_map<void*, size_t> live_allocs_;  // 活跃分配跟踪
};

}  // namespace runtime::memory
