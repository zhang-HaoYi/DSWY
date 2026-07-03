#include "message/core/message_tree.h"
#include <sstream>

namespace message::core {

std::vector<std::string> message_tree::split_path(const std::string& path) {
    std::vector<std::string> parts;
    std::istringstream iss(path);
    std::string part;
    while (std::getline(iss, part, '/')) {
        if (!part.empty()) {
            parts.push_back(part);
        }
    }
    return parts;
}

void message_tree::insert_pattern(trie_node* node,
                                   const std::vector<std::string>& parts,
                                   size_t depth,
                                   uint64_t id,
                                   callback_t callback) {
    if (depth == parts.size()) {
        node->callbacks.emplace_back(id, std::move(callback));
        return;
    }

    const std::string& key = parts[depth];
    if (node->children.find(key) == node->children.end()) {
        node->children[key] = std::make_unique<trie_node>();
    }
    insert_pattern(node->children[key].get(), parts, depth + 1, id, std::move(callback));
}

void message_tree::find_matches(const trie_node* node,
                                 const std::vector<std::string>& parts,
                                 size_t depth,
                                 std::vector<callback_t>& results) const {
    if (!node) return;

    // 收集当前节点的所有回调
    for (const auto& [id, cb] : node->callbacks) {
        results.push_back(cb);
    }

    if (depth == parts.size()) return;

    // 精确匹配
    auto it = node->children.find(parts[depth]);
    if (it != node->children.end()) {
        find_matches(it->second.get(), parts, depth + 1, results);
    }

    // + 通配符：匹配单级
    auto plus_it = node->children.find("+");
    if (plus_it != node->children.end()) {
        find_matches(plus_it->second.get(), parts, depth + 1, results);
    }

    // * 通配符：匹配任意剩余路径，直接收集回调
    auto star_it = node->children.find("*");
    if (star_it != node->children.end()) {
        for (const auto& [id, cb] : star_it->second->callbacks) {
            results.push_back(cb);
        }
    }
}

size_t message_tree::count_matches(const trie_node* node,
                                    const std::vector<std::string>& parts,
                                    size_t depth) const {
    if (!node) return 0;

    size_t count = node->callbacks.size();

    if (depth == parts.size()) return count;

    auto it = node->children.find(parts[depth]);
    if (it != node->children.end()) {
        count += count_matches(it->second.get(), parts, depth + 1);
    }

    auto plus_it = node->children.find("+");
    if (plus_it != node->children.end()) {
        count += count_matches(plus_it->second.get(), parts, depth + 1);
    }

    auto star_it = node->children.find("*");
    if (star_it != node->children.end()) {
        count += star_it->second->callbacks.size();
    }

    return count;
}

bool message_tree::remove_id(trie_node* node, uint64_t id) {
    if (!node) return false;

    bool removed = false;
    for (auto it = node->callbacks.begin(); it != node->callbacks.end(); ) {
        if (it->first == id) {
            it = node->callbacks.erase(it);
            removed = true;
        } else {
            ++it;
        }
    }

    for (auto& [key, child] : node->children) {
        if (remove_id(child.get(), id)) {
            removed = true;
        }
    }

    return removed;
}

uint64_t message_tree::subscribe(const std::string& pattern, callback_t callback) {
    std::unique_lock lock(mtx_);
    uint64_t id = next_id_++;
    auto parts = split_path(pattern);
    insert_pattern(root_.get(), parts, 0, id, std::move(callback));
    return id;
}

void message_tree::unsubscribe(uint64_t id) {
    std::unique_lock lock(mtx_);
    remove_id(root_.get(), id);
}

void message_tree::publish(const std::string& topic, const std::string& data) {
    std::vector<callback_t> callbacks;
    {
        std::shared_lock lock(mtx_);
        auto parts = split_path(topic);
        find_matches(root_.get(), parts, 0, callbacks);
    }
    // 在锁外执行回调，避免死锁
    for (const auto& cb : callbacks) {
        cb(topic, data);
    }
}

size_t message_tree::match_count(const std::string& topic) const {
    std::shared_lock lock(mtx_);
    auto parts = split_path(topic);
    return count_matches(root_.get(), parts, 0);
}

void message_tree::clear() {
    std::unique_lock lock(mtx_);
    root_ = std::make_unique<trie_node>();
}

size_t message_tree::subscription_count() const {
    std::shared_lock lock(mtx_);
    // 简化实现：遍历统计
    std::function<size_t(const trie_node*)> count = [&](const trie_node* node) -> size_t {
        size_t c = node->callbacks.size();
        for (const auto& [key, child] : node->children) {
            c += count(child.get());
        }
        return c;
    };
    return count(root_.get());
}

} // namespace message::core
