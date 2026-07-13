/// @file ui_html_loader.cpp
/// @brief 从 HTML 字符串加载 Window UI 控件树的实现

#include <UI/Window/html/ui_html_loader.h>
#include <UI/Window/html/ui_html_mapping.h>
#include <UI/Window/scene.h>
#include <UI/Window/control/model.h>
#include <UI/Window/control/base.h>
#include <UI/Window/control/model/panel.h>
#include <UI/Window/control/model/container.h>
#include <parser/html/html_parser.h>
#include <parser/html/serializer.h>
#include <fstream>
#include <sstream>
#include <cctype>

namespace ui::html {

using namespace ui;
using namespace ui::control;
using namespace parser::html;

// =============================================================================
// 内部辅助
// =============================================================================

/// @brief 去除字符串首尾空白
static std::string trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return s.substr(start, end - start);
}

/// @brief 创建 control::model 并加载指定类型
static ui_html_result<std::unique_ptr<model>> create_model(control_type type) {
    register_builtin_controls();
    auto m = std::make_unique<model>();
    m->load(type);
    if (!m->get_control()) {
        return ui_html_result<std::unique_ptr<model>>::failure(
            error::factory_create_failed, "工厂未能创建控件: " + control_type_to_tag(type));
    }
    return ui_html_result<std::unique_ptr<model>>::success(std::move(m));
}

/// @brief 将 HTML 属性应用到控件
static ui_html_result<void> apply_attributes(control_base* ctrl,
                                              control_type type,
                                              const dom_node::attr_map& attrs) {
    for (const auto& [name, value] : attrs) {
        // 通用属性
        auto common_result = apply_common_attributes(ctrl, type, name, value);
        if (!common_result.ok()) {
            return common_result;
        }

        // 特定控件属性
        if (type == control_type::split_panel && name == "split-ratio") {
            auto r = apply_split_panel_attributes(static_cast<split_panel*>(ctrl), name, value);
            if (!r.ok()) return r;
        }
    }
    return ui_html_result<void>::success();
}

/// @brief 从 DOM 节点实例化控件（含子树），返回 model 包装
/// @param owned_children 输出参数，收集子树中所有子控件 model 的所有权
static ui_html_result<std::unique_ptr<model>> instantiate_node(
    const dom_ptr& node,
    std::vector<std::unique_ptr<model>>& owned_children);

/// @brief 递归加载子节点到容器控件
/// @param owned_children 输出参数，收集子控件 model 的所有权
static ui_html_result<void> load_children(control_base* parent,
                                          control_type parent_type,
                                          const dom_ptr& node,
                                          std::vector<std::unique_ptr<model>>& owned_children) {
    if (!is_container_control(parent_type)) {
        // 非容器不应包含子元素，但文本节点可忽略
        return ui_html_result<void>::success();
    }

    for (const auto& child_dom : node->children()) {
        if (!child_dom) continue;

        if (child_dom->type() == node_type::text) {
            // 纯文本子节点：尝试设置父控件文本（仅当父控件文本为空时）
            std::string text = trim(child_dom->text_content());
            if (!text.empty() && parent->get_text().empty()) {
                parent->set_text(text);
            }
            continue;
        }
        if (child_dom->type() != node_type::element) {
            continue;
        }

        auto child_result = instantiate_node(child_dom, owned_children);
        if (!child_result.ok()) {
            return ui_html_result<void>::failure(child_result.error(), child_result.message());
        }

        // 将子 model 所有权移入集合，防止 control_base* 悬空
        std::unique_ptr<model> child_model = std::move(child_result.value());
        control_base* child_ctrl = child_model->get_control();
        if (!child_ctrl) {
            return ui_html_result<void>::failure(error::factory_create_failed, "子控件为空");
        }

        // 将子控件指针挂到父容器，并转移 model 所有权给父容器
        if (parent_type == control_type::panel) {
            panel* p = static_cast<panel*>(parent);
            p->add_child(child_ctrl);
            p->adopt_child_model(std::move(child_model));
        } else if (parent_type == control_type::container) {
            container* c = static_cast<container*>(parent);
            c->add_child(child_ctrl);
            c->adopt_child_model(std::move(child_model));
        } else {
            // 非容器类型：子 model 仍由调用方通过 owned_children 持有
            owned_children.push_back(std::move(child_model));
        }
    }

    return ui_html_result<void>::success();
}

