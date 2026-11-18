// processor.cpp - V3 T6 处理器链解析（stage 定序只在这里发生，运行期不排序）

#include "AI/neural_network/v3/run/processors/processor.h"

#include <algorithm>
#include <cctype>
#include <set>

namespace AI::neural_network::v3::run::processors {

namespace {

mylib::result<void> chain_fail(const std::string& msg) {
    return mylib::result<void>::failure(mylib::error_code::invalid_argument,
                                        "V3P1002 " + msg);
}

bool is_sep(char c) {
    return c == ',' || c == ';' || std::isspace(static_cast<unsigned char>(c)) != 0;
}

}  // namespace

std::vector<std::string> split_processor_spec(const std::string& spec) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : spec) {
        if (is_sep(c)) {
            if (!cur.empty()) {
                out.push_back(cur);
                cur.clear();
            }
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

mylib::result<ProcessorChain> resolve_processor_chain(const std::string& spec,
                                                      const registry::Registry& reg) {
    auto fail = [](const std::string& msg) {
        return mylib::result<ProcessorChain>::failure(
            mylib::error_code::invalid_argument, "V3P1002 " + msg);
    };
    ProcessorChain chain;
    chain.spec = spec;
    const auto keys = split_processor_spec(spec);
    if (keys.empty()) return fail("处理器链声明为空");

    std::set<std::string> seen;
    for (const auto& key : keys) {
        if (!seen.insert(key).second) {
            return fail("处理器链声明重复 key: " + key);
        }
        const registry::ProcessorDesc* desc = reg.find_processor(key);
        if (desc == nullptr) return fail("处理器未登记: " + key);
        if (desc->stage < 1 || desc->stage > kPipelineStageCount) {
            return fail("处理器 stage 非法（须 1..7）: " + key);
        }
        if (!desc->entry) return fail("处理器缺少函数入口: " + key);
        ProcessorChainEntry e;
        e.key = key;
        e.stage = desc->stage;
        e.stateful = desc->stateful;
        e.desc = desc;
        chain.entries.push_back(std::move(e));
    }
    // ★ 定序只在这一处发生：stage 升序、同 stage 按 key 字典序（确定性）。
    std::sort(chain.entries.begin(), chain.entries.end(),
              [](const ProcessorChainEntry& a, const ProcessorChainEntry& b) {
                  if (a.stage != b.stage) return a.stage < b.stage;
                  return a.key < b.key;
              });
    return mylib::result<ProcessorChain>::success(std::move(chain));
}

mylib::result<ProcessorChain> resolve_task_processor_chain(const Ir& ir,
                                                           const std::string& task_name,
                                                           const registry::Registry& reg) {
    for (const auto& t : ir.tasks) {
        if (t.name != task_name) continue;
        return resolve_processor_chain(t.post_processor, reg);
    }
    return mylib::result<ProcessorChain>::failure(
        mylib::error_code::invalid_argument,
        "V3P1002 IR 中不存在任务: " + task_name);
}

}  // namespace AI::neural_network::v3::run::processors
