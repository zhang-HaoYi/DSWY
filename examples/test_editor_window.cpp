// VSCode 风格文本编辑器窗口示例
// 测试 SDL2、OpenGL、DirectX12 三种渲染后端
// 展示完整的窗口创建、事件处理、UI渲染流程

#define WIN32_LEAN_AND_MEAN
#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif

#include "UI/Window/adapter/sdl2_window_adapter.h"
#include "UI/Window/control/model/text_editor.h"
#include "UI/Window/core/font_manager.h"
#include "message/print.hpp"
#include <iostream>
#include <string>
#include <memory>

// 示例 C++ 代码（用于演示语法高亮）
const char* SAMPLE_CODE = R"(// VSCode 风格文本编辑器示例
// 演示 C++ 语法高亮功能

#include <iostream>
#include <vector>
#include <string>

namespace editor {

// 定义颜色结构体
struct Color {
    unsigned char r, g, b, a;
    
    Color(unsigned char red, unsigned char green, unsigned char blue, unsigned char alpha = 255)
        : r(red), g(green), b(blue), a(alpha) {}
    
    static Color from_hex(unsigned int hex) {
        return Color(
            (hex >> 16) & 0xFF,
            (hex >> 8) & 0xFF,
            hex & 0xFF,
            255
        );
    }
};

// 文本编辑器类
class TextEditor {
public:
    TextEditor() : cursor_line_(0), cursor_column_(0) {}
    
    void set_text(const std::string& text) {
        lines_.clear();
        std::string current;
        for (char c : text) {
            if (c == '\n') {
                lines_.push_back(current);
                current.clear();
            } else {
                current += c;
            }
        }
        lines_.push_back(current);
    }
    
    void render() {
        for (size_t i = 0; i < lines_.size(); ++i) {
            int line_num = static_cast<int>(i + 1);
            draw_line(line_num, lines_[i]);
        }
    }
    
private:
    std::vector<std::string> lines_;
    int cursor_line_;
    int cursor_column_;
    
    void draw_line(int num, const std::string& text) {
        std::cout << num << ": " << text << std::endl;
    }
};

} // namespace editor

int main() {
    editor::TextEditor editor;
    editor.set_text("Hello, World!\nThis is a test.");
    editor.render();
    return 0;
}
)";

// 后端类型枚举
enum class backend_type {
    sdl2,
    opengl,
    directx12
};

// 后端类型转字符串
std::string backend_to_string(backend_type type) {
    switch (type) {
        case backend_type::sdl2: return "SDL2";
        case backend_type::opengl: return "OpenGL";
        case backend_type::directx12: return "DirectX12";
        default: return "Unknown";
    }
}

