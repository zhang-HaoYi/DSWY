// model_manager.cpp - ModelManager 类别条目读取实现（T3 新增）
//
// 对接口见 include/AI/neural_network/models/model_manager.h。
// 既有历史内联方法仍保留在头文件；T3 新增的 load_class_names 委托与
// load_class_entries 实现落在本文件，遵守头源分离。

#include "AI/neural_network/models/model_manager.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace AI::neural_network {

mylib::result<std::vector<std::string>> ModelManager::load_class_names(
        const std::string& model_name) const {
    auto entries = load_class_entries(model_name);
    if (!entries.ok()) {
        return mylib::result<std::vector<std::string>>::failure(
            entries.error(), entries.message());
    }
    return mylib::result<std::vector<std::string>>::success(entries.value().names());
}

mylib::result<ClassEntries> ModelManager::load_class_entries(
        const std::string& model_name) const {
    auto path = get_model_dir(model_name) / "class_name.txt";
    if (!std::filesystem::exists(path)) {
        return mylib::result<ClassEntries>::success(ClassEntries{});
    }

    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        return mylib::result<ClassEntries>::failure(
            mylib::error_code::io_error,
            "Failed to open class_name.txt: " + path.string());
    }

    std::ostringstream content;
    content << file.rdbuf();
    auto parsed = parse_class_entries(content.str());
    if (!parsed.ok()) {
        return mylib::result<ClassEntries>::failure(
            mylib::error_code::parse_error,
            "Invalid class_name.txt: " + path.string() + ": " + parsed.message());
    }
    return parsed;
}

}  // namespace AI::neural_network
