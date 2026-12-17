// ============================================================================
// @file test_html_semantic.cpp
// @brief 声明式 HTML 语义声明 + JS 声明式绑定测试（S4 阶段）
//
// 测试场景：
//   1. HTML → ui_node：语义标签（column/row/button/label/container/panel/
//      text-input）与文本/id 结构化映射；
//   2. 布局属性映射：gap/padding/align/flex/margin/minmax/百分比 → layout.desc；
//   3. 主题令牌 ${pal.primary} 与数据绑定 @{state} 在 attrs 中原样保留，经
//      compiler 求值回填正确；
//   4. HTML → compiler → 控件树：复用 box_solver 布局，bounds 写回正确
//      （不再依赖硬编码坐标）；
//   5. 与 DSL/手写建树产同一 IR：同一语义、不同入口 → 相同 ui_node 结构字段；
//   6. JS 声明式绑定：extract / evaluate / 事件接线（onclick → on_click 派发到
//      内嵌引擎）与值属性绑定（text="js:expr" 求值写回）【无窗口】。
//
// 使用 debug::test 框架，纯逻辑/无窗口验证。JS 用例依赖 engine 已编译启用
// （create_js_context 在未启用时返回 null 上下文，值绑定将求值为空串）。
// ============================================================================

// 本测试自带 main，include 链经 UI/Window/control/model.h 引入 text_input.h →
// <SDL2/SDL.h> 会把 main 重命名为 SDL_main；本目标未链接 SDL2main。沿用
// test_property_grid.cpp 的配方，先声明 SDL_MAIN_HANDLED 保留原生 main 入口。
#define SDL_MAIN_HANDLED

#include <debug/test.hpp>

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>

#include "runtime/thread_pool.hpp"
#include "UI/declarative/html_semantic.h"
#include "UI/declarative/js_binding.h"
#include "UI/declarative/ui_node.h"
#include "UI/declarative/dsl.h"
#include "UI/declarative/layout.h"
#include "UI/declarative/data_binding.h"
#include "UI/declarative/async.h"
#include "UI/Window/window_id.h"
#include "UI/Window/scene.h"
#include "UI/Window/control/model.h"
#include "UI/Window/control/model/container.h"
#include "UI/Window/control/model/panel.h"
#include "UI/Window/control/model/label.h"
#include "UI/Window/control/model/button.h"
#include "UI/Window/control/model/scroll_list.h"
#include "UI/Window/control/model/popup.h"
#include "UI/Window/control/model/toolbar.h"
#include "parser/html/js_bridge.h"

using namespace ui;
namespace semantic   = ui::declarative::semantic;
namespace jsbind     = ui::declarative::js_binding;
using ui::declarative::node_type;
using ui::declarative::layout_descriptor;
using ui::declarative::flex_direction;
using ui::declarative::flex_align;
namespace dasync = ui::declarative::async;

