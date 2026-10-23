// ==============================================================================
// engine/ecs/system.cpp —— 系统表非模板实现（r5.3 系统调度层）
//
// 落地 include/engine/ecs/system.h 的设计：
//   · add：重名 already_exists / 空函数 invalid_argument 先行判定（均在任何
//     表变更之前返回）→ upper_bound 定位插入，使 entries_ 恒为执行序
//     （order 升序、同 order 按注册序——插入即排序，稳定序无需每帧重排）；
//   · run：按 entries_ 序逐个串行调用 fn(world&, frame_index)；空表成功空转；
//     系统异常不在本层捕获（对齐 engineLoop::update 的 future 传播口径）；
//   · has：线性按名查找（系统数量为 O(百级) 的注册序表，不引入额外索引）。
// ==============================================================================

#include "engine/ecs/system.h"

#include <algorithm>
#include <utility>

namespace engine::ecs {

// ==============================================================================
// 注册（稳定序插入）
// ==============================================================================
mylib::result<void> systemTable::add(std::string name,
                                     std::function<void(world&, uint64_t)> fn,
                                     int order) {
    // ── 前置判定（均在任何表变更之前返回，失败不留半状态）────────────────────
    if (has(name)) {
        return mylib::result<void>::failure(
            mylib::error_code::already_exists,
            std::string("register_system: 系统名已存在: ") + name);
    }
    if (!fn) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            std::string("register_system: 系统函数为空: ") + name);
    }

    // ── 稳定序插入：upper_bound 落到「第一个 order 更大者」之前 ───────────────
    // 同 order 的既有元素全部位于该位置之前 ⇒ 新元素排在其后，恰为「同 order
    // 按注册序（后注册后执行）」；不同 order 维持升序。entries_ 插入前后恒有序。
    systemEntry entry;
    entry.info.name = std::move(name);
    entry.info.order = order;
    entry.fn = std::move(fn);
    const auto at = std::upper_bound(
        entries_.begin(), entries_.end(), order,
        [](int o, const systemEntry& s) { return o < s.info.order; });
    entries_.insert(at, std::move(entry));
    return mylib::result<void>::success();
}

// ==============================================================================
// 按序串行执行（空表成功空转）
// ==============================================================================
mylib::result<void> systemTable::run(world& w, uint64_t frame_index) {
    for (auto& entry : entries_) {
        entry.fn(w, frame_index);  ///< 串行逐个调用；异常向上传播（文件头口径）
    }
    return mylib::result<void>::success();
}

// ==============================================================================
// 查询（谓词裸值）
// ==============================================================================
bool systemTable::has(const std::string& name) const {
    for (const auto& entry : entries_) {
        if (entry.info.name == name) {
            return true;
        }
    }
    return false;
}

} // namespace engine::ecs
