// UI 模块核心接口测试
// 验证 UI 核心类型和后端注册机制

#include "UI/Window/core/ui_core.h"
#include "UI/Window/backend/backend_registry.h"
#include "message/print.hpp"
#include <iostream>

int main() {
    print(MES::_inf, "UI 模块核心接口测试");

    std::cout << "UI 版本: " << ui::get_version_string() << std::endl;

    std::cout << "测试 UI 类型定义..." << std::endl;
    ui::point p1(10, 20);
    ui::point p2(5, 5);
    ui::point p3 = p1 + p2;
    std::cout << "点运算测试: (" << p1.x << ", " << p1.y << ") + ("
              << p2.x << ", " << p2.y << ") = (" << p3.x << ", " << p3.y << ")" << std::endl;

    ui::rect r(0, 0, 100, 50);
    std::cout << "矩形测试: 位置(" << r.x << ", " << r.y << "), 尺寸("
              << r.width << " x " << r.height << ")" << std::endl;
    std::cout << "矩形包含点(50, 25): " << (r.contains(50, 25) ? "是" : "否") << std::endl;
    std::cout << "矩形包含点(150, 25): " << (r.contains(150, 25) ? "是" : "否") << std::endl;

    ui::color c = ui::color::from_hex(0xFF5733FF);
    std::cout << "颜色测试: R=" << (int)c.r << ", G=" << (int)c.g
              << ", B=" << (int)c.b << ", A=" << (int)c.a << std::endl;

    std::cout << "测试后端注册表..." << std::endl;
    auto registered_types = ui::ui_backend_registry::instance().get_registered_types();
    std::cout << "已注册后端数量: " << registered_types.size() << std::endl;

    for (auto type : registered_types) {
        const char* type_name = "unknown";
        switch (type) {
            case ui::ui_backend_type::sdl2: type_name = "SDL2"; break;
            case ui::ui_backend_type::opengl: type_name = "OpenGL/RHI"; break;
            case ui::ui_backend_type::vulkan: type_name = "Vulkan"; break;
            case ui::ui_backend_type::webui: type_name = "WebUI"; break;
            default: break;
        }
        std::cout << "  - 后端: " << type_name << std::endl;
    }

    print(MES::_inf, "测试完成");
    return 0;
}
