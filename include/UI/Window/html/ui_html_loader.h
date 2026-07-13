#pragma once

/// @file ui_html_loader.h
/// @brief 从 HTML 字符串加载 Window UI 控件树

#include <string>
#include <string_view>
#include <memory>
#include <filesystem>
#include "ui_html_error.hpp"

// 前向声明
namespace ui { class scene; }
namespace ui::control { class control_base; }

namespace ui::html {

/// @brief 从 HTML 字符串加载并绑定到场景
ui_html_result<void> load_scene(scene& sc, std::string_view html_content);

/// @brief 从 HTML 字符串加载为独立控件树（不绑定场景）
ui_html_result<std::shared_ptr<control::control_base>> load_control(std::string_view html_content);

/// @brief 从文件加载到场景
ui_html_result<void> load_from_file(scene& sc, const std::filesystem::path& path);

} // namespace ui::html
