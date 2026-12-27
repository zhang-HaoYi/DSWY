#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "render_target.h"
#include "fullscreen_quad.h"
#include "../../message/print.hpp"
#include <string>
#include <memory>
#include <functional>
#include <unordered_map>
#include <any>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace postprocess {

    // 后处理效果质量级别
    enum class effect_quality {
        low,        // 低质量（移动端/性能优先）
        medium,     // 中等质量（默认）
        high,       // 高质量
        ultra       // 超高质量（离线渲染）
    };

    // 后处理效果参数类型
    enum class param_type {
        float_val,
        int_val,
        bool_val,
        vec2_val,
        vec3_val,
        vec4_val,
        string_val
    };

    // 后处理效果参数
    struct effect_param {
        std::string name;           // 参数名称
        param_type type;            // 参数类型
        std::any value;             // 参数值
        float min_val = 0.0f;       // 最小值（数值类型）
        float max_val = 1.0f;       // 最大值（数值类型）
        std::string description;    // 参数描述

        // 创建浮点参数
        static effect_param make_float(const std::string& name, float value,
                                        float min_v = 0.0f, float max_v = 1.0f,
                                        const std::string& desc = "") {
            effect_param p;
            p.name = name;
            p.type = param_type::float_val;
            p.value = value;
            p.min_val = min_v;
            p.max_val = max_v;
            p.description = desc;
            return p;
        }

        // 创建布尔参数
        static effect_param make_bool(const std::string& name, bool value,
                                       const std::string& desc = "") {
            effect_param p;
            p.name = name;
            p.type = param_type::bool_val;
            p.value = value;
            p.description = desc;
            return p;
        }

        // 获取浮点值
        float as_float() const {
            return std::any_cast<float>(value);
        }

        // 获取布尔值
        bool as_bool() const {
            return std::any_cast<bool>(value);
        }
    };

    // 后处理效果基类
    // 所有具体效果（色调映射、泛光、色彩校正等）都继承此类
    class post_effect {
    public:
        using ptr = std::shared_ptr<post_effect>;

        post_effect(const std::string& name = "unnamed_effect")
            : name_(name), enabled_(true), quality_(effect_quality::medium) {}

        virtual ~post_effect() = default;

        // 获取效果名称
        const std::string& get_name() const { return name_; }

        // 启用/禁用效果
        void set_enabled(bool enabled) { enabled_ = enabled; }
        bool is_enabled() const { return enabled_; }

        // 设置质量级别
        void set_quality(effect_quality quality) { quality_ = quality; }
        effect_quality get_quality() const { return quality_; }

        // 设置参数
        template<typename T>
        void set_param(const std::string& name, const T& value) {
            auto it = params_.find(name);
            if (it != params_.end()) {
                it->second.value = value;
            }
        }

        // 获取参数
        const effect_param* get_param(const std::string& name) const {
            auto it = params_.find(name);
            return it != params_.end() ? &it->second : nullptr;
        }

        // 获取所有参数
        const std::unordered_map<std::string, effect_param>& get_params() const {
            return params_;
        }

        // 初始化效果（创建着色器、设置资源等）
        virtual bool initialize(fullscreen_quad* quad) {
            quad_ = quad;
            return true;
        }

        // 应用效果：从输入纹理读取，渲染到输出帧缓冲区
        // input_texture_id: 输入场景颜色纹理的OpenGL ID
        // output_fbo: 输出帧缓冲区ID（0表示默认帧缓冲区）
        // width/height: 渲染目标尺寸
        virtual void apply(GLuint input_texture_id, GLuint output_fbo,
                          uint32_t width, uint32_t height) = 0;

        // 关闭效果（释放资源）
        virtual void shutdown() {}

        // 窗口大小变化时调用
        virtual void on_resize(uint32_t /*width*/, uint32_t /*height*/) {}

    protected:
        // 注册参数
        void register_param(const effect_param& param) {
            params_[param.name] = param;
        }

        std::string name_;                                      // 效果名称
        bool enabled_;                                          // 是否启用
        effect_quality quality_;                                // 质量级别
        std::unordered_map<std::string, effect_param> params_;  // 参数表
        fullscreen_quad* quad_ = nullptr;                       // 全屏四边形引用
    };

} // namespace postprocess
} // namespace rhi
