#pragma once

#include "id/uid.hpp"
#include <functional>
#include <string>

namespace ui {

/**
 * @brief 窗口 ID 类型，薄封装 uid::UID
 *
 * 提供简洁的窗口标识接口，底层复用 uid::UID 的引用计数管理。
 */
class DSWY_API window_id {
public:
    window_id();
    explicit window_id(const std::string& name);

    /** @brief 获取数字 ID */
    long long value() const;

    /** @brief 获取名称（UUID 字符串） */
    std::string name() const;

    /** @brief 检查 ID 是否有效（非 empty） */
    bool is_valid() const;

    bool operator==(const window_id& o) const;
    bool operator!=(const window_id& o) const;
    bool operator<(const window_id& o) const;

    /** @brief 返回无效窗口 ID */
    static window_id invalid();

private:
    uid::UID m_uid;
};

struct window_id_hash {
    size_t operator()(const window_id& id) const {
        return std::hash<long long>{}(id.value());
    }
};

} // namespace ui