#pragma once

/**
 * @file notification.hpp
 * @brief 桌面通知管理类
 *
 * 提供跨平台桌面通知功能：
 * - Windows: Shell_NotifyIconW (系统托盘气泡通知)
 * - Linux:   notify-send (libnotify CLI)
 * - macOS:   osascript (AppleScript)
 *
 * 与 console_manager 保持相同风格：单例模式 + MYLIB_API 导出
 */

#include <string>
#include <string_view>
#include "../config.hpp"

namespace MES {

    /**
     * @brief 通知配置结构体
     */
    struct notification_config {
        std::string title;                   ///< 通知标题
        std::string body;                    ///< 通知正文
        std::string app_name = "My_lib";     ///< 应用名称
        std::string icon_path;               ///< 可选图标路径（仅 Linux）
        enum class urgency { low, normal, critical } level = urgency::normal;
        unsigned timeout_ms = 5000;          ///< 显示时长（毫秒）
    };

    /**
     * @brief 桌面通知管理器
     *
     * 单例模式。通过 notify() 发送系统桌面通知。
     * 平台实现完全隔离在 notification.cpp 中。
     */
    class MYLIB_API notification_manager {
    public:
        static notification_manager& instance();
        ~notification_manager();

        /**
         * @brief 发送桌面通知（完整配置）
         * @param config 通知配置
         * @return 是否成功发送
         */
        bool notify(const notification_config& config);

        /**
         * @brief 发送桌面通知（便捷接口）
         * @param title  通知标题
         * @param body   通知正文
         * @param urgency 紧急程度
         * @return 是否成功发送
         */
        bool notify(std::string_view title, std::string_view body,
                    notification_config::urgency urgency = notification_config::urgency::normal);

        /**
         * @brief 检查当前平台是否支持桌面通知
         */
        [[nodiscard]] static bool is_available() noexcept;

        /**
         * @brief 获取当前使用的后端名称
         * @return "Shell_NotifyIconW" / "notify-send" / "osascript"
         */
        [[nodiscard]] static std::string_view backend_name() noexcept;

        /**
         * @brief 设置静默模式（取消所有通知）
         */
        void set_silent(bool silent) noexcept;

        /**
         * @brief 检查是否处于静默模式
         */
        [[nodiscard]] bool is_silent() const noexcept;

    private:
        notification_manager() = default;
        notification_manager(const notification_manager&) = delete;
        notification_manager& operator=(const notification_manager&) = delete;
        bool silent_ = false;
    };

    /**
     * @brief 便捷免费函数
     *
     * 等价于 notification_manager::instance().notify(title, body)
     */
    inline bool notify(std::string_view title, std::string_view body) {
        return notification_manager::instance().notify(title, body);
    }

}  // namespace MES