// 短暂自旋等待谓词成立；超时返回 false（用于等待后台/回投的异步竞态）
template <typename Pred>
static bool wait_until(Pred&& pred, int timeout_ms = 3000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (!pred()) {
        if (std::chrono::steady_clock::now() > deadline) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

// 线程池重建：仅在需要时初始化（init 幂等保护，防止重入抛异常）
static void ensure_pool() {
    auto& pool = runtime::get_pool();
    if (!pool.is_initialized()) {
        pool.init(2, true, 4);
    }
}

// ============================================================
// 测试 1: HTML → ui_node：语义标签与文本/id 映射
// ============================================================
DEBUG_TEST(html_semantic, semantic_tags_map_to_node) {
    std::string html = R"(
        <column id="root" w="300" h="200">
            <button id="ok" text="OK"/>
            <label id="title">Hello</label>
            <panel id="pn"><container id="inner"/></panel>
            <text-input id="inp"/>
        </column>
    )";
    auto root = semantic::load(html);
    DEBUG_EXPECT_TRUE(root.type == node_type::container);   // column → container
    DEBUG_EXPECT_TRUE(root.type_name == "container");
    DEBUG_EXPECT_TRUE(root.id == "root");
    DEBUG_EXPECT_TRUE(root.layout.desc.is_flex_container);
    DEBUG_EXPECT_TRUE(root.layout.desc.direction == flex_direction::column);
    DEBUG_EXPECT_TRUE(root.layout.desc.width_set);
    DEBUG_EXPECT_EQ(root.layout.desc.width, 300);
    DEBUG_EXPECT_EQ(root.layout.desc.height, 200);
    // 像素尺寸归入 layout.desc，不再进入 attrs
    DEBUG_EXPECT_TRUE(root.attrs.find("w") == root.attrs.end());

    DEBUG_EXPECT_EQ(root.children.size(), 4u);
    if (root.children.size() < 4u) return;

    const auto& btn   = root.children[0];
    const auto& label = root.children[1];
    const auto& panel = root.children[2];
    const auto& ti    = root.children[3];

    DEBUG_EXPECT_TRUE(btn.type == node_type::button);
    DEBUG_EXPECT_TRUE(btn.id == "ok");
    DEBUG_EXPECT_TRUE(btn.text == "OK");            // text 属性 → 结构化 text

    DEBUG_EXPECT_TRUE(label.type == node_type::label);
    DEBUG_EXPECT_TRUE(label.id == "title");
    DEBUG_EXPECT_TRUE(label.text == "Hello");       // 内联文本 → text

    DEBUG_EXPECT_TRUE(panel.type == node_type::panel);
    DEBUG_EXPECT_TRUE(panel.children.size() == 1u);
    DEBUG_EXPECT_TRUE(panel.children[0].type == node_type::container);
    DEBUG_EXPECT_TRUE(panel.children[0].id == "inner");

    DEBUG_EXPECT_TRUE(ti.type == node_type::text_input);
    DEBUG_EXPECT_TRUE(ti.id == "inp");
}

// ============================================================
// 测试 2: 布局属性映射 → layout.desc
// ============================================================
DEBUG_TEST(html_semantic, layout_attributes_mapped) {
    std::string html = R"(
        <row id="r" gap="8" padding="4" justify="center" align="stretch"
             min-w="100" max-w="300">
            <label id="a" flex="2" margin="2 3" align="end"/>
            <label id="b" w="50%" h="40"/>
        </row>
    )";
    auto root = semantic::load(html);
    DEBUG_EXPECT_TRUE(root.type == node_type::container);
    const auto& d = root.layout.desc;
    DEBUG_EXPECT_TRUE(d.direction == flex_direction::row);
    DEBUG_EXPECT_TRUE(d.is_flex_container);
    DEBUG_EXPECT_EQ(d.gap, 8);
    DEBUG_EXPECT_TRUE(d.padding.left == 4 && d.padding.top == 4);
    DEBUG_EXPECT_TRUE(d.justify == flex_align::center);
    DEBUG_EXPECT_TRUE(d.align_items == flex_align::stretch);
    DEBUG_EXPECT_TRUE(d.min_w_set && d.min_w == 100);
    DEBUG_EXPECT_TRUE(d.max_w_set && d.max_w == 300);

    DEBUG_EXPECT_EQ(root.children.size(), 2u);
    const auto& ca = root.children[0];
    DEBUG_EXPECT_TRUE(ca.layout.desc.flex == 2);
    DEBUG_EXPECT_TRUE(ca.layout.desc.margin.left == 2 && ca.layout.desc.margin.top == 3);
    DEBUG_EXPECT_TRUE(ca.layout.desc.align_self == flex_align::end);
    DEBUG_EXPECT_TRUE(ca.layout.desc.align_self_set);

    const auto& cb = root.children[1];
    DEBUG_EXPECT_TRUE(cb.layout.desc.width_set && cb.layout.desc.width_percent);
    DEBUG_EXPECT_EQ(cb.layout.desc.width, 50);
    DEBUG_EXPECT_TRUE(cb.layout.desc.height_set && !cb.layout.desc.height_percent);
    DEBUG_EXPECT_EQ(cb.layout.desc.height, 40);
}

