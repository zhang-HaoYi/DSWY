#pragma once

/**
 * @file ui_mode.h
 * @brief ai_cli 终端 UI 模式
 *
 * 提供交互式命令选择菜单和参数输入表单。
 * 当 ai_cli 无参数启动时进入此模式。
 */

#include <iostream>
#include <string>
#include <vector>
#include <chrono>
#include <algorithm>
#include <cstdlib>

// 终端 UI 核心
#include "../../include/UI/Terminal/terminal_ui.h"
#include "../../include/UI/Terminal/primitives.h"
#include "../../include/UI/Terminal/canvas.h"
#include "../../include/UI/Terminal/text_utils.h"
#include "../../include/UI/Terminal/color.h"

// 终端 UI 控件
#include "../../include/UI/Terminal/control/interactive_menu.h"
#include "../../include/UI/Terminal/control/text_input.h"

// ai_cli 命令模块
#include "cli_utils.h"
#include "bench_mode.h"
#include "train_mode.h"
#include "gpu_mode.h"
#include "yolov8_mode.h"
#include "chat_mode.h"
#include "commands/test_cmd.h"
#include "commands/train_cmd.h"
#include "commands/infer_cmd.h"
#include "commands/model_cmd.h"
#include "commands/image_cmd.h"
#include "commands/camera_cmd.h"

