// model_registry.cpp - 推理框架模型注册表实现

#include "AI/inference/model_registry.h"
#include <filesystem>

namespace AI {
namespace inference {

model_registry& model_registry::instance() {
    static model_registry reg;
    return reg;
}

bool model_registry::register_adapter(const std::string& name, creator_func creator) {
    if (name.empty() || !creator) return false;
    creators_[name] = std::move(creator);
    return true;
}

std::unique_ptr<model_adapter_base> model_registry::create_by_name(const std::string& name) const {
    auto it = creators_.find(name);
    if (it == creators_.end()) return nullptr;
    return it->second();
}

std::unique_ptr<model_adapter_base> model_registry::find(const std::string& path) const {
    std::string ext;
    try {
        ext = std::filesystem::path(path).extension().string();  // 含点号，如 ".pt"
    } catch (...) {
        ext = "";
    }

    // 1. 扩展名手动覆盖路由（最高优先级）
    if (!ext.empty()) {
        auto oit = overrides_.find(ext);
        if (oit != overrides_.end()) {
            auto a = create_by_name(oit->second);
            if (a && a->can_load(path)) return a;
        }
    }

    // 2. 顺序探测：调用所有注册适配器的 can_load()
    // 优先探测已注册顺序（先注册者优先命中）
    for (const auto& kv : creators_) {
        auto a = kv.second();
        if (a && a->can_load(path)) return a;
    }

    // 3. 全部失败
    return nullptr;
}

std::vector<std::string> model_registry::registered_names() const {
    std::vector<std::string> names;
    names.reserve(creators_.size());
    for (const auto& kv : creators_) names.push_back(kv.first);
    return names;
}

} // namespace inference
} // namespace AI