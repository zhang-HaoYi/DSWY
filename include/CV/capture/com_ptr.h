/**
 * @file com_ptr.h
 * @brief RAII COM 智能指针
 *
 * 轻量级 COM 指针包装，提供自动 Release，支持 move 语义。
 * 仅在 Windows 平台下可用。
 */

#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 命名空间）
// ==============================================================================


#ifdef _WIN32
#include <d3d11.h>
#include <dxgi1_2.h>

namespace CV::capture {

template<typename T>
struct ComPtr {
    T* ptr = nullptr;

    ComPtr() = default;
    ~ComPtr() { if (ptr) ptr->Release(); }

    // 禁止拷贝
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;

    // 移动语义
    ComPtr(ComPtr&& o) noexcept : ptr(o.ptr) { o.ptr = nullptr; }
    ComPtr& operator=(ComPtr&& o) noexcept {
        if (this != &o) {
            if (ptr) ptr->Release();
            ptr = o.ptr;
            o.ptr = nullptr;
        }
        return *this;
    }

    // 取地址（用于 COM 输出参数 &ptr）
    T** operator&() { return &ptr; }

    T* get() const { return ptr; }
    T* operator->() const { return ptr; }
    explicit operator bool() const { return ptr != nullptr; }

    // 释放当前指针并置空
    void reset() {
        if (ptr) { ptr->Release(); ptr = nullptr; }
    }
};

} // namespace CV::capture
#endif // _WIN32