namespace ai_cli {

// 命名空间简化
namespace uiu = ui::terminal;
using std::chrono::steady_clock;

// ====================================================================
// 命令元数据定义
// ====================================================================

struct cmd_param_def {
    std::string name;           // "--layers"
    std::string flag;           // "layers"
    std::string type;           // "string" | "int" | "float" | "bool"
    std::string default_value;  // "784,256,10"
    std::string description;    // "网络层结构，逗号分隔"
};

struct cmd_def {
    std::string name;           // "bench"
    std::string display_name;   // "性能基准测试"
    std::string description;    // 详细描述
    std::string example;        // 使用示例
    std::vector<cmd_param_def> params;
};

// 全部 10 个命令的元数据表
static const std::vector<cmd_def> s_commands = {
    {
        "bench", "性能基准测试",
        "测量前向/反向传播吞吐量和延迟",
        "ai_cli bench --layers 784,256,10 --iterations 100 --batch-size 32",
        {
            {"--layers",      "layers",      "string", "784,256,10", "网络层结构，逗号分隔"},
            {"--iterations",  "iterations",   "int",    "100",        "迭代次数"},
            {"--batch-size",  "batch-size",   "int",    "32",         "批大小"},
            {"--backend",     "backend",      "string", "cpu",        "计算后端 (cpu/gpu)"},
            {"--warmup",      "warmup",       "int",    "10",         "预热次数"},
        }
    },
    {
        "train", "神经网络训练",
        "支持原生网络 / YOLOv8 / 配置文件训练",
        "ai_cli train --type mlp --dataset xor --epochs 1000 --layers 2,4,1",
        {
            {"--type",       "type",       "string", "mlp",      "训练类型: mlp, yolov8"},
            {"--dataset",    "dataset",    "string", "xor",     "数据集: xor, spiral, sin, circle"},
            {"--epochs",     "epochs",     "int",    "1000",    "训练轮数"},
            {"--layers",     "layers",     "string", "2,4,1",   "网络层结构"},
            {"--lr",         "lr",         "float",  "0.001",   "学习率"},
            {"--method",     "method",     "string", "sgd",     "优化方法: sgd, adam, rmsprop"},
            {"--num-cycles", "num-cycles", "int",    "3",       "循环次数"},
            {"--num-samples","num-samples","int",    "2000",    "总采样数"},
        }
    },
    {
        "gpu", "GPU 后端测试",
        "测试 GPU 后端功能：缓冲区、矩阵乘法、激活函数",
        "ai_cli gpu --size 4096 --warmup 10 --iterations 20",
        {
            {"--size",       "size",       "int",    "4096",    "矩阵大小"},
            {"--warmup",     "warmup",     "int",    "10",      "预热次数"},
            {"--iterations", "iterations", "int",    "20",      "迭代次数"},
        }
    },
    {
        "yolov8", "YOLOv8 兼容层测试",
        "测试 YOLOv8 模型的推理和训练功能",
        "ai_cli yolov8 --task infer --model best.pt --source test.jpg",
        {
            {"--task",   "task",   "string", "infer",     "任务: infer, train, val"},
            {"--model",  "model",  "string", "best.pt",   "模型文件"},
            {"--source", "source", "string", "test.jpg",  "输入源"},
            {"--device", "device", "string", "cpu",       "计算设备 (cpu/gpu)"},
        }
    },
    {
        "chat", "LLM 客户端对话",
        "与 LLM 模型进行对话交互",
        "ai_cli chat --model deepseek --prompt \"你好\" --max-tokens 2048",
        {
            {"--model",       "model",       "string", "deepseek", "模型名称"},
            {"--prompt",      "prompt",      "string", "",         "对话提示词"},
            {"--max-tokens",  "max-tokens",  "int",    "2048",     "最大生成长度"},
            {"--temperature", "temperature", "float",  "0.7",      "温度参数"},
        }
    },
    {
        "test", "综合测试",
        "运行神经网络和训练相关的全部测试",
        "ai_cli test --all --verbose",
        {
            {"--all",     "all",     "bool", "true", "运行全部测试"},
            {"--verbose", "verbose", "bool", "true", "详细输出"},
        }
    },
    {
        "infer", "模型推理",
        "使用训练好的模型进行推理（图片 / 视频）",
        "ai_cli infer --model model.bin --image test.jpg --output result.jpg",
        {
            {"--model",  "model",  "string", "model.bin",  "模型文件路径"},
            {"--image",  "image",  "string", "test.jpg",   "输入图片"},
            {"--output", "output", "string", "result.jpg", "输出路径"},
            {"--device", "device", "string", "cpu",        "计算设备"},
        }
    },
    {
        "model", "模型管理",
        "查看 / 导出 / 转换模型文件",
        "ai_cli model --info model.bin --export out.onnx --format onnx",
        {
            {"--info",   "info",   "string", "model.bin", "显示模型信息"},
            {"--export", "export", "string", "",          "导出路径"},
            {"--format", "format", "string", "onnx",      "导出格式"},
        }
    },
    {
        "image", "图像处理",
        "图像基本处理：加载、缩放、转换、灰度化",
        "ai_cli image --load test.jpg --resize 640,480 --save out.jpg",
        {
            {"--load",   "load",   "string", "test.jpg", "加载图片"},
            {"--resize", "resize", "string", "640,480",  "缩放尺寸"},
            {"--save",   "save",   "string", "out.jpg",  "保存路径"},
            {"--gray",   "gray",   "bool",   "false",    "转为灰度图"},
        }
    },
    {
        "camera", "相机操作",
        "打开摄像头进行实时预览或拍照",
        "ai_cli camera --device 0 --capture photo.jpg --preview true",
        {
            {"--device",  "device",  "int",    "0",          "相机设备号"},
            {"--capture", "capture", "string", "photo.jpg",  "拍照并保存"},
            {"--preview", "preview", "bool",   "true",       "实时预览"},
        }
    },
};

// ====================================================================
// 辅助函数
// ====================================================================

/// 从表单值构建命令行参数字符串向量
static std::vector<std::string> build_arg_vector(
    const std::vector<std::string>& param_values,
    const cmd_def& cmd)
{
    std::vector<std::string> args;
    for (size_t i = 0; i < cmd.params.size() && i < param_values.size(); ++i) {
        const auto& val = param_values[i];
        if (!val.empty() && val != cmd.params[i].default_value) {
            args.push_back(cmd.params[i].name);
            args.push_back(val);
        }
    }
    return args;
}

/// 等待用户按键后继续（使用 terminal_ui_manager 跨平台一致按键读取）
static void wait_for_any_key(uiu::terminal_ui_manager& ui_man) {
    std::cout << "\n按任意键返回菜单..." << std::flush;
    ui_man.enable_raw_mode();
    ui_man.read_key();
    ui_man.disable_raw_mode();
}

// ====================================================================
// 命令执行分发
// ====================================================================

/// 根据用户填写的参数执行指定命令（不管理 raw mode，由调用方负责）
static int dispatch_command(int cmd_idx, const std::vector<std::string>& param_values) {
    const auto& cmd = s_commands[cmd_idx];
    auto args = build_arg_vector(param_values, cmd);

    // 清屏并打印命令执行标题
    std::cout << ansi::clear_screen << ansi::cursor_home << ansi::reset;
    print_title(cmd.display_name);
    print_info(cmd.description);
    print_info(std::string(50, '='));

    int result = 0;

    if (cmd.name == "bench") {
        auto bench_args = parse_bench_args(args);
        result = run_bench(bench_args);
    } else if (cmd.name == "train") {
        auto train_args = parse_train_args_v2(args);
        result = run_train_v2(train_args);
    } else if (cmd.name == "gpu") {
        auto gpu_args = parse_gpu_args(args);
        result = run_gpu(gpu_args);
    } else if (cmd.name == "yolov8") {
        auto yolov8_args = parse_yolov8_args(args);
        result = run_yolov8(yolov8_args);
    } else if (cmd.name == "chat") {
        auto chat_args = parse_chat_args(args);
        result = run_chat(chat_args);
    } else if (cmd.name == "test") {
        // test 需要 argc/argv 格式
        std::vector<const char*> cargv;
        cargv.push_back("test");
        for (const auto& a : args) cargv.push_back(a.c_str());
        int cargc = static_cast<int>(cargv.size());
        auto test_args = parse_test_args(cargc, const_cast<char**>(cargv.data()), 1);
        result = run_test(test_args);
    } else if (cmd.name == "infer") {
        auto infer_args = parse_infer_args(args);
        result = run_infer(infer_args);
    } else if (cmd.name == "model") {
        auto model_args = parse_model_args(args);
        result = run_model(model_args);
    } else if (cmd.name == "image") {
        auto image_args = parse_image_args(args);
        result = run_image(image_args);
    } else if (cmd.name == "camera") {
        auto camera_args = parse_camera_args(args);
        result = run_camera(camera_args);
    } else {
        print_error(std::string("未知命令: ") + cmd.name);
        result = -1;
    }

    print_info("退出代码: " + std::to_string(result));
    return result;
}

// ====================================================================
// 参数输入表单
// ====================================================================

/// 显示命令的参数填写表单，用户确认后执行命令，完成后返回主菜单
static int run_param_form(int cmd_idx) {
    auto& ui_man = uiu::terminal_ui_manager::instance();
    const auto& cmd = s_commands[cmd_idx];

    ui_man.initialize({});
    if (!ui_man.enable_raw_mode()) {
        std::cerr << "[ui_mode] 无法启用原始模式" << std::endl;
        return -1;
    }

    int tw = ui_man.get_terminal_width();
    int th = ui_man.get_terminal_height();

    // 布局参数
    const int input_w  = std::min(50, std::max(16, tw - 26));
    const int name_w   = 14;   // "--layers" 等参数字段宽度
    const int label_w  = 20;   // 参数名 + 类型提示总宽度
    const int y_start  = 4;
    const int n_params = static_cast<int>(cmd.params.size());
    const int n_focuses = n_params + 2; // 参数 + [运行] + [取消]

    // 创建 text_input 控件（每个参数一个，无边框）
    std::vector<uiu::text_input> inputs;
    for (int i = 0; i < n_params; ++i) {
        uiu::text_input_config tc;
        tc.initial_value = cmd.params[i].default_value;
        tc.placeholder   = cmd.params[i].default_value;
        tc.show_border   = false;
        tc.foreground    = uiu::colors::opencode::fg;
        tc.background    = uiu::colors::opencode::bg;
        // 文本输入区放在边框内部 (bx + 1, y + 1), 宽度扣除左右边框占位
        int bx = 4 + label_w;
        inputs.emplace_back(
            uiu::rect{ bx + 1, y_start + i * 2 + 1, input_w - 2, 1 },
            tc
        );
    }

    int focus = 0;      // 焦点位置
    bool running = true;
    bool cmd_executed = false;
    auto last_blink = steady_clock::now();
    bool cursor_visible = true;

    while (running) {
        // 光标闪烁 (500ms)
        auto now = steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_blink).count() >= 500) {
            cursor_visible = !cursor_visible;
            last_blink = now;
        }

