#include <cassert>
#include <iostream>
#include <string>
#include "rhi/webui/core/resource_manager.h"

void test_register_resource() {
    rhi::webui::resource_manager mgr;
    
    uint32_t id1 = mgr.register_resource(rhi::webui::resource_type::buffer, "test buffer");
    assert(id1 == 1);
    assert(mgr.get_resource_count() == 1);
    
    uint32_t id2 = mgr.register_resource(rhi::webui::resource_type::texture, "test texture");
    assert(id2 == 2);
    assert(mgr.get_resource_count() == 2);
    
    std::cout << "test_register_resource PASSED" << std::endl;
}

void test_unregister_resource() {
    rhi::webui::resource_manager mgr;
    
    uint32_t id = mgr.register_resource(rhi::webui::resource_type::buffer);
    assert(mgr.is_resource_valid(id));
    
    mgr.unregister_resource(id);
    assert(!mgr.is_resource_valid(id));
    assert(mgr.get_resource_count() == 0);
    
    std::cout << "test_unregister_resource PASSED" << std::endl;
}

void test_get_resource() {
    rhi::webui::resource_manager mgr;
    
    uint32_t id = mgr.register_resource(rhi::webui::resource_type::shader, "vertex shader");
    auto info = mgr.get_resource(id);
    
    assert(info.id == id);
    assert(info.type == rhi::webui::resource_type::shader);
    assert(info.description == "vertex shader");
    
    std::cout << "test_get_resource PASSED" << std::endl;
}

void test_clear() {
    rhi::webui::resource_manager mgr;
    
    mgr.register_resource(rhi::webui::resource_type::buffer);
    mgr.register_resource(rhi::webui::resource_type::texture);
    assert(mgr.get_resource_count() == 2);
    
    mgr.clear();
    assert(mgr.get_resource_count() == 0);
    
    std::cout << "test_clear PASSED" << std::endl;
}

int main() {
    test_register_resource();
    test_unregister_resource();
    test_get_resource();
    test_clear();
    std::cout << "All resource manager tests PASSED" << std::endl;
    return 0;
}
