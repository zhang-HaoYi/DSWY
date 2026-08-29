// selectors.cpp - 终端交互选择器实现
//
// 使用 ui::interactive_menu 弹出全屏菜单，自动发现可选项供用户选择。
// 模型目录扫描、摄像头试开均在本地完成，用户仅需方向键/回车确认。

#include "selectors.h"

#include <opencv2/opencv.hpp>

#include <filesystem>
#include <algorithm>

#include "UI/Terminal/control/interactive_menu.h"
#include "message/print.hpp"

namespace fs = std::filesystem;

namespace yolov8_demo {

namespace {

// 模型文件候选扩展名（黑盒推理层可识别 .onnx 魔数 / yolov8 型 JSON）。
// 优先级：ONNX > JSON > PT（.pt 可能是不可加载的 torch 权重，last 保险）
constexpr const char* kModelExts[] = {".onnx", ".json", ".pt"};

// 便捷：构造带标题的交互菜单
ui::interactive_menu make_menu(const std::string& title, const std::string& footer) {
    ui::interactive_menu menu;
    menu.set_title(title);
    menu.set_footer(footer);
    return menu;
}

// 运行 interactive_menu 弹出选择，返回选中项的 id（-1 表示取消）
int run_menu(ui::interactive_menu& menu) {
    auto r = menu.run();
    if (r.action == ui::menu_action::selected) return r.selected_id;
    return -1;
}

} // namespace

// ======================= 模型选择 =======================

namespace {

// 目录内是否直接含可识别模型文件（.pt/.json/.onnx）
bool has_model_file(const fs::path& dir) {
    std::error_code ec;
    if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) return false;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (ec) return false;
        if (!entry.is_regular_file()) continue;
        auto ext = entry.path().extension().string();
        for (const auto* e : kModelExts) {
            if (ext == e) return true;
        }
    }
    return false;
}

// 递归收集所有"直接含可识别模型文件"的目录，输出相对于 models_dir 的路径
void collect_model_dirs(const fs::path& dir, const std::string& rel_parent,
                        std::vector<std::string>& out) {
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (ec) break;
        if (!entry.is_directory()) continue;
        auto name = entry.path().filename().string();
        if (name.empty() || name[0] == '.') continue; // 隐藏/系统目录
        std::string rel = rel_parent.empty() ? name : (rel_parent + "/" + name);
        if (has_model_file(entry.path())) out.push_back(rel);
        collect_model_dirs(entry.path(), rel, out); // 继续深入子目录
    }
}

} // namespace

std::vector<std::string> list_model_names(const std::string& models_dir) {
    std::vector<std::string> names;
    std::error_code ec;
    if (!fs::exists(models_dir, ec)) return {};
    // 递归收集嵌套目录下的模型（如 res/models/models/yolov8n_fruits）
    collect_model_dirs(models_dir, "", names);
    std::sort(names.begin(), names.end());
    return names;
}

std::string locate_model_file(const std::string& model_dir_abs) {
    std::error_code ec;
    if (!fs::exists(model_dir_abs, ec) || !fs::is_directory(model_dir_abs, ec)) return {};

    // 优先：与目录同名的模型文件（如 yolov8_fruits/yolov8_fruits.pt）
    const std::string dir_name = fs::path(model_dir_abs).filename().string();
    for (const auto* ext : kModelExts) {
        auto candidate = fs::path(model_dir_abs) / (dir_name + ext);
        if (fs::exists(candidate, ec)) return candidate.string();
    }
    // 兜底：任意可识别扩展名文件
    for (const auto& entry : fs::directory_iterator(model_dir_abs, ec)) {
        if (ec) break;
        if (!entry.is_regular_file()) continue;
        auto ext = entry.path().extension().string();
        for (const auto* e : kModelExts) {
            if (ext == e) return entry.path().string();
        }
    }
    return {};
}

std::string model_abs_path(const std::string& models_dir, const std::string& name) {
    return locate_model_file((fs::path(models_dir) / name).string());
}

std::string pick_model(const std::string& models_dir) {
    auto names = list_model_names(models_dir);
    if (names.empty()) {
        print(MES::_err, "<yolov8_demo> 未发现任何可用模型，目录: {}", models_dir);
        return {};
    }

    auto menu = make_menu("选择 YOLOv8 模型",
                          "Up/Down: 导航  Enter: 确认  Esc: 返回");
    menu.set_subtitle("以下模型来自 res/models/ 目录（自动扫描）");
    for (size_t i = 0; i < names.size(); ++i) {
        menu.add_item(ui::menu_item(
            static_cast<int>(i), names[i],
            model_abs_path(models_dir, names[i])));
    }
    int sel = run_menu(menu);
    if (sel < 0 || sel >= static_cast<int>(names.size())) return {};
    return names[static_cast<size_t>(sel)];
}