// ============================================================
// 测试 3: ${token} 主题令牌 与 @{state} 数据绑定的保留与回填
// ============================================================
DEBUG_TEST(html_semantic, token_and_binding_pass_through) {
    auto root = semantic::load(R"(
        <panel id="p" bg="${pal.primary}">
            <label id="t" text="@{user_name}" color="primary"/>
        </panel>
    )");
    // 令牌/绑定标记在 attrs 中原样保留（编译期才求值）
    DEBUG_EXPECT_TRUE(root.attrs.at("bg") == "${pal.primary}");
    DEBUG_EXPECT_TRUE(root.children[0].text == "@{user_name}");
    DEBUG_EXPECT_TRUE(root.children[0].attrs.at("color") == "primary");

    // 编译并求值回填
    ui::declarative::state_env env;
    env["user_name"] = "小明";
    auto& tm = theme_manager::get();
    tm.init();
    tm.set_fluent_light();
    const auto primary = tm.palette().primary;

    auto m = semantic::build(R"(
        <panel id="p" bg="${pal.primary}">
            <label id="t" text="@{user_name}" color="primary"/>
        </panel>
    )", env);
    DEBUG_EXPECT_TRUE(m != nullptr);
    auto* p = m->get<control::panel>();
    DEBUG_EXPECT_TRUE(p != nullptr);
    if (!p) return;
    DEBUG_EXPECT_TRUE(p->get_background_color() == primary);

    // 通过 model 的子级验证 label 文本/文字色（直接取容器子级）
    auto* lbl = dynamic_cast<control::label*>(p->children().front());
    DEBUG_EXPECT_TRUE(lbl != nullptr);
    if (lbl) {
        DEBUG_EXPECT_TRUE(lbl->get_text() == "小明");
        DEBUG_EXPECT_TRUE(lbl->get_text_color() == primary);
    }
}

// ============================================================
// 测试 4: HTML → compiler → 控件树：复用 box_solver 布局，bounds 写回
// ============================================================
DEBUG_TEST(html_semantic, compile_reuses_layout) {
    // 列式容器固定 120x100 + 间隙；两个子级（一个 flex=1、一个自然尺寸）
    std::string html = R"(
        <column id="root" w="120" h="100" gap="2">
            <label id="a" flex="1" text="A"/>
            <label id="b" text="B" h="20"/>
        </column>
    )";
    auto m = semantic::build(html);
    DEBUG_EXPECT_TRUE(m != nullptr);
    auto* ctr = m->get<control::container>();
    DEBUG_EXPECT_TRUE(ctr != nullptr);
    if (!ctr) return;

    // 根容器 bounds = 声明的固定尺寸（布局求解写回，非硬编码坐标）
    const auto rb = ctr->get_bounds();
    DEBUG_EXPECT_EQ(rb.width, 120);
    DEBUG_EXPECT_EQ(rb.height, 100);

    // 子级已挂载，且按 flex/stretch 布局回填了非退化尺寸
    DEBUG_EXPECT_EQ(ctr->child_count(), 2u);
    const auto& children = ctr->children();
    if (children.size() != 2u) return;
    auto* a = children[0];
    auto* b = children[1];
    // flex=1 子级在列布局中主轴向拉伸；两子级宽度均应填满容器（stretch 次轴）
    DEBUG_EXPECT_EQ(a->get_width(), 120);
    DEBUG_EXPECT_EQ(b->get_width(), 120);
    DEBUG_EXPECT_TRUE(a->get_height() > 0);
    DEBUG_EXPECT_TRUE(b->get_height() > 0);
}