// 创建窗口并运行编辑器
int run_editor_window(backend_type backend) {
    print(MES::_inf, "创建 VSCode 风格文本编辑器窗口");
    print(MES::_inf, "后端: " + backend_to_string(backend));
    
    // 选择渲染后端
    win::backend_rendering render_backend = win::backend_rendering::sdl2;
    switch (backend) {
        case backend_type::sdl2:
            render_backend = win::backend_rendering::sdl2;
            break;
        case backend_type::opengl:
            render_backend = win::backend_rendering::opengl;
            break;
        case backend_type::directx12:
            render_backend = win::backend_rendering::directx12;
            break;
    }
    
    // 创建 SDL2 窗口
    std::unique_ptr<sdl2::window> window;
    try {
        window = std::make_unique<sdl2::window>(
            "VSCode 风格文本编辑器 - " + backend_to_string(backend) + " 后端",
            1200, 800,
            SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
            SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE,
            render_backend
        );
    } catch (const std::exception& e) {
        print(MES::_err, std::string("创建窗口失败: ") + e.what());
        return -1;
    }
    
    // 创建窗口适配器
    auto adapter = ui::create_sdl2_adapter(window.get(), false);
    if (!adapter) {
        print(MES::_err, "创建窗口适配器失败");
        return -1;
    }
    
    // 初始化适配器
    ui::ui_window_adapter_config config;
    
    if (!adapter->initialize(config)) {
        print(MES::_err, "初始化窗口适配器失败");
        return -1;
    }
    
    print(MES::_inf, "窗口适配器初始化成功");
    
    // 获取 UI 上下文
    auto* ui_ctx = adapter->get_ui_context();
    if (!ui_ctx) {
        print(MES::_err, "获取 UI 上下文失败");
        return -1;
    }
    
    // 设置字体管理器设备
    auto* device = ui_ctx->get_device();
    if (device) {
        ui::font_manager::instance().set_device(device);
        print(MES::_inf, "字体管理器初始化成功");
    }
    
    // 创建文本编辑器控件
    ui::control::text_editor editor;
    ui::control::editor_theme theme;
    
    // 设置编辑器主题
    theme.font_size = 14;
    theme.line_height = 22;
    theme.gutter_width = 60;
    theme.font_family = "Consolas";
    editor.set_theme(theme);
    
    // 设置编辑器内容
    editor.set_text(SAMPLE_CODE);
    
    // 设置编辑器边界（填充整个窗口客户区）
    int width = adapter->get_width();
    int height = adapter->get_height();
    editor.set_bounds(ui::rect(0, 0, width, height));
    
    print(MES::_inf, "文本编辑器创建成功");
    print(MES::_inf, "窗口大小: " + std::to_string(width) + "x" + std::to_string(height));
    
    // 获取事件分发器
    auto* dispatcher = window->get_event_dispatcher();
    bool running = true;
    
    // 窗口关闭事件
    dispatcher->on_window_close([&running]([[maybe_unused]] win::window_close_event& e) {
        print(MES::_inf, "窗口关闭事件");
        running = false;
    });
    
    // 退出事件
    dispatcher->on_quit([&running]([[maybe_unused]] win::quit_event& e) {
        print(MES::_inf, "退出事件");
        running = false;
    });
    
    // 窗口大小变更事件
    dispatcher->on_window_resize([&editor, &adapter]([[maybe_unused]] win::window_resize_event& e) {
        int w = adapter->get_width();
        int h = adapter->get_height();
        editor.set_bounds(ui::rect(0, 0, w, h));
        print(MES::_inf, "窗口大小变更: " + std::to_string(w) + "x" + std::to_string(h));
    });
    
    print(MES::_inf, "开始主循环，按 ESC 或关闭窗口退出");
    
    // 主循环
    while (running) {
        // 处理事件
        window->process_events();
        
        // 检查 ESC 键退出
        const Uint8* state = SDL_GetKeyboardState(nullptr);
        if (state[SDL_SCANCODE_ESCAPE]) {
            print(MES::_inf, "ESC 键按下，退出");
            running = false;
            break;
        }
        
        // 开始帧
        adapter->begin_frame();
        
        // 获取渲染器并渲染编辑器
        auto* renderer = ui_ctx->get_renderer();
        if (renderer) {
            editor.render(renderer);
        }
        
        // 结束帧
        adapter->end_frame();
        
        // 呈现
        adapter->render_ui();
        
        // 短暂延迟，避免 CPU 占用过高
        SDL_Delay(1);
    }
    
    // 清理资源（按正确顺序释放）
    // 1. 先清理编辑器（释放字体引用）
    editor.set_text("");
    
    // 2. 清理字体管理器
    ui::font_manager::instance().clear();
    
    // 3. 关闭窗口适配器
    adapter->shutdown();
    
    print(MES::_inf, "编辑器窗口已关闭");
    return 0;
}

// 主函数
int main(int argc, char* argv[]) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "VSCode 风格文本编辑器 - 多后端测试");
    print(MES::_inf, "========================================");
    
    // 解析命令行参数选择后端
    backend_type backend = backend_type::sdl2;  // 默认 SDL2
    
    if (argc > 1) {
        std::string arg = argv[1];
        if (arg == "sdl2" || arg == "-sdl2") {
            backend = backend_type::sdl2;
        } else if (arg == "opengl" || arg == "-opengl" || arg == "gl") {
            backend = backend_type::opengl;
        } else if (arg == "directx12" || arg == "-directx12" || arg == "dx12") {
            backend = backend_type::directx12;
        } else if (arg == "help" || arg == "-h" || arg == "--help") {
            std::cout << "\n用法: " << argv[0] << " [后端类型]\n";
            std::cout << "\n可选后端:\n";
            std::cout << "  sdl2       - SDL2 渲染后端（默认）\n";
            std::cout << "  opengl     - OpenGL 渲染后端\n";
            std::cout << "  directx12  - DirectX12 渲染后端（仅 Windows）\n";
            std::cout << "\n操作说明:\n";
            std::cout << "  ESC        - 退出程序\n";
            std::cout << "  鼠标滚轮   - 滚动文本\n";
            std::cout << "  方向键     - 移动光标\n";
            return 0;
        }
    }
    
    print(MES::_inf, "选择后端: " + backend_to_string(backend));
    print(MES::_inf, "提示: 使用命令行参数 sdl2/opengl/directx12 切换后端");
    
    // 运行编辑器
    int result = run_editor_window(backend);
    
    print(MES::_inf, "程序退出，返回码: " + std::to_string(result));
    return result;
}
