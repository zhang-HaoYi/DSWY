#pragma once

/**
 * @file i18n.h
 * @brief 终端UI国际化支持
 *
 * 提供终端UI组件的语言通配功能集成
 * 支持通过[中文文本]格式的占位符获取对应语言的翻译文本
 * 组件在默认状态下直接返回用户查询的文本内容
 * 无需初始化即可使用，未配置时自动回退到原文
 */

#include <string>
#include <string_view>

#ifndef TERMINAL_UI_I18N_ENABLED
#define TERMINAL_UI_I18N_ENABLED 1
#endif

#if TERMINAL_UI_I18N_ENABLED

#include "../../config/language.h"

namespace ui {
namespace terminal {

inline std::string tr(const std::string& text) {
    return config::lang(text);
}

inline std::string tr_format(const std::string& text) {
    return config::lang_format(text);
}

}
}

#else

namespace ui {
namespace terminal {

inline std::string tr(const std::string& text) {
    return text;
}

inline std::string tr_format(const std::string& text) {
    return text;
}

}
}

#endif