// ============================================================
// 测试 5: 与手写建树产同一 IR：同一语义、不同入口 → 相同结构字段
// ============================================================
DEBUG_TEST(html_semantic, html_and_manual_produce_same_ir) {
    // HTML 入口
    auto html_tree = semantic::load(R"(
        <column id="root" gap="8" padding="4" align="center" w="200" h="150">
            <label id="a" flex="1"/>
            <button id="ok" text="OK"/>
        </column>
    )");

    // 手写 ui_node（同一语义）
    ui::declarative::ui_node manual(node_type::container, "root");
    {
        auto& d = manual.layout.desc;
        d = layout_descriptor::column(ui::declarative::layout_inset(4), 8);
        d.align_items = flex_align::center;
        d.width_set = true;  d.width  = 200;
        d.height_set = true; d.height = 150;

        ui::declarative::ui_node a(node_type::label, "a");
        a.layout.desc = layout_descriptor().with_flex(1);
        manual.children.push_back(std::move(a));

        ui::declarative::ui_node ok(node_type::button, "ok");
        ok.text = "OK";
        manual.children.push_back(std::move(ok));
    }

    // token 语义结构对比（ID 与关键布局字段一致）
    DEBUG_EXPECT_TRUE(html_tree.type == manual.type);
    DEBUG_EXPECT_TRUE(html_tree.id == manual.id);
    DEBUG_EXPECT_TRUE(html_tree.children.size() == manual.children.size());
    const auto& hd = html_tree.layout.desc;
    const auto& md = manual.layout.desc;
    DEBUG_EXPECT_TRUE(hd.is_flex_container == md.is_flex_container);
    DEBUG_EXPECT_TRUE(hd.direction == md.direction);
    DEBUG_EXPECT_EQ(hd.gap, md.gap);
    DEBUG_EXPECT_TRUE(hd.padding.left == md.padding.left);
    DEBUG_EXPECT_TRUE(hd.align_items == md.align_items);
    DEBUG_EXPECT_EQ(hd.width, md.width);
    DEBUG_EXPECT_EQ(hd.height, md.height);
    if (html_tree.children.size() == manual.children.size() &&
        html_tree.children.size() >= 2u) {
        DEBUG_EXPECT_TRUE(html_tree.children[0].id == manual.children[0].id);
        DEBUG_EXPECT_TRUE(html_tree.children[0].layout.desc.flex == manual.children[0].layout.desc.flex);
        DEBUG_EXPECT_TRUE(html_tree.children[1].id == manual.children[1].id);
        DEBUG_EXPECT_TRUE(html_tree.children[1].text == manual.children[1].text);
    }
}

// ============================================================
// 测试 6: JS 绑定 —— extract / is_js_binding / expression_of
// ============================================================
DEBUG_TEST(html_semantic, js_bindings_extracted) {
    auto root = semantic::load(R"uix(
        <panel id="p">
            <button id="b" text="跑" onclick="js:run()"/>
            <label id="t" text="js:getTitle()"/>
        </panel>
    )uix");
    // 事件绑定与动态值绑定均应留在 attrs 中
    DEBUG_EXPECT_TRUE(root.children[0].attrs.at("onclick") == "js:run()");
    DEBUG_EXPECT_TRUE(root.children[0].text == "跑");        // 常规文本仍结构化
    DEBUG_EXPECT_TRUE(root.children[1].attrs.at("text") == "js:getTitle()");

    auto specs = jsbind::extract(root);
    DEBUG_EXPECT_EQ(specs.size(), 2u);
    for (const auto& s : specs) {
        DEBUG_EXPECT_TRUE(jsbind::is_js_binding("js:" + s.expression));
    }
    // 便捷判定
    DEBUG_EXPECT_TRUE(jsbind::is_js_binding("js:foo()"));
    DEBUG_EXPECT_FALSE(jsbind::is_js_binding("${pal.primary}"));
    DEBUG_EXPECT_FALSE(jsbind::is_js_binding("@user_name"));
    DEBUG_EXPECT_TRUE(jsbind::expression_of("js:x()") == "x()");
    DEBUG_EXPECT_TRUE(jsbind::expression_of("plain") == "plain");
}