static ui_html_result<std::unique_ptr<model>> instantiate_node(
    const dom_ptr& node,
    std::vector<std::unique_ptr<model>>& owned_children) {
    if (!node || node->type() != node_type::element) {
        return ui_html_result<std::unique_ptr<model>>::failure(
            error::parse_failed, "DOM 节点不是元素");
    }

    std::string tag = node->tag_name();
    auto opt_type = tag_to_control_type(tag);
    if (!opt_type.has_value()) {
        return ui_html_result<std::unique_ptr<model>>::failure(
            error::unknown_tag, "未知标签: " + tag);
    }

    control_type type = opt_type.value();
    auto model_result = create_model(type);
    if (!model_result.ok()) {
        return ui_html_result<std::unique_ptr<model>>::failure(
            model_result.error(), model_result.message());
    }

    auto m = std::move(model_result.value());
    control_base* ctrl = m->get_control();

    // 应用属性
    auto attr_result = apply_attributes(ctrl, type, node->attributes());
    if (!attr_result.ok()) {
        return ui_html_result<std::unique_ptr<model>>::failure(
            attr_result.error(), attr_result.message());
    }

    // 同步控件名称到 model，确保 scene::get_control 能按 id 查找
    if (auto id_attr = node->get_attribute("id"); id_attr.has_value()) {
        m->set_name(id_attr.value());
    }

    // 递归加载子控件
    auto child_result = load_children(ctrl, type, node, owned_children);
    if (!child_result.ok()) {
        return ui_html_result<std::unique_ptr<model>>::failure(
            child_result.error(), child_result.message());
    }

    return ui_html_result<std::unique_ptr<model>>::success(std::move(m));
}

// =============================================================================
// 公开接口
// =============================================================================

ui_html_result<std::shared_ptr<control_base>> load_control(std::string_view html_content) {
    html_parser parser;
    auto parse_result = parser.parse(html_content);
    if (!parse_result.is_success()) {
        return ui_html_result<std::shared_ptr<control_base>>::failure(
            error::parse_failed, parse_result.message().empty()
                ? "HTML 解析失败" : parse_result.message());
    }

    dom_ptr doc = parse_result.value();
    dom_ptr root = doc->first_child();
    if (!root) {
        return ui_html_result<std::shared_ptr<control_base>>::failure(
            error::parse_failed, "HTML 缺少根节点");
    }

    // 如果根节点是 <window>，取第一个子元素作为实际根控件
    dom_ptr control_root = root;
    if (root->tag_name() == "window" && root->child_count() > 0) {
        for (const auto& child : root->children()) {
            if (child && child->type() == node_type::element) {
                control_root = child;
                break;
            }
        }
    }

    std::vector<std::unique_ptr<model>> owned_children;
    auto model_result = instantiate_node(control_root, owned_children);
    if (!model_result.ok()) {
        return ui_html_result<std::shared_ptr<control_base>>::failure(
            model_result.error(), model_result.message());
    }

    // 返回 shared_ptr，生命周期由调用方持有；同时保持所有子 model 存活
    control_base* ctrl = model_result.value()->get_control();
    std::unique_ptr<model> root_model = std::move(model_result.value());
    return ui_html_result<std::shared_ptr<control_base>>::success(
        std::shared_ptr<control_base>(ctrl,
            [m = std::move(root_model), children = std::move(owned_children)](control_base*) mutable {
                // 通过捕获 model 保持其生命周期；删除时不释放原始指针
                m.reset();
                children.clear();
            }));
}

ui_html_result<void> load_scene(scene& sc, std::string_view html_content) {
    html_parser parser;
    auto parse_result = parser.parse(html_content);
    if (!parse_result.is_success()) {
        return ui_html_result<void>::failure(
            error::parse_failed, parse_result.message().empty()
                ? "HTML 解析失败" : parse_result.message());
    }

    dom_ptr doc = parse_result.value();
    dom_ptr root = doc->first_child();
    if (!root) {
        return ui_html_result<void>::failure(error::parse_failed, "HTML 缺少根节点");
    }

    // 仅支持 <window> 作为场景根节点
    if (root->tag_name() != "window") {
        return ui_html_result<void>::failure(
            error::invalid_hierarchy, "场景根节点必须是 <window>");
    }

    // 读取场景尺寸
    if (auto width_attr = root->get_attribute("width"); width_attr.has_value()) {
        auto r = parse_int(width_attr.value(), "width");
        if (r.ok()) sc.set_size(r.value(), sc.height());
    }
    if (auto height_attr = root->get_attribute("height"); height_attr.has_value()) {
        auto r = parse_int(height_attr.value(), "height");
        if (r.ok()) sc.set_size(sc.width(), r.value());
    }

    // 实例化每个顶层子节点并加入场景
    for (const auto& child_dom : root->children()) {
        if (!child_dom || child_dom->type() != node_type::element) continue;

        std::vector<std::unique_ptr<model>> owned_children;  // 顶层子节点无父容器，不会使用
        auto model_result = instantiate_node(child_dom, owned_children);
        if (!model_result.ok()) {
            return ui_html_result<void>::failure(
                model_result.error(), model_result.message());
        }

        // 将顶层 model 移入场景生命周期管理（子 model 已由父容器接管）
        control::model* raw_model = model_result.value().get();
        sc.add_control_model_ptr(std::move(model_result.value()));
    }

    // 触发首次布局
    sc.layout_all_controls();
    return ui_html_result<void>::success();
}

ui_html_result<void> load_from_file(scene& sc, const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::in | std::ios::binary);
    if (!file.is_open()) {
        return ui_html_result<void>::failure(
            error::file_io_error, "无法打开文件读取: " + path.string());
    }

    std::ostringstream oss;
    oss << file.rdbuf();
    if (!file.good() && !file.eof()) {
        return ui_html_result<void>::failure(
            error::file_io_error, "读取文件失败: " + path.string());
    }

    return load_scene(sc, oss.str());
}

} // namespace ui::html
