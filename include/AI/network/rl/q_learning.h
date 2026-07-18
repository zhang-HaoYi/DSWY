#pragma once

#include <vector>
#include <unordered_map>
#include <functional>
#include <random>
#include <cmath>
#include <algorithm>
#include <optional>
#include <fstream>
#include <nlohmann/json.hpp>
#include "../core/error.h"

namespace AI::network::rl {

template<typename State, typename Action>
struct q_learning_value {
    State state;
    Action action;
    float value = 0.0f;
    q_learning_value* font = nullptr;
    q_learning_value* back = nullptr;
};

template<typename State, typename Action>
struct q_learning {
    std::vector<q_learning_value<State, Action>> table;
};

template<typename State, typename Action>
class q_learning_agent {
public:
    using q_entry = q_learning_value<State, Action>;
    using q_table = q_learning<State, Action>;

    struct config {
        float alpha = 0.1f;
        float gamma = 0.99f;
        float epsilon = 0.1f;
        float epsilon_decay = 0.999f;
        float epsilon_min = 0.01f;
        float initial_q = 0.0f;
    };

private:
    q_table m_table;
    std::unordered_map<State, std::unordered_map<Action, size_t>> m_index;
    config m_config;
    std::mt19937 m_rng{std::random_device{}()};
    std::function<std::vector<Action>(const State&)> m_action_generator;

public:
    q_learning_agent() = default;

    explicit q_learning_agent(const config& cfg) : m_config(cfg) {}

    void set_config(const config& cfg) {
        m_config = cfg;
    }

    const config& get_config() const {
        return m_config;
    }

    void set_action_generator(std::function<std::vector<Action>(const State&)> generator) {
        m_action_generator = std::move(generator);
    }

    float get_q(const State& state, const Action& action) {
        auto state_it = m_index.find(state);
        if (state_it == m_index.end()) {
            return m_config.initial_q;
        }
        auto action_it = state_it->second.find(action);
        if (action_it == state_it->second.end()) {
            return m_config.initial_q;
        }
        return m_table.table[action_it->second].value;
    }

    void set_q(const State& state, const Action& action, float value) {
        auto state_it = m_index.find(state);
        if (state_it == m_index.end()) {
            size_t idx = m_table.table.size();
            m_table.table.push_back({state, action, value, nullptr, nullptr});
            m_index[state][action] = idx;
            return;
        }
        auto action_it = state_it->second.find(action);
        if (action_it == state_it->second.end()) {
            size_t idx = m_table.table.size();
            m_table.table.push_back({state, action, value, nullptr, nullptr});
            m_index[state][action] = idx;
            return;
        }
        m_table.table[action_it->second].value = value;
    }

    Action choose_action(const State& state, const std::vector<Action>& actions) {
        if (actions.empty()) {
            throw std::runtime_error("q_learning_agent: empty action list");
        }

        std::uniform_real_distribution<float> dist(0.0f, 1.0f);
        if (dist(m_rng) < m_config.epsilon) {
            std::uniform_int_distribution<size_t> action_dist(0, actions.size() - 1);
            return actions[action_dist(m_rng)];
        }

        return best_action(state, actions);
    }

    Action choose_action(const State& state) {
        if (!m_action_generator) {
            throw std::runtime_error("q_learning_agent: action generator not set");
        }
        return choose_action(state, m_action_generator(state));
    }

    Action best_action(const State& state, const std::vector<Action>& actions) {
        if (actions.empty()) {
            throw std::runtime_error("q_learning_agent: empty action list");
        }

        Action best = actions[0];
        float max_q = get_q(state, best);

        for (size_t i = 1; i < actions.size(); ++i) {
            float q = get_q(state, actions[i]);
            if (q > max_q) {
                max_q = q;
                best = actions[i];
            }
        }
        return best;
    }

    std::optional<Action> best_action(const State& state) {
        if (!m_action_generator) {
            return std::nullopt;
        }
        auto actions = m_action_generator(state);
        if (actions.empty()) {
            return std::nullopt;
        }
        return best_action(state, actions);
    }