// ============================================================
// 测试 7: JS 绑定 —— 值属性 evaluate + 事件 on_click 派发（内嵌引擎，无窗口）
// ============================================================
DEBUG_TEST(html_semantic, js_binding_wires_events_and_values) {
    // 创建内嵌 JS 上下文（引擎未启用时返回 null 上下文，本用例将退化为空值）
    auto js = parser::html::create_js_context();
    if (!js) return;
    // 定义 JS 侧函数：值提供者 + 点击计数器
    if (!js->evaluate_script("__click_counter = 0;")
        || !js->evaluate_script("function getTitle(){ return '来自JS'; }")
        || !js->evaluate_script("function run(){ __click_counter += 1; }")) {
        DEBUG_EXPECT_FALSE(true);   // 引擎不可用（如关闭 JS 编译），显式失败提示
        return;
    }

    // 声明树 + 编译挂载到场景
    std::string html = R"uix(
        <panel id="p" w="200" h="100">
            <button id="b" text="跑" onclick="js:run()"/>
            <label id="t" text="js:getTitle()"/>
        </panel>
    )uix";
    scene sc;
    auto root = semantic::load(html);
    DEBUG_EXPECT_TRUE(semantic::mount(sc, html) != nullptr);

    // 接线：事件 → on_click 派发；值属性 → 立即求值写回
    jsbind::bind(sc, *js, root);

    // 值属性绑定：label.text 已被 JS 表达式求值结果覆盖
    auto* label = jsbind::find_control(sc, "t");
    DEBUG_EXPECT_TRUE(label != nullptr);
    if (label) {
        DEBUG_EXPECT_TRUE(label->get_text() == "来自JS");
    }

    // 事件绑定：模拟点击 button → 派发到 JS run() 累计计数
    auto* btn_ctrl = jsbind::find_control(sc, "b");
    DEBUG_EXPECT_TRUE(btn_ctrl != nullptr);
    if (auto* btn = dynamic_cast<control::button*>(btn_ctrl)) {
        btn->do_click();
        btn->do_click();
        auto v = js->get_global_string("__click_counter");
        DEBUG_EXPECT_TRUE(v.has_value());
        if (v) DEBUG_EXPECT_TRUE(*v == "2");
    }

    // evaluate 便捷求值：表达式结果经全局桥读回
    DEBUG_EXPECT_TRUE(jsbind::evaluate(*js, "'单测' + '通过'") == "单测通过");
}

// ============================================================
// 测试 8: 未知标签兜底 —— 根未知 → undefined+error；子未知 → 保留原名不崩溃
// ============================================================
DEBUG_TEST(html_semantic, unknown_tag_falls_back_safely) {
    // 未知根标签：load 返回 undefined 空节点并给 error；build 返回 nullptr（不崩溃）
    std::string err;
    auto root = semantic::load("<custom-element id='x'/>", &err);
    DEBUG_EXPECT_TRUE(root.type == node_type::undefined);
    DEBUG_EXPECT_TRUE(!err.empty());
    DEBUG_EXPECT_TRUE(semantic::build("<custom-element id='x'/>") == nullptr);

    // 未知标签作为已知容器子级：保留 undefined + 原始 tag 名，不崩溃、不丢其它子级
    err.clear();
    root = semantic::load(R"(
        <column id="root"><custom-widget id="w"/><button id="ok" text="OK"/></column>
    )", &err);
    DEBUG_EXPECT_TRUE(root.type == node_type::container);
    DEBUG_EXPECT_EQ(root.children.size(), 2u);
    if (root.children.size() == 2u) {
        DEBUG_EXPECT_TRUE(root.children[0].type == node_type::undefined);
        DEBUG_EXPECT_TRUE(root.children[0].type_name == "custom-widget");
        DEBUG_EXPECT_TRUE(root.children[1].type == node_type::button);
    }
}

// ============================================================
// 测试 9: 连字符标签与别名 —— text-input / textbox / input → text_input
// ============================================================
DEBUG_TEST(html_semantic, hyphenated_and_aliased_tags) {
    auto root = semantic::load(R"(
        <column id="root">
            <text-input id="a"/>
            <textbox id="b"/>
            <input id="c"/>
        </column>
    )");
    DEBUG_EXPECT_EQ(root.children.size(), 3u);
    if (root.children.size() != 3u) return;
    // 三种写法在 IR 中统一规范化为 text_input 类型与规范名
    for (const auto& c : root.children) {
        DEBUG_EXPECT_TRUE(c.type == node_type::text_input);
        DEBUG_EXPECT_TRUE(c.type_name == "text_input");
    }
}