        // ----- 绘制表单 -----
        uiu::canvas cvs(tw, th);
        cvs.clear(uiu::colors::opencode::bg);

        // 主外边框（无内边距，全屏尺寸）
        cvs.draw_border(uiu::rect{0, 0, tw, th}, uiu::border_style::rounded,
                        uiu::colors::opencode::border, uiu::colors::opencode::bg);

        // 标题行
        std::string title_str = cmd.display_name + " (" + cmd.name + ")";
        cvs.draw_text(4, 0, uiu::text_utils::to_utf32(title_str),
                      uiu::colors::opencode::title, uiu::colors::opencode::bg);

        // 分隔线
        cvs.draw_horizontal_line(1, 4, tw - 6, U'─',
                                 uiu::colors::opencode::dim, uiu::colors::opencode::bg);

        // 命令描述
        cvs.draw_text(4, 2, uiu::text_utils::to_utf32(cmd.description),
                      uiu::colors::opencode::dim, uiu::colors::opencode::bg);

        // 示例
        cvs.draw_text(4, 3, uiu::text_utils::to_utf32("示例: " + cmd.example),
                      uiu::colors::opencode::dim, uiu::colors::opencode::bg);

        // ----- 绘制每个参数行 -----
        for (int i = 0; i < n_params; ++i) {
            int y = y_start + i * 2;
            if (y > th - 7) break;

            bool is_focused = (i == focus);
            uiu::terminal_color name_col = is_focused ? uiu::colors::opencode::accent : uiu::colors::opencode::fg;
            uiu::terminal_color border_col = is_focused ? uiu::colors::opencode::accent : uiu::colors::opencode::border;

            // 参数名
            cvs.draw_text(4, y, uiu::text_utils::to_utf32(cmd.params[i].name),
                          name_col, uiu::colors::opencode::bg);

            // 类型标记
            std::string type_str = "[" + cmd.params[i].type + "]";
            cvs.draw_text(4 + name_w, y, uiu::text_utils::to_utf32(type_str),
                          uiu::colors::opencode::dim, uiu::colors::opencode::bg);

            // ---- 参数输入框的边框 ----
            int bx = 4 + label_w;
            int bw = input_w;

            // 上边框
            cvs.set_cell(bx, y, uiu::cell{U'┌', border_col, uiu::colors::opencode::bg});
            for (int cx = bx + 1; cx < bx + bw - 1; ++cx)
                cvs.set_cell(cx, y, uiu::cell{U'─', border_col, uiu::colors::opencode::bg});
            cvs.set_cell(bx + bw - 1, y, uiu::cell{U'┐', border_col, uiu::colors::opencode::bg});

            // 中间行（文本输入区）
            cvs.set_cell(bx, y + 1, uiu::cell{U'│', border_col, uiu::colors::opencode::bg});
            for (int cx = bx + 1; cx < bx + bw - 1; ++cx)
                cvs.set_cell(cx, y + 1, uiu::cell{U' ', uiu::colors::opencode::fg, uiu::colors::opencode::bg});
            cvs.set_cell(bx + bw - 1, y + 1, uiu::cell{U'│', border_col, uiu::colors::opencode::bg});

            // 下边框
            cvs.set_cell(bx, y + 2, uiu::cell{U'└', border_col, uiu::colors::opencode::bg});
            for (int cx = bx + 1; cx < bx + bw - 1; ++cx)
                cvs.set_cell(cx, y + 2, uiu::cell{U'─', border_col, uiu::colors::opencode::bg});
            cvs.set_cell(bx + bw - 1, y + 2, uiu::cell{U'┘', border_col, uiu::colors::opencode::bg});

            // 渲染 text_input
            inputs[i].set_cursor_visible(is_focused && cursor_visible);
            inputs[i].render(cvs);

            // 描述（放在边框右侧）
            if (!cmd.params[i].description.empty()) {
                cvs.draw_text(bx + bw + 1, y + 1,
                              uiu::text_utils::to_utf32(cmd.params[i].description),
                              uiu::colors::opencode::dim, uiu::colors::opencode::bg);
            }
        }

