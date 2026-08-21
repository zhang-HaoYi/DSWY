/// @file ui_html_loader.cpp
/// @brief 从 HTML 字符串加载 Window UI 控件树（经由统一控件文本模块）
///
/// 加载流程：HTML 控件文本 -> ui::widget::widget_tree（统一控件树）-> 窗口控件树。
/// 窗口自身的控件映射逻辑（标签映射 / 属性应用 / 层级挂载）复用
/// UI/Window/html/ui_html_mapping.h，并接入 ui::widget 控件文本保存模块。

#include <UI/Window/html/ui_html_loader.h>
#include <UI/Window/html/ui_html_mapping.h>
#include <UI/Widget/widget_tree.h>
#include <UI/Widget/widget_factory.h>
#include <UI/Window/scene.h>
#include <UI/Window/control/model.h>
#include <UI/Window/control/base.h>
#include <UI/Window/control/model/panel.h>
#include <UI/Window/control/model/container.h>
#include <fstream>
#include <sstream>
#include <cctype>

namespace ui::html {

using namespace ui;
using namespace ui::control;
using namespace ui::widget;

// =============================================================================
// 内部辅助
// =============================================================================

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

/// @brief 将统一控件树节点的属性应用到窗口控件
static ui_html_result<void> apply_attributes(control_base* ctrl,
                                              control_type type,
                                              const widget_node& node) {
    for (const auto& [name, value] : node.attrs) {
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

/// @brief 从统一控件树节点实例化窗口控件（含子树），返回 model 包装
/// @param owned_children 输出参数，收集子树中所有子控件 model 的所有权
static ui_html_result<std::unique_ptr<model>> instantiate_node(
    const widget_node_ptr& node,
    std::vector<std::unique_ptr<model>>& owned_children);

/// @brief 递归加载子节点到容器控件
/// @param owned_children 输出参数，收集子控件 model 的所有权
static ui_html_result<void> load_children(control_base* parent,
                                          control_type parent_type,
                                          const widget_node& node,
                                          std::vector<std::unique_ptr<model>>& owned_children) {
    if (!is_container_control(parent_type)) {
        // 非容器不应包含子元素，但文本节点可忽略
        return ui_html_result<void>::success();
    }

    // 内联文本：尝试设置父控件文本（仅当父控件文本为空时）
    if (!node.text.empty() && parent->get_text().empty()) {
        parent->set_text(node.text);
    }

    for (const auto& child_node : node.children) {
        if (!child_node || child_node->tag.empty()) continue;

        auto child_result = instantiate_node(child_node, owned_children);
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
    const widget_node_ptr& node,
    std::vector<std::unique_ptr<model>>& owned_children) {
    if (!node || node->tag.empty()) {
        return ui_html_result<std::unique_ptr<model>>::failure(
            error::parse_failed, "统一控件树节点不是元素");
    }

    std::string tag = node->tag;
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
    auto attr_result = apply_attributes(ctrl, type, *node);
    if (!attr_result.ok()) {
        return ui_html_result<std::unique_ptr<model>>::failure(
            attr_result.error(), attr_result.message());
    }

    // 同步控件名称到 model，确保 scene::get_control 能按 id 查找
    if (auto id_attr = node->attr("id"); id_attr.has_value()) {
        m->set_name(id_attr.value());
    }

    // 递归加载子控件
    auto child_result = load_children(ctrl, type, *node, owned_children);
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
    auto parse_result = parse_html(html_content);
    if (!parse_result.ok()) {
        return ui_html_result<std::shared_ptr<control_base>>::failure(
            error::parse_failed, parse_result.message().empty()
                ? "HTML 解析失败" : parse_result.message());
    }

    widget_tree tree = std::move(parse_result.value());
    widget_node_ptr root = tree.root();
    if (!root) {
        return ui_html_result<std::shared_ptr<control_base>>::failure(
            error::parse_failed, "HTML 缺少根节点");
    }

    // 如果根节点是 <window>，取第一个子元素作为实际根控件
    widget_node_ptr control_root = root;
    if (root->tag == "window" && !root->children.empty()) {
        for (const auto& child : root->children) {
            if (child && !child->tag.empty()) {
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
    auto parse_result = parse_html(html_content);
    if (!parse_result.ok()) {
        return ui_html_result<void>::failure(
            error::parse_failed, parse_result.message().empty()
                ? "HTML 解析失败" : parse_result.message());
    }

    widget_tree tree = std::move(parse_result.value());
    widget_node_ptr root = tree.root();
    if (!root) {
        return ui_html_result<void>::failure(error::parse_failed, "HTML 缺少根节点");
    }

    // 仅支持 <window> 作为场景根节点
    if (root->tag != "window") {
        return ui_html_result<void>::failure(
            error::invalid_hierarchy, "场景根节点必须是 <window>");
    }

    // 读取场景尺寸
    if (auto width_attr = root->attr("width"); width_attr.has_value()) {
        auto r = parse_int(width_attr.value(), "width");
        if (r.ok()) sc.set_size(r.value(), sc.height());
    }
    if (auto height_attr = root->attr("height"); height_attr.has_value()) {
        auto r = parse_int(height_attr.value(), "height");
        if (r.ok()) sc.set_size(sc.width(), r.value());
    }

    // 实例化每个顶层子节点并加入场景
    for (const auto& child_node : root->children) {
        if (!child_node || child_node->tag.empty()) continue;

        std::vector<std::unique_ptr<model>> owned_children;  // 顶层子节点无父容器，不会使用
        auto model_result = instantiate_node(child_node, owned_children);
        if (!model_result.ok()) {
            return ui_html_result<void>::failure(
                model_result.error(), model_result.message());
        }

        // 将顶层 model 移入场景生命周期管理（子 model 已由父容器接管）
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