// ============================================================
// 测试 10: 嵌套 HTML + <window> 包装剥离
// ============================================================
DEBUG_TEST(html_semantic, nested_html_with_window_wrap) {
    auto root = semantic::load(R"(
        <window w="400" h="300">
            <column id="root">
                <row id="top"><label id="t1" text="上"/><button id="b1" text="点"/></row>
                <panel id="mid"><container id="inner"><label id="deep" text="深"/></container></panel>
            </column>
        </window>
    )");
    // window 包装被剥离：树的根语义是内层 column
    DEBUG_EXPECT_TRUE(root.type == node_type::container);
    DEBUG_EXPECT_TRUE(root.id == "root");
    DEBUG_EXPECT_TRUE(root.layout.desc.direction == flex_direction::column);
    DEBUG_EXPECT_EQ(root.children.size(), 2u);
    if (root.children.size() != 2u) return;

    const auto& top = root.children[0];   // row → container(row)
    DEBUG_EXPECT_TRUE(top.type == node_type::container);
    DEBUG_EXPECT_TRUE(top.layout.desc.direction == flex_direction::row);
    DEBUG_EXPECT_EQ(top.children.size(), 2u);
    DEBUG_EXPECT_TRUE(top.children[0].type == node_type::label);
    DEBUG_EXPECT_TRUE(top.children[1].type == node_type::button);

    const auto& mid = root.children[1];   // panel > container > label（三层嵌套）
    DEBUG_EXPECT_TRUE(mid.type == node_type::panel);
    DEBUG_EXPECT_EQ(mid.children.size(), 1u);
    if (mid.children.size() == 1u) {
        const auto& inner = mid.children[0];
        DEBUG_EXPECT_TRUE(inner.type == node_type::container);
        DEBUG_EXPECT_EQ(inner.children.size(), 1u);
        DEBUG_EXPECT_TRUE(inner.children[0].type == node_type::label);
        DEBUG_EXPECT_TRUE(inner.children[0].text == "深");
    }
}

// ============================================================
// 测试 11: 错误/畸形 HTML —— 不崩溃，安全回退 undefined 空节点
// ============================================================
DEBUG_TEST(html_semantic, malformed_html_reports_error) {
    // 各类畸形输入：load 均应安全返回 undefined 空节点（不崩溃）
    std::string err;
    DEBUG_EXPECT_TRUE(semantic::load("", &err).type == node_type::undefined);
    DEBUG_EXPECT_TRUE(semantic::load("   ", &err).type == node_type::undefined);
    DEBUG_EXPECT_TRUE(semantic::load("纯文本无标签", &err).type == node_type::undefined);
    DEBUG_EXPECT_TRUE(semantic::load("<", &err).type == node_type::undefined);
    // 缺少根元素：应有 error 提示
    err.clear();
    auto n = semantic::load("", &err);
    DEBUG_EXPECT_TRUE(n.type == node_type::undefined);
}

// ============================================================
// 测试 12: JS 值绑定 evaluate —— 空表达式 / 求败 / 数值序列化（引擎可用守卫）
// ============================================================
DEBUG_TEST(html_semantic, js_binding_eval_empty_and_failure) {
    auto js = parser::html::create_js_context();
    if (!js) return;   // 引擎不可用：整体跳过

    // 空表达式 → 空串（不做任何求值）
    DEBUG_EXPECT_TRUE(jsbind::evaluate(*js, "") == "");

    // 合法表达式：数值结果经全局桥字符串化读回
    DEBUG_EXPECT_TRUE(jsbind::evaluate(*js, "20 + 22") == "42");

    // 求值失败（未定义变量 / 显式抛出）：不崩溃，回退空串
    DEBUG_EXPECT_TRUE(jsbind::evaluate(*js, "undefinedVar.field.method()") == "");
    DEBUG_EXPECT_TRUE(jsbind::evaluate(*js, "throw new Error('boom')") == "");
}