    float max_q(const State& state, const std::vector<Action>& actions) {
        if (actions.empty()) {
            return m_config.initial_q;
        }
        float max_val = get_q(state, actions[0]);
        for (size_t i = 1; i < actions.size(); ++i) {
            max_val = std::max(max_val, get_q(state, actions[i]));
        }
        return max_val;
    }

    void update(const State& state, const Action& action, float reward, 
                const State& next_state, const std::vector<Action>& next_actions) {
        float current_q = get_q(state, action);
        float max_next_q = max_q(next_state, next_actions);
        float new_q = current_q + m_config.alpha * (reward + m_config.gamma * max_next_q - current_q);
        set_q(state, action, new_q);
    }

    void update(const State& state, const Action& action, float reward, const State& next_state) {
        std::vector<Action> next_actions;
        if (m_action_generator) {
            next_actions = m_action_generator(next_state);
        }
        update(state, action, reward, next_state, next_actions);
    }

    void update_terminal(const State& state, const Action& action, float reward) {
        float current_q = get_q(state, action);
        float new_q = current_q + m_config.alpha * (reward - current_q);
        set_q(state, action, new_q);
    }

    void decay_epsilon() {
        m_config.epsilon = std::max(m_config.epsilon_min, 
                                    m_config.epsilon * m_config.epsilon_decay);
    }

    void reset_epsilon() {
        m_config.epsilon = 0.1f;
    }

    size_t size() const {
        return m_table.table.size();
    }

    void clear() {
        m_table.table.clear();
        m_index.clear();
    }

    q_table& get_table() {
        return m_table;
    }

    const q_table& get_table() const {
        return m_table;
    }

    nlohmann::json to_json() const {
        nlohmann::json j;
        j["config"] = {
            {"alpha", m_config.alpha},
            {"gamma", m_config.gamma},
            {"epsilon", m_config.epsilon},
            {"epsilon_decay", m_config.epsilon_decay},
            {"epsilon_min", m_config.epsilon_min},
            {"initial_q", m_config.initial_q}
        };
        
        j["entries"] = nlohmann::json::array();
        for (const auto& entry : m_table.table) {
            j["entries"].push_back({
                {"state", entry.state},
                {"action", entry.action},
                {"value", entry.value}
            });
        }
        return j;
    }

    void from_json(const nlohmann::json& j) {
        clear();
        
        if (j.contains("config")) {
            m_config.alpha = j["config"].value("alpha", 0.1f);
            m_config.gamma = j["config"].value("gamma", 0.99f);
            m_config.epsilon = j["config"].value("epsilon", 0.1f);
            m_config.epsilon_decay = j["config"].value("epsilon_decay", 0.999f);
            m_config.epsilon_min = j["config"].value("epsilon_min", 0.01f);
            m_config.initial_q = j["config"].value("initial_q", 0.0f);
        }

        if (j.contains("entries")) {
            for (const auto& entry : j["entries"]) {
                State state = entry["state"].get<State>();
                Action action = entry["action"].get<Action>();
                float value = entry["value"].get<float>();
                set_q(state, action, value);
            }
        }
    }

    AI::network::result<void> save(const std::string& filename) const {
        std::ofstream file(filename);
        if (!file.is_open()) {
            return AI::network::result<void>::failure(
                AI::network::network_error::file_write_error,
                "无法打开文件进行写入: " + filename);
        }
        file << to_json().dump(2);
        return AI::network::result<void>::success();
    }

    AI::network::result<void> load(const std::string& filename) {
        std::ifstream file(filename);
        if (!file.is_open()) {
            return AI::network::result<void>::failure(
                AI::network::network_error::file_not_found,
                "无法打开文件进行读取: " + filename);
        }
        try {
            nlohmann::json j;
            file >> j;
            from_json(j);
        }
        catch (const std::exception& e) {
            return AI::network::result<void>::failure(
                AI::network::network_error::serialization_error,
                std::string("加载失败: ") + e.what());
        }
        return AI::network::result<void>::success();
    }
};

}
