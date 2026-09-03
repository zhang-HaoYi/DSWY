// ============================================================================
// 主题令牌解析实现 —— WindowUI 声明式重构 S0 阶段
// ----------------------------------------------------------------------------
// 纯函数实现：解析只读 ui::theme_manager::palette()，不修改全局可变状态；
// 仅在「无并发主题切换」时方可安全地在后台线程调用（为后续 S3 异步无阻塞链路
// 预埋接口；若后台解析与主线程 set_active 并发切换主题，会构成数据竞争，
// 需在 S3 引入相应同步后消除）。
// 同时封装主题切换失效订阅：通过注册在 theme_manager 上的 on_changed 回调，
// 维护一组监听器（互斥保护 + 快照遍历），主题切换（palette 已为最新）时逐一通知。
// ============================================================================

#include "UI/declarative/theme_tokens.h"

#include <array>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "message/print.hpp"   // MES 日志（LOG_WARN 等）

namespace ui::declarative {

    namespace {

        // 所有令牌名，顺序与 theme_token 枚举一一对应。
        // 直接引用头文件中的 token_names 常量，避免双份字面量漂移。
        constexpr std::array<std::string_view, 20> k_token_names = {
            token_names::primary,                token_names::on_primary,
            token_names::primary_container,      token_names::on_primary_container,

            token_names::secondary,              token_names::on_secondary,
            token_names::secondary_container,    token_names::on_secondary_container,

            token_names::background,             token_names::on_background,
            token_names::surface,                token_names::on_surface,
            token_names::surface_variant,        token_names::on_surface_variant,

            token_names::outline,                token_names::outline_variant,

            token_names::error,                  token_names::on_error,

            token_names::shadow,                 token_names::scrim,
        };

        // 令牌名 → 枚举 的静态查找表
        const std::unordered_map<std::string_view, theme_token>& token_lookup() {
            static const auto map = [] {
                std::unordered_map<std::string_view, theme_token> m;
                for (size_t i = 0; i < k_token_names.size(); ++i) {
                    m.emplace(k_token_names[i], static_cast<theme_token>(i));
                }
                return m;
            }();
            return map;
        }
    }

    // ========================================================================
    // 令牌名 ↔ 枚举
    // ========================================================================

    const char* token_name(theme_token t) {
        const auto idx = static_cast<size_t>(t);
        if (idx < k_token_names.size()) {
            // string_view 指向的底层字符串来自编译期常量，安全返回 const char*
            return k_token_names[idx].data();
        }
        return "unknown";
    }

    std::optional<theme_token> token_from_name(const std::string& name) {
        const auto& map = token_lookup();
        const auto it = map.find(name);
        if (it == map.end()) {
            return std::nullopt;
        }
        return it->second;
    }

    // ========================================================================
    // 纯解析函数
    // ========================================================================

    // 读取当前 palette 中某枚举令牌对应的实际颜色字段。
    // 越界/未命名的枚举令牌返回 std::nullopt（表示未命中）。
    static std::optional<ui::color> resolve_enum(theme_token t, const ui::theme_palette& p) {
        switch (t) {
            case theme_token::primary:                return p.primary;
            case theme_token::on_primary:             return p.on_primary;
            case theme_token::primary_container:      return p.primary_container;
            case theme_token::on_primary_container:   return p.on_primary_container;

            case theme_token::secondary:              return p.secondary;
            case theme_token::on_secondary:           return p.on_secondary;
            case theme_token::secondary_container:    return p.secondary_container;
            case theme_token::on_secondary_container: return p.on_secondary_container;

            case theme_token::background:             return p.background;
            case theme_token::on_background:          return p.on_background;
            case theme_token::surface:                return p.surface;
            case theme_token::on_surface:             return p.on_surface;
            case theme_token::surface_variant:        return p.surface_variant;
            case theme_token::on_surface_variant:     return p.on_surface_variant;

            case theme_token::outline:                return p.outline;
            case theme_token::outline_variant:        return p.outline_variant;

            case theme_token::error:                  return p.error;
            case theme_token::on_error:               return p.on_error;

            case theme_token::shadow:                 return p.shadow;
            case theme_token::scrim:                  return p.scrim;

            default:                                  return std::nullopt;
        }
    }

    token_resolve resolve(theme_token t) {
        const auto& pal = ui::theme_manager::get().palette();
        const auto value = resolve_enum(t, pal);
        if (!value) {
            // 越界/未命名令牌：未命中，返回透明色，hit=false
            token_resolve miss;
            miss.value = ui::color::transparent();
            miss.hit = false;
            return miss;
        }
        token_resolve result;
        result.value = *value;
        result.hit = true;   // 枚举在合法范围内必然命中
        return result;
    }

    token_resolve resolve(const std::string& token) {
        const auto parsed = token_from_name(token);
        if (!parsed) {
            // 未知令牌：返回未命中标志，并记录警告日志
            LOG_WARN("未知主题令牌: {}", token);
            token_resolve miss;
            miss.value = ui::color::transparent();
            miss.hit = false;
            return miss;
        }
        return resolve(*parsed);
    }

    ui::color resolve_or_transparent(const std::string& token) {
        return resolve(token).value;   // 未命中时 resolve 已置 transparent
    }

    // ========================================================================
    // 主题切换失效订阅
    // ========================================================================

    namespace {

        // 监听器注册表（函数级静态单例，生命周期为程序全程）。
        // 使用互斥锁保护，避免并发 add/remove 与主题切换通知之间的数据竞争。
        struct listener_registry {
            std::mutex mutex;                          // 保护 listeners 的并发访问
            uint64_t next_id = 0;
            std::unordered_map<uint64_t, theme_change_listener> listeners;
            bool subscribed_to_theme = false;          // 是否已向 theme_manager 注册 on_changed
        };

        // 获取监听器注册表
        listener_registry& get_registry() {
            static listener_registry reg;
            return reg;
        }
    }

    uint64_t add_theme_listener(theme_change_listener cb) {
        auto& reg = get_registry();
        std::lock_guard<std::mutex> lock(reg.mutex);

        // 首次调用时，向 theme_manager 注册一次失效订阅回调
        if (!reg.subscribed_to_theme) {
            reg.subscribed_to_theme = true;
            ui::theme_manager::get().on_changed(
                [](const ui::theme& t) {
                    // 此时 palette 已为最新。先拷贝 listeners 快照再遍历，
                    // 避免回调内 add/remove 导致迭代器失效。
                    decltype(reg.listeners) snapshot;
                    {
                        auto& reg2 = get_registry();
                        std::lock_guard<std::mutex> lock2(reg2.mutex);
                        snapshot = reg2.listeners;
                    }
                    for (const auto& [id, listener] : snapshot) {
                        if (listener) {
                            listener(t);
                        }
                    }
                });
        }

        const uint64_t id = ++reg.next_id;
        reg.listeners[id] = std::move(cb);
        return id;
    }

    bool remove_theme_listener(uint64_t id) {
        auto& reg = get_registry();
        std::lock_guard<std::mutex> lock(reg.mutex);
        return reg.listeners.erase(id) > 0;
    }

} // namespace ui::declarative