        // ----- 底部按钮 -----
        int btn_y = y_start + n_params * 2 + 1;
        if (btn_y < th - 5) { /* 够空间 */ }
        else { btn_y = th - 5; }

        int btn_w = 14;
        int btn_gap = 8;
        int total_btn_w = btn_w * 2 + btn_gap;
        int btn_start_x = (tw - total_btn_w) / 2;
        if (btn_start_x < 4) btn_start_x = 4;

        bool run_focus = (focus == n_params);
        bool cancel_focus = (focus == n_params + 1);

        // [运行] 按钮
        uiu::rect run_btn_rect{ btn_start_x, btn_y, btn_w, 3 };
        if (run_focus) {
            // 高亮填充
            for (int row = btn_y; row < btn_y + 3; ++row)
                for (int col = btn_start_x; col < btn_start_x + btn_w; ++col)
                    cvs.set_cell(col, row, uiu::cell{U' ', uiu::colors::opencode::accent, uiu::colors::opencode::accent});
            cvs.draw_text(btn_start_x + 3, btn_y + 1, U"▶ 运行",
                          uiu::colors::opencode::bg, uiu::colors::opencode::accent);
        } else {
            uiu::primitives::draw_button(cvs, run_btn_rect, "▶ 运行",
                uiu::colors::opencode::fg, uiu::colors::opencode::bg, false);
        }

        // [取消] 按钮
        uiu::rect cancel_btn_rect{ btn_start_x + btn_w + btn_gap, btn_y, btn_w, 3 };
        if (cancel_focus) {
            for (int row = btn_y; row < btn_y + 3; ++row)
                for (int col = btn_start_x + btn_w + btn_gap; col < btn_start_x + total_btn_w; ++col)
                    cvs.set_cell(col, row, uiu::cell{U' ', uiu::colors::opencode::accent, uiu::colors::opencode::accent});
            cvs.draw_text(btn_start_x + btn_w + btn_gap + 3, btn_y + 1, U"◀ 取消",
                          uiu::colors::opencode::bg, uiu::colors::opencode::accent);
        } else {
            uiu::primitives::draw_button(cvs, cancel_btn_rect, "◀ 取消",
                uiu::colors::opencode::fg, uiu::colors::opencode::bg, false);
        }