// ======================= 推理参数选择 =======================

std::string pick_device() {
    struct dev_option { const char* id; const char* label; const char* desc; };
    const dev_option opts[] = {
        {"auto",     "auto  自动选择",  "RHI 后端可用→平台最优(Windows:DX12)→回退 CPU"},
        {"cpu",      "cpu  仅 CPU",     "纯 CPU 推理，兼容性最好，速度较慢"},
        {"rhi-gl",   "rhi-gl  OpenGL",  "OpenGL 后端 GPU 推理"},
        {"rhi-dx",   "rhi-dx  DirectX12", "DirectX12 后端 GPU 推理（Windows）"},
    };
    auto menu = make_menu("选择推理后端", "Up/Down: 导航  Enter: 确认  Esc: 返回");
    for (int i = 0; i < 4; ++i)
        menu.add_item(ui::menu_item(i, opts[i].label, opts[i].desc));
    int sel = run_menu(menu);
    if (sel < 0) return {};
    return opts[sel].id;
}

namespace {
// 通用：从预设档位菜单中选择一个浮点阈值
float pick_float_preset(const char* title, const char* sub, const char* pasted_name,
                        const float* values, size_t count) {
    auto menu = make_menu(title, "Up/Down: 导航  Enter: 确认  Esc: 返回");
    menu.set_subtitle(sub);
    for (size_t i = 0; i < count; ++i) {
        std::string label = "阈值 " + std::to_string(values[i]);
        menu.add_item(ui::menu_item(static_cast<int>(i), label, pasted_name));
    }
    int sel = run_menu(menu);
    if (sel < 0 || sel >= static_cast<int>(count)) return -1.0f; // -1 视为取消
    return values[static_cast<size_t>(sel)];
}
} // namespace

float pick_conf_threshold() {
    const float presets[] = {0.10f, 0.25f, 0.40f, 0.55f, 0.70f};
    return pick_float_preset("选择置信度阈值", "低于阈值的检测框将被过滤",
                             "confidence threshold", presets, 5);
}

float pick_iou_threshold() {
    const float presets[] = {0.20f, 0.35f, 0.45f, 0.60f, 0.75f};
    return pick_float_preset("选择 IoU 阈值", "NMS 去重叠：值越小越严格",
                             "IOU threshold", presets, 5);
}

// ======================= 摄像头选择 =======================

int pick_camera() {
    // 自动试开 0..MAX_N 查找可用相机
    constexpr int kMaxCameras = 8;
    std::vector<int> available;
    for (int id = 0; id < kMaxCameras; ++id) {
        cv::VideoCapture cap(id);
        if (cap.isOpened()) {
            available.push_back(id);
            cap.release();
        }
    }

    if (available.empty()) {
        print(MES::_err, "<yolov8_demo> 未发现可用摄像头");
        return -1;
    }

    auto menu = make_menu("选择摄像头", "Up/Down: 导航  Enter: 确认  Esc: 返回");
    menu.set_subtitle(std::to_string(available.size()) + " 个可用相机编号（自动扫描）");
    for (size_t i = 0; i < available.size(); ++i) {
        std::string label = "摄像头 #" + std::to_string(available[i]);
        menu.add_item(ui::menu_item(static_cast<int>(i), label, "RGB 相机设备"));
    }
    int sel = run_menu(menu);
    if (sel < 0 || sel >= static_cast<int>(available.size())) return -1;
    return available[static_cast<size_t>(sel)];
}

// ======================= 通用信息弹窗 =======================

void show_feedback(const std::string& title, const std::vector<std::string>& lines) {
    auto menu = make_menu(title, "Enter/Esc: 返回");

    if (lines.empty()) {
        menu.add_item(ui::menu_item(0, "(无内容)", ""));
    } else {
        for (size_t i = 0; i < lines.size(); ++i) {
            menu.add_item(ui::menu_item(static_cast<int>(i), lines[i], ""));
        }
    }
    // 末尾提供明确的关闭项
    menu.add_item(ui::menu_item(-1, "确定", "Enter/Esc 关闭此窗口"));

    // 弹窗直至用户确认；这里阻塞等待关闭后即返回
    (void)run_menu(menu);
}

} // namespace yolov8_demo