// gpu_path_telemetry.cpp - GPU 路径遥测实现（见头文件的设计说明）
//
// 纯观测 + 计数：不参与任何控制流；回退原因按 (算子, 类别) 去重后首次打印，计数每 2 的幂再提示。

#include "AI/neural_network/compute/gpu_path_telemetry.h"

#include "message/print.hpp"

#include <map>
#include <mutex>
#include <utility>

namespace AI::neural_network::diagnostics {
namespace {

// 台账状态（进程级单例；函数内 static 保证初始化顺序安全）
struct telemetry_state {
    std::mutex mtx;
    std::map<std::pair<std::string, std::string>, gpu_fallback_entry> fallbacks;  // (op, category)
    std::map<std::string, uint64_t> rb_attempts;   // op → 尝试次数
    std::map<std::string, uint64_t> rb_successes;  // op → 成功次数
    uint64_t rb_attempts_total  = 0;
    uint64_t rb_successes_total = 0;
};

telemetry_state& state() {
    static telemetry_state s;
    return s;
}

// 2 的幂判定（1、2、4、8…）：长训下的「对数级」提示节奏
bool is_power_of_two(uint64_t v) {
    return v != 0 && (v & (v - 1)) == 0;
}

}  // namespace

// ==============================================================================
// 回退台账
// ==============================================================================

void note_gpu_fallback(const char* op, const std::string& category,
                       const std::string& detail) {
    const std::string op_s = (op != nullptr) ? std::string(op) : std::string("?");

    uint64_t count = 0;
    bool     report = false;
    bool     first = false;
    {
        std::lock_guard<std::mutex> lk(state().mtx);
        auto key = std::make_pair(op_s, category);
        auto it = state().fallbacks.find(key);
        if (it == state().fallbacks.end()) {
            gpu_fallback_entry e;
            e.op = op_s;
            e.category = category;
            e.detail = detail;
            e.count = 1;
            state().fallbacks.emplace(std::move(key), std::move(e));
            first = true;
            report = true;
        } else {
            count = ++it->second.count;
            // 首次已由 `first` 分支处理；此后仅每 2 的幂提示（避免洪泛又保留量级可见性）
            report = is_power_of_two(count);
        }
        if (first) count = 1;
    }

    if (!report) return;
    if (first) {
        // 首次：带上类别与具体消息（此后同类回退静默计数）
        print(MES::_war,
              "<NN_GPU> [回退可见化] 算子={} 类别={} 累计=1（同一组合仅首次与 2 的幂次提示）原因={}",
              op_s, category, detail);
    } else {
        print(MES::_war, "<NN_GPU> [回退可见化] 算子={} 类别={} 累计={}", op_s, category, count);
    }
}

uint64_t gpu_fallback_count(const char* op, const std::string& category) {
    const std::string op_s = (op != nullptr) ? std::string(op) : std::string("?");
    std::lock_guard<std::mutex> lk(state().mtx);
    auto it = state().fallbacks.find(std::make_pair(op_s, category));
    return (it == state().fallbacks.end()) ? 0 : it->second.count;
}

uint64_t gpu_fallback_count_for_op(const char* op) {
    const std::string op_s = (op != nullptr) ? std::string(op) : std::string("?");
    std::lock_guard<std::mutex> lk(state().mtx);
    uint64_t sum = 0;
    for (const auto& kv : state().fallbacks) {
        if (kv.first.first == op_s) sum += kv.second.count;
    }
    return sum;
}

uint64_t gpu_fallback_total() {
    std::lock_guard<std::mutex> lk(state().mtx);
    uint64_t sum = 0;
    for (const auto& kv : state().fallbacks) sum += kv.second.count;
    return sum;
}

std::vector<gpu_fallback_entry> gpu_fallback_snapshot() {
    std::lock_guard<std::mutex> lk(state().mtx);
    std::vector<gpu_fallback_entry> out;
    out.reserve(state().fallbacks.size());
    for (const auto& kv : state().fallbacks) out.push_back(kv.second);
    return out;
}

// ==============================================================================
// GPU 常驻路径命中计数
// ==============================================================================

void note_gpu_resident_backward(const char* op, bool ok) {
    const std::string op_s = (op != nullptr) ? std::string(op) : std::string("?");
    std::lock_guard<std::mutex> lk(state().mtx);
    ++state().rb_attempts[op_s];
    ++state().rb_attempts_total;
    if (ok) {
        ++state().rb_successes[op_s];
        ++state().rb_successes_total;
    }
}

uint64_t gpu_resident_backward_attempts(const char* op) {
    std::lock_guard<std::mutex> lk(state().mtx);
    if (op == nullptr) return state().rb_attempts_total;
    auto it = state().rb_attempts.find(std::string(op));
    return (it == state().rb_attempts.end()) ? 0 : it->second;
}

uint64_t gpu_resident_backward_successes(const char* op) {
    std::lock_guard<std::mutex> lk(state().mtx);
    if (op == nullptr) return state().rb_successes_total;
    auto it = state().rb_successes.find(std::string(op));
    return (it == state().rb_successes.end()) ? 0 : it->second;
}

// ==============================================================================
// 公共
// ==============================================================================

void reset_gpu_telemetry() {
    std::lock_guard<std::mutex> lk(state().mtx);
    state().fallbacks.clear();
    state().rb_attempts.clear();
    state().rb_successes.clear();
    state().rb_attempts_total  = 0;
    state().rb_successes_total = 0;
}

}  // namespace AI::neural_network::diagnostics