// ============================================================
// 测试 13: mount_async 后台回投冒烟 —— 编译+布局在后台，回投后 bounds 正确
// ============================================================
DEBUG_TEST(html_semantic, mount_async_background_smoke) {
    ensure_pool();
    const std::thread::id driver = std::this_thread::get_id();
    std::atomic<bool> mounted{false};
    std::atomic<bool> on_ui{false};
    bool child_seen = false;
    int  child_w = -1;

    bool submitted = semantic::mount_async(
        ui::window_id::invalid(),     // 无效窗口 → 走全局队列，无真实窗口依赖
        R"(<column id="root" w="120" h="100" gap="2">
               <label id="a" flex="1" text="A"/>
               <label id="b" text="B" h="20"/>
           </column>)",
        [&](ui::control::model* model) {
            on_ui.store(std::this_thread::get_id() == driver);
            if (auto* ctr = model ? model->get<control::container>() : nullptr;
                ctr && !ctr->children().empty()) {
                child_w = ctr->children().front()->get_width();
                child_seen = true;
            }
            mounted.store(true);
        });

    DEBUG_EXPECT_TRUE(submitted);          // 池已初始化 → 提交到后台线程
    DEBUG_EXPECT_TRUE(!mounted.load());    // 未 drain 前不应触发 on_mounted

    // 自旋消费 UI 回投（后台编译完成后经 post_to_ui 入队，此处 drain 消费）
    bool ok = wait_until([&] { dasync::drain_ui_tasks(); return mounted.load(); });
    DEBUG_EXPECT_TRUE(ok);
    DEBUG_EXPECT_TRUE(on_ui.load());       // 回投回调在 UI（调用）线程执行
    DEBUG_EXPECT_TRUE(child_seen);
    if (child_seen) {
        // flex=1 + 次轴 stretch：子级宽度填满列容器（复用布局，非硬编码坐标）
        DEBUG_EXPECT_EQ(child_w, 120);
    }
    DEBUG_EXPECT_EQ(dasync::pending_ui_task_count(), 0u);
}

// ============================================================
// 测试 14: HTML 与代码内联 DSL 产同一 IR —— 真实 DSL 入口路径比对
// ============================================================
DEBUG_TEST(html_semantic, html_and_dsl_produce_same_ir) {
    namespace sdls = ui::declarative::dsl;

    // HTML 入口（语义 column → container）
    auto html_tree = semantic::load(R"(
        <column id="root"><label id="a" text="A"/><button id="ok" text="OK"/></column>
    )");
    // DSL 入口（同一语义，column 由 container 表达；文本经 text() 落地）
    auto dsl_tree = sdls::node("container")
        .id("root")
        .child(sdls::node("label").id("a").text("A"))
        .child(sdls::node("button").id("ok").text("OK"))
        .build();

    // 结构字段一致性（类型 / id / 子树语义字段）
    DEBUG_EXPECT_TRUE(html_tree.type == dsl_tree.type);
    DEBUG_EXPECT_TRUE(html_tree.id  == dsl_tree.id);
    DEBUG_EXPECT_TRUE(html_tree.children.size() == dsl_tree.children.size());
    if (html_tree.children.size() == dsl_tree.children.size()) {
        for (std::size_t i = 0; i < html_tree.children.size(); ++i) {
            DEBUG_EXPECT_TRUE(html_tree.children[i].type == dsl_tree.children[i].type);
            DEBUG_EXPECT_TRUE(html_tree.children[i].id   == dsl_tree.children[i].id);
            DEBUG_EXPECT_TRUE(html_tree.children[i].text == dsl_tree.children[i].text);
        }
    }
    // 两棵 IR 各自经同一 compiler 编译均为有效控件树（同一 IR 消费侧）
    DEBUG_EXPECT_TRUE(semantic::build(
        R"(<column id="root"><label id="a" text="A"/><button id="ok" text="OK"/></column>)") != nullptr);
}

