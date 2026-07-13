/// @file json_value.cpp
/// @brief JSON 值类型实现（预留）

#include "parser/json/json_value.h"
#include <stdexcept>

namespace parser::json {

value_type json_value::type() const {
    return std::visit([](const auto& v) -> value_type {
        using T = std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T, std::nullptr_t>) return value_type::null;
        else if constexpr (std::is_same_v<T, bool>) return value_type::boolean;
        else if constexpr (std::is_same_v<T, double>) return value_type::number;
        else if constexpr (std::is_same_v<T, std::string>) return value_type::string;
        else if constexpr (std::is_same_v<T, array_type>) return value_type::array;
        else if constexpr (std::is_same_v<T, object_type>) return value_type::object;
        return value_type::null;
    }, data_);
}

bool json_value::as_bool() const {
    if (auto* p = std::get_if<bool>(&data_)) return *p;
    throw std::runtime_error("json_value 不是布尔类型");
}

double json_value::as_number() const {
    if (auto* p = std::get_if<double>(&data_)) return *p;
    throw std::runtime_error("json_value 不是数字类型");
}

int json_value::as_int() const {
    return static_cast<int>(as_number());
}

const std::string& json_value::as_string() const {
    if (auto* p = std::get_if<std::string>(&data_)) return *p;
    throw std::runtime_error("json_value 不是字符串类型");
}

const json_value::array_type& json_value::as_array() const {
    if (auto* p = std::get_if<array_type>(&data_)) return *p;
    throw std::runtime_error("json_value 不是数组类型");
}

const json_value::object_type& json_value::as_object() const {
    if (auto* p = std::get_if<object_type>(&data_)) return *p;
    throw std::runtime_error("json_value 不是对象类型");
}

const json_value& json_value::operator[](const std::string& key) const {
    static const json_value null_value;
    const auto& obj = as_object();
    auto it = obj.find(key);
    return (it != obj.end()) ? it->second : null_value;
}

json_value& json_value::operator[](const std::string& key) {
    if (type() != value_type::object) {
        data_ = object_type{};
    }
    return std::get<object_type>(data_)[key];
}

const json_value& json_value::operator[](std::size_t index) const {
    const auto& arr = as_array();
    if (index < arr.size()) return arr[index];
    throw std::out_of_range("json_value 数组越界");
}

json_value& json_value::operator[](std::size_t index) {
    if (type() != value_type::array) {
        data_ = array_type{};
    }
    auto& arr = std::get<array_type>(data_);
    if (index >= arr.size()) {
        arr.resize(index + 1);
    }
    return arr[index];
}

std::size_t json_value::size() const {
    switch (type()) {
        case value_type::array:  return as_array().size();
        case value_type::object: return as_object().size();
        case value_type::null:   return 0;
        default:                 return 1;
    }
}

} // namespace parser::json
