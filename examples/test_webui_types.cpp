#include <cassert>
#include <iostream>
#include "rhi/webui/core/webui_types.h"

void test_handle_creation() {
    rhi::webui::buffer_handle h1;
    assert(!h1.is_valid());
    assert(h1.id() == 0);
    
    rhi::webui::buffer_handle h2(42);
    assert(h2.is_valid());
    assert(h2.id() == 42);
    
    rhi::webui::buffer_handle h3(42);
    assert(h2 == h3);
    
    // 不同类型的 handle 是独立的，不能直接比较
    // 这是类型安全的设计
    rhi::webui::texture_handle h4(42);
    assert(h4.is_valid());
    assert(h4.id() == 42);
    
    std::cout << "test_handle_creation PASSED" << std::endl;
}

void test_handle_comparison() {
    rhi::webui::buffer_handle h1(1);
    rhi::webui::buffer_handle h2(2);
    assert(h1 < h2);
    
    std::cout << "test_handle_comparison PASSED" << std::endl;
}

int main() {
    test_handle_creation();
    test_handle_comparison();
    std::cout << "All type tests PASSED" << std::endl;
    return 0;
}