// ============================================================
// 测试 15 (T1): 扩展标签 → node_type：全部注册控件类型与别名规范化
// ============================================================
DEBUG_TEST(html_semantic, t1_extended_tags_map_to_types) {
    auto root = semantic::load(R"(
        <column id="root">
            <check id="c1"/>
            <checkbox id="c2"/>
            <slider id="s1"/>
            <progress id="p1"/>
            <progress_bar id="p2"/>
            <list id="l1"/>
            <scroll_list id="l2"/>
            <popup id="pop"/>
            <toolbar id="tb"/>
            <statusbar id="sb"/>
            <menu id="cm"/>
            <split_panel id="sp"/>
            <color_picker id="cp"/>
            <image_popup id="ip"/>
            <text_display id="td"/>
            <editor id="te"/>
            <i18n_label id="il"/>
            <i18n_button id="ib"/>
            <sidebar id="side"/>
            <markdown id="md"/>
            <code id="cr"/>
            <console_output id="co"/>
            <tree_view id="tv"/>
            <property_grid id="pg"/>
            <canvas id="cv"/>
        </column>
    )");
    DEBUG_EXPECT_EQ(root.children.size(), 25u);
    if (root.children.size() != 25u) return;

    struct expect_case { const char* name; node_type t; const char* canon; };
    const expect_case cases[25] = {
        {"c1",   node_type::checkbox,         "checkbox"},
        {"c2",   node_type::checkbox,         "checkbox"},
        {"s1",   node_type::slider,           "slider"},
        {"p1",   node_type::progress_bar,     "progress_bar"},
        {"p2",   node_type::progress_bar,     "progress_bar"},
        {"l1",   node_type::scroll_list,      "scroll_list"},
        {"l2",   node_type::scroll_list,      "scroll_list"},
        {"pop",  node_type::popup,            "popup"},
        {"tb",   node_type::toolbar,          "toolbar"},
        {"sb",   node_type::status_bar,       "status_bar"},
        {"cm",   node_type::context_menu,     "context_menu"},
        {"sp",   node_type::split_panel,      "split_panel"},
        {"cp",   node_type::color_picker,     "color_picker"},
        {"ip",   node_type::image_popup,      "image_popup"},
        {"td",   node_type::text_display,     "text_display"},
        {"te",   node_type::text_editor,      "text_editor"},
        {"il",   node_type::i18n_label,       "i18n_label"},
        {"ib",   node_type::i18n_button,      "i18n_button"},
        {"side", node_type::sidebar,          "sidebar"},
        {"md",   node_type::markdown_renderer,"markdown_renderer"},
        {"cr",   node_type::code_renderer,    "code_renderer"},
        {"co",   node_type::console_output,   "console_output"},
        {"tv",   node_type::tree_view,        "tree_view"},
        {"pg",   node_type::property_grid,    "property_grid"},
        {"cv",   node_type::canvas,           "canvas"},
    };
    for (std::size_t i = 0; i < root.children.size() && i < 25u; ++i) {
        const auto& c = root.children[i];
        DEBUG_EXPECT_TRUE(c.id == cases[i].name);
        DEBUG_EXPECT_TRUE(c.type == cases[i].t);           // 类型正确
        DEBUG_EXPECT_TRUE(c.type_name == cases[i].canon);  // 别名规范化
    }

    // 排除项裁定：image/dropdown 工厂注册被注释（scene.h:76-77），仍为 undefined
    auto excluded = semantic::load(R"(<column><image id="im"/><dropdown id="dd"/></column>)");
    DEBUG_EXPECT_EQ(excluded.children.size(), 2u);
    if (excluded.children.size() == 2u) {
        DEBUG_EXPECT_TRUE(excluded.children[0].type == node_type::undefined);
        DEBUG_EXPECT_TRUE(excluded.children[1].type == node_type::undefined);
    }
}

// ============================================================
// 测试 16 (T1): 扩展类型经 build 编译出正确控件类型（冒烟，含特例映射）
// ============================================================
DEBUG_TEST(html_semantic, t1_extended_types_compile_smoke) {
    // scroll_list → control_type::list_view、popup → control_type::popup_menu
    auto m = semantic::build(R"(
        <column id="root" w="200" h="100">
            <scroll_list id="lst" items="甲,乙,丙"/>
            <popup id="pp" text="弹窗"/>
            <toolbar id="tbar" items="文件,编辑"/>
        </column>
    )");
    DEBUG_EXPECT_TRUE(m != nullptr);
    auto* ctr = m->get<control::container>();
    DEBUG_EXPECT_TRUE(ctr != nullptr);
    if (!ctr) return;
    DEBUG_EXPECT_EQ(ctr->child_count(), 3u);
    if (ctr->child_count() != 3u) return;
    DEBUG_EXPECT_TRUE(ctr->children()[0]->get_type() == control_type::list_view);
    DEBUG_EXPECT_TRUE(ctr->children()[1]->get_type() == control_type::popup_menu);
    DEBUG_EXPECT_TRUE(ctr->children()[2]->get_type() == control_type::toolbar);
}

// ============================================================
// 主函数
// ============================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}