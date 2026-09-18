#pragma once
// ============================================================================
// @file model_selector.h
// @brief 灵枢 · 模型选择器（scroll_list 滚动列表 + API 配置持久化）
// ============================================================================

#include "UI/Window/scene.h"
#include "UI/Window/control/base.h"
#include "ling_shu/api.h"
#include <functional>
#include <vector>
#include <string>

namespace ui { namespace control { class scroll_list; } }

namespace ling_shu {

struct model_selector {
    // ---- 触发按钮 ----
    ui::control::button* trigger_btn = nullptr;

    // ---- 下拉列表（scroll_list：滚轮滚动 + 滚动条 + 点击选择，向上弹出）----
    ui::control::panel*  dropdown_bg = nullptr;
    ui::control::scroll_list* dropdown_list = nullptr;
    ui::control::button* add_model_btn = nullptr;   // 固定在面板底部
    int dropdown_max_visible = 6;   // 最多显示几条（小于常见模型数，保证列表可滚）

    // ---- API 配置弹窗 ----
    ui::control::panel*       popup_bg = nullptr;
    ui::control::label*       popup_title = nullptr;
    ui::control::text_input*  api_url_input = nullptr;
    ui::control::text_input*  api_key_input = nullptr;
    ui::control::button*      popup_fetch = nullptr;
    ui::control::button*      popup_cancel = nullptr;
    ui::control::label*       popup_status = nullptr;

    // ---- 状态 ----
    bool dropdown_open = false;
    bool popup_open = false;
    bool models_cached = false;   // 模型列表已拉取缓存（展开时避免每次重新请求卡顿）
    std::string current_model;
    std::vector<std::string> available_models;
    int btn_x = 0, btn_y = 0, btn_w = 0, btn_h = 0;
    int parent_x = 0, parent_y = 0, parent_w = 0, parent_h = 0;
    ui::scene* scene_ = nullptr; // 宿主场景（动态列表项控件注册用）

    // ---- 回调 ----
    std::function<void(const std::string&)> on_model_selected;
    std::function<std::vector<std::string>(const std::string&, const std::string&)> on_connect;
    // 展开下拉时拉取模型列表（由视图层接到 chat_service::list_models）
    std::function<std::vector<std::string>()> on_fetch_models;

    void build(ui::scene& sc, const std::string& initial_model);
    void refresh_models(const std::vector<std::string>& models);
    // 使缓存失效：API 配置变更后调用，下次展开下拉时重新拉取模型列表
    void invalidate_models() { models_cached = false; }
    void toggle_dropdown();
    void show_add_popup();
    void hide_add_popup();
    void set_parent_area(int x, int y, int w, int h) {
        parent_x = x; parent_y = y; parent_w = w; parent_h = h;
    }
    void relayout(int x, int y, int w, int h);

private:
    // 把 available_models 填充进 scroll_list 并同步选中态
    void fill_list();
};

} // namespace ling_shu
