/// @file ui_html_serializer.cpp
/// @brief Window UI 控件树到 HTML 字符串的序列化实现

#include <UI/Window/html/ui_html_serializer.h>
#include <UI/Window/html/ui_html_mapping.h>
#include <UI/Window/scene.h>
#include <UI/Window/control/base.h>
#include <UI/Window/control/model/panel.h>
#include <parser/html/dom_node.h>
#include <parser/html/serializer.h>
#include <fstream>
#include <sstream>
#include <stack>
#include <unordered_set>

namespace ui::html {

using namespace ui;
using namespace ui::control;
using namespace parser::html;

// =============================================================================
// 内部辅助：将单个控件序列化为 DOM 节点
// =============================================================================

static dom_ptr serialize_control(const control_base* ctrl) {
    if (!ctrl) return nullptr;

    control_type type = ctrl->get_type();
    dom_ptr node = dom_node::create_element(control_type_to_tag(type));

    // 通用 Mixin 属性
    extract_common_attributes(ctrl, type, node);

    // 特定控件属性
    if (type == control_type::split_panel) {
        extract_split_panel_attributes(static_cast<const split_panel*>(ctrl), node);
    }

    // 递归序列化子控件（仅对支持子控件的容器）
    if (is_container_control(type)) {
        for (const control_base* child : ctrl->children()) {
            if (!child) continue;
            dom_ptr child_node = serialize_control(child);
            if (child_node) {
                node->append_child(child_node);
            }
        }
    }

    return node;
}

// =============================================================================
// 内部辅助：收集场景中所有作为子控件出现的 control_base 指针
// =============================================================================

static std::unordered_set<const control_base*> collect_child_controls(const scene& sc) {
    std::unordered_set<const control_base*> child_set;
    for (const auto& model : sc.get_controls()) {
        if (!model) continue;
        const control_base* ctrl = model->get_control();
        if (!ctrl) continue;
        for (const control_base* child : ctrl->children()) {
            if (child) child_set.insert(child);
        }
    }
    return child_set;
}

// =============================================================================
// 公开接口
// =============================================================================

ui_html_result<std::string> save_scene(const scene& sc) {
    // 场景根节点使用 <window> 标签
    dom_ptr root = dom_node::create_element("window");
    root->set_attribute("width", std::to_string(sc.width()));
    root->set_attribute("height", std::to_string(sc.height()));

    // 只序列化顶层控件：避免容器子控件在场景 controls_ 列表中被重复导出
    auto child_set = collect_child_controls(sc);
    for (const auto& model : sc.get_controls()) {
        if (!model) continue;
        const control_base* ctrl = model->get_control();
        if (!ctrl) continue;
        if (child_set.count(ctrl)) continue;  // 跳过已被其他控件持有的子控件

        dom_ptr node = serialize_control(ctrl);
        if (node) {
            root->append_child(node);
        }
    }

    serializer ser;
    std::string html = ser.serialize(root);
    return ui_html_result<std::string>::success(std::move(html));
}

ui_html_result<std::string> save_control(const control_base& ctrl) {
    dom_ptr root = dom_node::create_element("window");
    dom_ptr node = serialize_control(&ctrl);
    if (node) {
        root->append_child(node);
    }

    serializer ser;
    std::string html = ser.serialize(root);
    return ui_html_result<std::string>::success(std::move(html));
}

ui_html_result<void> save_to_file(const scene& sc, const std::filesystem::path& path) {
    auto result = save_scene(sc);
    if (!result.ok()) {
        return ui_html_result<void>::failure(result.error(), result.message());
    }

    std::ofstream file(path, std::ios::out | std::ios::binary);
    if (!file.is_open()) {
        return ui_html_result<void>::failure(error::file_io_error,
            "无法打开文件写入: " + path.string());
    }
    file << result.value();
    if (!file.good()) {
        return ui_html_result<void>::failure(error::file_io_error,
            "写入文件失败: " + path.string());
    }
    return ui_html_result<void>::success();
}

} // namespace ui::html
