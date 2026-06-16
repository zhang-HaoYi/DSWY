# 09 — 强化学习

> `q_learning_agent` 模板类、Q 表、epsilon-greedy 策略、JSON 持久化

## 设计理念

`q_learning_agent` 是一个完全模板化的 Q-Learning 智能体，支持任意状态/动作类型。
内置 epsilon-greedy 探索策略、Q 表链表结构、JSON 序列化。

---

## Q-Learning 智能体

**头文件**: `rl/q_learning.h`
**命名空间**: `AI::network::rl`

### `q_learning_agent` — 模板类

```cpp
template<typename State, typename Action>
class q_learning_agent {
public:
    using q_entry = q_learning_value<State, Action>;
    using q_table = q_learning<State, Action>;

    struct config {
        float alpha = 0.1f;            // 学习率
        float gamma = 0.99f;           // 折扣因子
        float epsilon = 0.1f;          // 探索率
        float epsilon_decay = 0.999f;  // epsilon 衰减率
        float epsilon_min = 0.01f;     // 最小探索率
        float initial_q = 0.0f;        // 初始 Q 值
    };

    // 构造
    q_learning_agent();
    explicit q_learning_agent(const config& cfg);

    // 配置
    void set_config(const config& cfg);
    const config& get_config() const;
    void set_action_generator(
        std::function<std::vector<Action>(const State&)> generator);

    // Q 值操作
    float get_q(const State& state, const Action& action);
    void set_q(const State& state, const Action& action, float value);

    // 动作选择（epsilon-greedy）
    Action choose_action(const State& state, const std::vector<Action>& actions);
    Action choose_action(const State& state);    // 使用 set_action_generator
    Action best_action(const State& state, const std::vector<Action>& actions);
    std::optional<Action> best_action(const State& state);

    // Q 值更新
    float max_q(const State& state, const std::vector<Action>& actions);
    void update(const State& state, const Action& action, float reward,
                const State& next_state, const std::vector<Action>& next_actions);
    void update(const State& state, const Action& action, float reward,
                const State& next_state);
    void update_terminal(const State& state, const Action& action, float reward);

    // 探索率管理
    void decay_epsilon();
    void reset_epsilon();

    // 状态查询
    size_t size() const;     // Q 表大小
    void clear();
    q_table& get_table();
    const q_table& get_table() const;

    // 持久化（JSON）
    nlohmann::json to_json() const;
    void from_json(const nlohmann::json& j);
    bool save(const std::string& filename) const;
    bool load(const std::string& filename);
};
```

---

## 配置参数

| 参数 | 默认值 | 说明 |
|------|--------|------|
| `alpha` | 0.1f | 学习率，控制新信息覆盖旧信息的速度 |
| `gamma` | 0.99f | 折扣因子，未来奖励的权重 |
| `epsilon` | 0.1f | 探索率，随机选择动作的概率 |
| `epsilon_decay` | 0.999f | 每次更新后 epsilon 衰减比例 |
| `epsilon_min` | 0.01f | 最小探索率 |
| `initial_q` | 0.0f | Q 表初始化值 |

---

## 动作选择策略

### epsilon-greedy

```cpp
// 以 epsilon 概率随机探索，1-epsilon 概率贪心
Action choose_action(const State& state, const std::vector<Action>& actions);
```

**流程**:

```
random() < epsilon
    ↓ Yes → 随机选择动作
    ↓ No  → 选择 Q 值最大的动作
```

### 纯贪心

```cpp
// 始终选择 Q 值最大的动作
Action best_action(const State& state, const std::vector<Action>& actions);
```

---

## Q 值更新公式

```
Q(s, a) ← Q(s, a) + α * [r + γ * max_a' Q(s', a') - Q(s, a)]
```

其中：
- `s` = 当前状态
- `a` = 当前动作
- `r` = 即时奖励
- `s'` = 下一状态
- `a'` = 下一状态的所有动作
- `α` = 学习率
- `γ` = 折扣因子

### 终止状态更新

```cpp
// 终止状态无下一状态，简化为：
Q(s, a) ← Q(s, a) + α * [r - Q(s, a)]
void update_terminal(const State& state, const Action& action, float reward);
```

---

## 使用示例

### 网格世界

```cpp
#include "AI/network/rl/q_learning.h"

using namespace AI::network::rl;

// 状态 = (x, y) 坐标
using State = std::pair<int, int>;

// 动作 = 方向
enum Action { UP, DOWN, LEFT, RIGHT };

// 创建智能体
q_learning_agent<State, Action> agent({
    .alpha = 0.1f,
    .gamma = 0.99f,
    .epsilon = 0.1f,
    .epsilon_decay = 0.999f,
    .epsilon_min = 0.01f
});

// 定义动作生成器
agent.set_action_generator([](const State& s) -> std::vector<Action> {
    return {UP, DOWN, LEFT, RIGHT};
});

// 训练循环
for (int episode = 0; episode < 1000; episode++) {
    State state = {0, 0};  // 起始位置

    while (!is_terminal(state)) {
        auto action = agent.choose_action(state);
        auto [next_state, reward] = env.step(state, action);

        if (is_terminal(next_state)) {
            agent.update_terminal(state, action, reward);
        } else {
            agent.update(state, action, reward, next_state);
        }

        state = next_state;
    }

    agent.decay_epsilon();  // 衰减探索率
}
```

