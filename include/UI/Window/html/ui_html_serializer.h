#pragma once

/// @file ui_html_serializer.h
/// @brief Window UI 控件树序列化为 HTML 字符串

#include <string>
#include <filesystem>
#include "ui_html_error.hpp"

// 前向声明
namespace ui { class scene; }
namespace ui::control { class control_base; }

namespace ui::html {

/// @brief 将场景根控件列表序列化为 HTML 字符串
ui_html_result<std::string> save_scene(const scene& sc);

/// @brief 将单个控件树序列化为 HTML 字符串
ui_html_result<std::string> save_control(const control::control_base& ctrl);

/// @brief 将场景保存到 HTML 文件
ui_html_result<void> save_to_file(const scene& sc, const std::filesystem::path& path);

} // namespace ui::html
