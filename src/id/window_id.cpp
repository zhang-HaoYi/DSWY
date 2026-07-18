#include "ui/window/window_id.h"

namespace ui {

window_id::window_id()
    : m_uid() {}

window_id::window_id(const std::string& name)
    : m_uid(name) {}

long long window_id::value() const {
    return m_uid.get_uid();
}

std::string window_id::name() const {
    return m_uid.get_uuid();
}

bool window_id::is_valid() const {
    return m_uid.get_uuid() != "empty";
}

bool window_id::operator==(const window_id& o) const {
    return m_uid == o.m_uid;
}

bool window_id::operator!=(const window_id& o) const {
    return !(*this == o);
}

bool window_id::operator<(const window_id& o) const {
    return m_uid < o.m_uid;
}

window_id window_id::invalid() {
    return window_id();
}

} // namespace ui