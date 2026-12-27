#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file error_recovery.h
 * @brief RHI层错误恢复管理器
 *
 * 集中管理RHI层运行时的错误处理与恢复策略，定义错误级别（信息/警告/错误/致命）、
 * 恢复操作类型（使用默认值/备用资源/重试/跳过/重新创建/禁用功能），
 * 并提供默认回退资源和安全创建资源的辅助函数。
 */

#include "types.h"
#include "device.h"
#include "resources.h"
#include "asset/material_data.h"
#include "asset/mesh_data.h"
#include "../message/print.hpp"
#include <string>
#include <memory>
#include <functional>
#include <glm/glm.hpp>
#include <vector>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {

    // 错误严重程度
    enum class error_severity {
        info,           // 信息（记录但继续）
        warning,        // 警告（使用降级方案）
        error,          // 错误（尝试恢复）
        fatal           // 致命错误（终止操作）
    };

    // 错误恢复操作类型
    enum class recovery_action {
        none,               // 不执行恢复
        use_default,        // 使用默认值
        use_fallback,       // 使用备用资源
        retry,              // 重试操作
        skip,               // 跳过当前项
        recreate,           // 重新创建资源
        disable_feature     // 禁用功能
    };

    // 错误上下文信息
    struct error_context {
        std::string operation;          // 操作名称
        std::string resource_name;      // 涉及资源名
        std::string detail;             // 详细信息
        error_severity severity;        // 严重程度
        recovery_action recovery;       // 恢复操作
        bool recovered = false;         // 是否已恢复

        error_context() : severity(error_severity::info), recovery(recovery_action::none) {}
    };

    // 错误恢复结果
    struct recovery_result {
        bool success = false;
        std::string message;
        recovery_action action_taken;
    };

    // 错误恢复回调类型
    using error_handler_callback = std::function<recovery_result(const error_context&)>;

    // 错误恢复管理器
    // 集中管理RHI层的错误恢复策略，提供默认回退资源
    // 支持自定义错误处理器注册
    class error_recovery_manager {
    public:
        static error_recovery_manager& instance() {
            static error_recovery_manager mgr;
            return mgr;
        }

        // 注册全局错误处理器
        void set_error_handler(error_handler_callback handler) {
            global_handler_ = handler;
        }

        // 处理错误（返回恢复结果）
        recovery_result handle_error(const error_context& ctx) {
            // 记录错误
            log_error(ctx);

            // 先尝试全局处理器
            if (global_handler_) {
                auto result = global_handler_(ctx);
                if (result.success) {
                    print(MES::_log, "<ErrorRecovery> 已恢复: " + result.message);
                    return result;
                }
            }

            // 使用默认恢复策略
            return apply_default_recovery(ctx);
        }

        // 处理错误（便捷版本，结果返回bool）
        bool try_recover(const std::string& operation, const std::string& resource,
                         const std::string& detail, error_severity severity) {
            error_context ctx;
            ctx.operation = operation;
            ctx.resource_name = resource;
            ctx.detail = detail;
            ctx.severity = severity;

            auto result = handle_error(ctx);
            return result.success;
        }

        // 获取默认材质数据
        static asset::material_data get_default_material_data() {
            return asset::material_data::create_default();
        }

        // 获取默认纹理数据（1x1白色像素）
        static std::vector<uint8_t> get_default_texture_data() {
            // RGBA 白色像素
            return {255, 255, 255, 255};
        }

        // 获取回退纹理格式
        static texture_format get_fallback_texture_format() {
            return texture_format::r8g8b8a8_unorm;
        }

        // 获取回退纹理尺寸
        static extents3d get_fallback_texture_size() {
            return {1, 1, 1};
        }

        // 验证纹理格式是否支持（使用设备抽象接口）
        static bool is_texture_format_supported(device* dev, texture_format format) {
            if (!dev) return false;
            return dev->supports_texture_format(format);
        }

        // 尝试回退纹理格式
        static texture_format get_fallback_format(device* dev, texture_format requested) {
            if (is_texture_format_supported(dev, requested)) {
                return requested;
            }
            print(MES::_war, "<ErrorRecovery> 纹理格式不支持，使用回退格式");
            return texture_format::r8g8b8a8_unorm;
        }

        // 设置最大重试次数
        void set_max_retries(int max_retries) {
            max_retries_ = max_retries;
        }

        // 获取错误统计
        struct error_statistics {
            size_t total_errors = 0;
            size_t recovered_errors = 0;
            size_t fatal_errors = 0;
            std::vector<std::string> recent_errors;  // 最近10条错误
        };

        error_statistics get_statistics() const {
            return stats_;
        }

        // 重置统计
        void reset_statistics() {
            stats_ = error_statistics{};
        }

        // 获取错误历史（最多保留指定条数）
        std::vector<error_context> get_error_history(size_t max_count = 10) const {
            std::vector<error_context> result;
            size_t start = error_history_.size() > max_count ?
                           error_history_.size() - max_count : 0;
            for (size_t i = start; i < error_history_.size(); ++i) {
                result.push_back(error_history_[i]);
            }
            return result;
        }

    private:
        error_recovery_manager()
            : max_retries_(3) {}

        void log_error(const error_context& ctx) {
            stats_.total_errors++;
            if (ctx.severity == error_severity::fatal) {
                stats_.fatal_errors++;
            }
            if (ctx.recovered) {
                stats_.recovered_errors++;
            }

            error_history_.push_back(ctx);
            if (error_history_.size() > 100) {
                error_history_.erase(error_history_.begin());
            }

            if (stats_.recent_errors.size() >= 10) {
                stats_.recent_errors.erase(stats_.recent_errors.begin());
            }
            stats_.recent_errors.push_back(
                "[" + std::to_string(static_cast<int>(ctx.severity)) + "] " +
                ctx.operation + ": " + ctx.detail
            );

            // 根据严重程度输出
            switch (ctx.severity) {
                case error_severity::fatal:
                    print(MES::_err, "<ErrorRecovery:FATAL> " + ctx.operation + " - " + ctx.detail);
                    break;
                case error_severity::error:
                    print(MES::_err, "<ErrorRecovery:ERROR> " + ctx.operation + " - " + ctx.detail);
                    break;
                case error_severity::warning:
                    print(MES::_war, "<ErrorRecovery:WARN> " + ctx.operation + " - " + ctx.detail);
                    break;
                default:
                    print(MES::_log, "<ErrorRecovery:INFO> " + ctx.operation + " - " + ctx.detail);
                    break;
            }
        }

        recovery_result apply_default_recovery(const error_context& ctx) {
            recovery_result result;
            result.action_taken = recovery_action::none;

            switch (ctx.severity) {
                case error_severity::fatal: {
                    result.success = false;
                    result.message = "致命错误，无法恢复: " + ctx.detail;
                    break;
                }
                case error_severity::error: {
                    // 对error级别尝试使用默认值恢复
                    result.action_taken = recovery_action::use_default;
                    result.success = true;
                    result.message = "使用默认值恢复: " + ctx.operation;
                    break;
                }
                case error_severity::warning: {
                    // 对warning使用回退方案
                    result.action_taken = recovery_action::use_fallback;
                    result.success = true;
                    result.message = "使用回退方案: " + ctx.operation;
                    break;
                }
                case error_severity::info:
                default: {
                    result.action_taken = recovery_action::none;
                    result.success = true;
                    result.message = "记录信息: " + ctx.operation;
                    break;
                }
            }

            return result;
        }

        int max_retries_;
        error_handler_callback global_handler_;
        error_statistics stats_;
        std::vector<error_context> error_history_;
    };

    // 便捷辅助函数
    namespace error_util {

        // 安全加载纹理（失败时返回nullptr并记录）
        inline std::unique_ptr<texture> safe_create_texture(
            device* dev,
            texture_type type,
            texture_format format,
            extents3d extents,
            uint32_t mip_levels = 1,
            texture_usage usage = texture_usage::sampled) {

            if (!dev) {
                error_recovery_manager::instance().try_recover(
                    "纹理创建", "unknown",
                    "设备为空", error_severity::error);
                return nullptr;
            }

            // 验证并回退格式
            auto valid_format = error_recovery_manager::get_fallback_format(dev, format);

            try {
                auto tex = dev->create_texture(type, valid_format, extents,
                                                mip_levels, 1, usage);
                if (!tex) {
                    error_recovery_manager::instance().try_recover(
                        "纹理创建", "texture",
                        "创建返回null", error_severity::error);
                }
                return tex;
            } catch (const std::exception& e) {
                error_recovery_manager::instance().try_recover(
                    "纹理创建", "texture",
                    std::string("异常: ") + e.what(), error_severity::error);
                return nullptr;
            }
        }

        // 安全创建缓冲区（失败时返回nullptr并记录）
        inline std::unique_ptr<buffer> safe_create_buffer(
            device* dev,
            size_t size,
            buffer_type type,
            buffer_usage usage,
            memory_property properties) {

            if (!dev) {
                error_recovery_manager::instance().try_recover(
                    "缓冲区创建", "unknown",
                    "设备为空", error_severity::error);
                return nullptr;
            }

            try {
                auto buf = dev->create_buffer(size, type, usage, properties);
                if (!buf) {
                    error_recovery_manager::instance().try_recover(
                        "缓冲区创建", "buffer",
                        "创建返回null，大小=" + std::to_string(size),
                        error_severity::error);
                }
                return buf;
            } catch (const std::exception& e) {
                error_recovery_manager::instance().try_recover(
                    "缓冲区创建", "buffer",
                    std::string("异常: ") + e.what(), error_severity::error);
                return nullptr;
            }
        }

        // 安全创建管线（失败时返回nullptr并记录）
        inline std::unique_ptr<graphics_pipeline> safe_create_graphics_pipeline(
            device* dev,
            pipeline_layout* layout,
            render_pass* render_pass) {

            if (!dev) {
                error_recovery_manager::instance().try_recover(
                    "管线创建", "pipeline",
                    "设备为空", error_severity::error);
                return nullptr;
            }

            try {
                graphics_pipeline_create_info pipe_info;
                pipe_info.name = "Recovery Pipeline";
                auto pipeline = dev->create_graphics_pipeline(pipe_info, nullptr, nullptr, layout, render_pass);
                if (!pipeline) {
                    error_recovery_manager::instance().try_recover(
                        "管线创建", "pipeline",
                        "创建返回null", error_severity::error);
                }
                return pipeline;
            } catch (const std::exception& e) {
                error_recovery_manager::instance().try_recover(
                    "管线创建", "pipeline",
                    std::string("异常: ") + e.what(), error_severity::error);
                return nullptr;
            }
        }

        // 验证网格数据完整性
        inline bool validate_mesh_data(const asset::mesh_data& mesh) {
            if (!mesh.is_valid()) {
                error_recovery_manager::instance().try_recover(
                    "网格验证", mesh.name,
                    "网格数据无效", error_severity::error);
                return false;
            }

            // 检查顶点数据
            for (size_t i = 0; i < mesh.vertices.size(); ++i) {
                const auto& v = mesh.vertices[i];
                if (glm::any(glm::isnan(v.position)) ||
                    glm::any(glm::isinf(v.position))) {
                    error_recovery_manager::instance().try_recover(
                        "网格验证", mesh.name,
                        "顶点" + std::to_string(i) + "位置包含NaN或Inf",
                        error_severity::warning);
                }
            }

            // 检查索引范围
            for (size_t i = 0; i < mesh.indices.size(); ++i) {
                if (mesh.indices[i] >= mesh.vertices.size()) {
                    error_recovery_manager::instance().try_recover(
                        "网格验证", mesh.name,
                        "索引" + std::to_string(i) + "超出顶点范围",
                        error_severity::error);
                    return false;
                }
            }

            return true;
        }

        // 安全恢复材质数据（返回有效的材质数据）
        inline asset::material_data safe_get_material_data(
            const asset::material_data* data) {

            if (!data) {
                error_recovery_manager::instance().try_recover(
                    "材质获取", "material",
                    "材质数据为空，使用默认值", error_severity::warning);
                return error_recovery_manager::get_default_material_data();
            }
            return *data;
        }

    } // namespace error_util

} // namespace rhi
