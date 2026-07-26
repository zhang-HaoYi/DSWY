#pragma once
#include <cstddef>
#include <string>

namespace runtime::memory {

// 内存令牌：绑定模块生命周期，提供预算控制
// 支持分层创建子令牌
class MemoryToken {
public:
    // 构造：使用名称和预算创建令牌
    MemoryToken(const char* name, size_t budget);

    // 创建子令牌（分层），预算从父令牌扣除
    MemoryToken create_child(const char* name, size_t budget);

    // 分配内存（在预算内），失败返回 nullptr
    void* allocate(size_t size, size_t alignment = alignof(std::max_align_t));
    // 释放内存，归还预算
    void  deallocate(void* ptr, size_t size);

    // 获取可读名称
    const char* name() const { return name_.c_str(); }
    // 获取总预算
    size_t budget() const { return budget_; }
    // 获取已分配量
    size_t allocated() const { return allocated_; }
    // 获取可用量 = budget - allocated
    size_t available() const { return budget_ - allocated_; }

    // 析构函数
    ~MemoryToken();

private:
    std::string name_;      // 可读名称
    size_t budget_;         // 总预算
    size_t allocated_ = 0;  // 已分配量
};

}  // namespace runtime::memory
