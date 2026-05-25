// UI SDL2 后端测试
// 验证 SDL2 后端注册和基本功能

#include "UI/Window/core/ui_core.h"
#include "UI/Window/backend/backend_registry.h"
#include "message/print.hpp"
#include <iostream>

int main() {
    print(MES::_inf, "UI SDL2 后端测试");

    std::cout << "检查 SDL2 后端注册状态..." << std::endl;
    bool registered = ui::ui_backend_registry::instance().is_backend_registered(ui::ui_backend_type::sdl2);
    std::cout << "SDL2 后端已注册: " << (registered ? "是" : "否") << std::endl;

    if (registered) {
        std::cout << "SDL2 后端可用" << std::endl;
        std::cout << "尝试创建 SDL2 上下文..." << std::endl;
        try {
            auto ctx = ui::ui_backend_registry::instance().create_context(ui::ui_backend_type::sdl2);
            if (ctx) {
                std::cout << "SDL2 上下文创建成功" << std::endl;
                std::cout << "后端类型: " << static_cast<int>(ctx->get_backend_type()) << std::endl;
            } else {
                print(MES::_err, "SDL2 上下文创建失败");
            }
        } catch (const std::exception& e) {
            print(MES::_err, std::string("创建 SDL2 上下文时发生异常: ") + e.what());
        }
    } else {
        print(MES::_log, "SDL2 后端未注册，请检查 mylib_ui_sdl2 是否正确链接");
    }

    print(MES::_inf, "测试完成");
    return 0;
}