### 简单离散状态

```cpp
// 状态和动作都是 int
q_learning_agent<int, int> agent;

agent.set_config({.alpha = 0.1f, .gamma = 0.99f, .epsilon = 0.2f});

// 手动设置 Q 值
agent.set_q(0, 1, 0.5f);  // 状态 0，动作 1 的 Q 值

// 训练
agent.update(0, 1, 1.0f, 2, {0, 1, 2});  // 状态 0 → 动作 1 → 奖励 1.0 → 状态 2
```

---

## Q 表结构

### `q_learning_value` — Q 表条目

```cpp
template<typename State, typename Action>
struct q_learning_value {
    State state;
    Action action;
    float value = 0.0f;
    q_learning_value* font = nullptr;   // 链表前驱
    q_learning_value* back = nullptr;   // 链表后继
};
```

### `q_learning` — Q 表

```cpp
template<typename State, typename Action>
struct q_learning {
    std::vector<q_learning_value<State, Action>> table;
};
```

**内部使用双向链表**，支持高效插入和查找。

---

## 持久化

### JSON 序列化

```cpp
// 导出为 JSON
nlohmann::json j = agent.to_json();
std::string json_str = j.dump(2);

// 从 JSON 导入
nlohmann::json j = nlohmann::json::parse(json_str);
agent.from_json(j);
```

### 文件持久化

```cpp
// 保存到文件
agent.save("q_table.json");

// 从文件加载
q_learning_agent<int, int> new_agent;
new_agent.load("q_table.json");
```

**JSON 格式**:

```json
{
  "config": {
    "alpha": 0.1,
    "gamma": 0.99,
    "epsilon": 0.05,
    "epsilon_decay": 0.999,
    "epsilon_min": 0.01,
    "initial_q": 0.0
  },
  "q_table": [
    {"state": 0, "action": 1, "value": 0.5},
    {"state": 0, "action": 2, "value": 0.3},
    {"state": 1, "action": 0, "value": 0.8}
  ]
}
```

---

## 超参数调优指南

| 参数 | 探索阶段 | 收敛阶段 | 说明 |
|------|---------|---------|------|
| `alpha` | 0.3-0.5 | 0.01-0.1 | 探索时学快点，收敛时学慢点 |
| `gamma` | 0.9-0.99 | 0.99+ | 长期任务用高折扣因子 |
| `epsilon` | 0.5-1.0 | 0.01-0.05 | 探索时高随机性，收敛时低随机性 |
| `epsilon_decay` | 0.999 | 0.9999 | 衰减太快会错过好的策略 |

---

## 完整训练示例

```cpp
#include "AI/network/rl/q_learning.h"
#include <iostream>

using namespace AI::network::rl;

int main() {
    // 简单 4 格世界：0→1→2→3(终止)
    // 动作：0=右移，1=左移
    q_learning_agent<int, int> agent({
        .alpha = 0.1f,
        .gamma = 0.99f,
        .epsilon = 0.2f,
        .epsilon_decay = 0.999f,
        .epsilon_min = 0.01f
    });

    // 训练
    for (int ep = 0; ep < 1000; ep++) {
        int state = 0;
        float total_reward = 0;

        while (state != 3) {
            auto action = agent.choose_action(state, {0, 1});
            int next_state = (action == 0) ? std::min(state + 1, 3)
                                           : std::max(state - 1, 0);
            float reward = (next_state == 3) ? 1.0f : 0.0f;

            if (next_state == 3) {
                agent.update_terminal(state, action, reward);
            } else {
                agent.update(state, action, reward, next_state, {0, 1});
            }

            total_reward += reward;
            state = next_state;
        }

        agent.decay_epsilon();

        if (ep % 100 == 0) {
            std::cout << "Episode " << ep
                      << ", Reward: " << total_reward
                      << ", Epsilon: " << agent.get_config().epsilon
                      << ", Q-Table Size: " << agent.size()
                      << std::endl;
        }
    }

    // 评估（纯贪心策略）
    agent.reset_epsilon();
    int state = 0;
    std::cout << "\n最优路径: " << state;
    while (state != 3) {
        auto action = agent.best_action(state, {0, 1});
        state = (action == 0) ? state + 1 : state - 1;
        std::cout << " → " << state;
    }
    std::cout << std::endl;

    // 保存 Q 表
    agent.save("q_table.json");

    return 0;
}
```
