#pragma once

#include "label.h"
#include "../../../../config/language.h"

namespace ui {
namespace control {

class i18n_label : public label {
public:
    static constexpr control_type get_static_type() {
        return control_type::i18n_label;
    }

    static control_base* create() { return new i18n_label(); }

    control_type get_type() const override { return control_type::i18n_label; }

    i18n_label() = default;

    void set_source_text(const std::string& chinese_text) {
        source_text_ = chinese_text;
        update_translated_text();
    }

    const std::string& get_source_text() const {
        return source_text_;
    }

    void update_translation() {
        update_translated_text();
    }

    void render(ui_renderer* renderer) override {
        label::render(renderer);
    }

private:
    std::string source_text_;
    std::string translated_text_;

    void update_translated_text() {
        translated_text_ = config::lang(source_text_);
        label::set_text(translated_text_);
    }
};

class i18n_button : public button {
public:
    static constexpr control_type get_static_type() {
        return control_type::i18n_button;
    }

    static control_base* create() { return new i18n_button(); }

    control_type get_type() const override { return control_type::i18n_button; }

    i18n_button() = default;

    void set_source_text(const std::string& chinese_text) {
        source_text_ = chinese_text;
        update_translated_text();
    }

    const std::string& get_source_text() const {
        return source_text_;
    }

    void update_translation() {
        update_translated_text();
    }

private:
    std::string source_text_;

    void update_translated_text() {
        std::string translated = config::lang(source_text_);
        button::set_text(translated);
    }
};

} // namespace control
} // namespace ui