        // ----- 底部操作提示 -----
        std::string footer_str = "Tab / ↑↓ 切换焦点  Enter 确认  Esc 取消";
        int footer_x = (tw - static_cast<int>(footer_str.size())) / 2;
        if (footer_x < 2) footer_x = 2;
        cvs.draw_text(footer_x, th - 2, uiu::text_utils::to_utf32(footer_str),
                      uiu::colors::opencode::dim, uiu::colors::opencode::bg);

        // 渲染画布到终端
        cvs.render_at(0, 0);
        std::cout.flush();

        // ----- 按键处理 -----
        int key = ui_man.read_key();
        cursor_visible = true;
        last_blink = steady_clock::now();

        // Esc → 取消
        if (key == ui::interactive_menu::KEY_ESC) {
            running = false;
            break;
        }

        // Tab / Down → 下一个焦点（LEFT/RIGHT 留给 text_input 内部光标移动）
        if (key == '\t' || key == ui::interactive_menu::KEY_DOWN) {
            focus = (focus + 1) % n_focuses;
            continue;
        }

        // Up → 上一个焦点
        if (key == ui::interactive_menu::KEY_UP) {
            focus = (focus - 1 + n_focuses) % n_focuses;
            continue;
        }

        // Enter
        if (key == '\r' || key == '\n' || key == ui::interactive_menu::KEY_ENTER) {
            if (focus == n_params) {
                // [运行]
                cmd_executed = true;
                running = false;
            } else if (focus == n_params + 1) {
                // [取消]
                running = false;
            } else {
                // 在参数上按 Enter → 跳转到 [运行] 按钮
                focus = n_params;
            }
            continue;
        }

        // 其他按键转发到当前 text_input
        if (focus >= 0 && focus < n_params) {
            inputs[focus].handle_key(key);
        }
    }

    ui_man.disable_raw_mode();

    // 执行命令
    if (cmd_executed) {
        std::vector<std::string> values;
        values.reserve(inputs.size());
        for (auto& inp : inputs)
            values.push_back(inp.get_text());

        dispatch_command(cmd_idx, values);

        // 等待按键返回菜单
        wait_for_any_key(ui_man);
        return 0;
    }

    return -1; // 取消
}

// ====================================================================
// 主菜单 (interactive_menu)
// ====================================================================

/// 显示命令选择主菜单，返回用户选中的命令索引
static ui::menu_result run_main_menu() {
    auto& ui_man = uiu::terminal_ui_manager::instance();
    ui_man.initialize({});

    // 构建菜单项
    std::vector<ui::menu_item> items;
    for (size_t i = 0; i < s_commands.size(); ++i) {
        const auto& cmd = s_commands[i];
        items.emplace_back(
            static_cast<int>(i),
            cmd.name + "    " + cmd.display_name,
            cmd.description
        );
    }

    // 创建并运行交互菜单（按 q / Esc 退出）
    ui::interactive_menu menu;
    menu.set_title("ai_cli — AI 统一命令行工具");
    menu.set_subtitle("请选择要运行的命令（方向键导航，Enter 确认参数）");
    menu.set_footer("↑↓ 选择 | Enter 确认参数 | q/Esc 退出");
    menu.set_background_color(uiu::colors::opencode::bg);
    for (auto& item : items)
        menu.add_item(item);

    return menu.run();
}

// ====================================================================
// UI 入口
// ====================================================================

/// ai_cli UI 模式入口（当 argc < 2 时调用）
int run_ui(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    // 清屏，菜单内部会用 set_background_color 设置背景
    std::cout << ansi::clear_screen << ansi::cursor_home << ansi::reset;

    while (true) {
        auto result = run_main_menu();

        if (result.action == ui::menu_action::cancelled) {
            // 用户按 q / Esc 退出
            break;
        }

        if (result.selected_id < 0 || result.selected_id >= static_cast<int>(s_commands.size())) {
            continue;
        }

        // 进入参数表单（执行后返回此处循环）
        run_param_form(result.selected_id);
    }

    // 恢复终端并显示退出信息
    std::cout << ansi::reset << ansi::clear_screen << ansi::cursor_home;
    print_info("感谢使用 ai_cli!");
    return 0;
}

} // namespace ai_cli
