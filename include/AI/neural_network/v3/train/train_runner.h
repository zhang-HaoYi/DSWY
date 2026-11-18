// train_runner.h - T7 训练执行：只消费 train plan（前向节点 + 损失节点 + 反向序 + 梯度槽）
//
// 方案 §6 T7 / C4 执行同源：
// - 前向：按 plan.nodes[0, forward_node_count) 执行（= 推理计划的前向节点，on the same
//   operator instances）；两种前向驱动：
//     · sequential —— 单线程顺序（与 run::Interpreter 逐节点同语义）
//     · parallel   —— 节点级并行派发（整节点 forward，按 plan 依赖就绪集；不切分块，
//                     ⇒ 与执行器同为「整节点一次 forward」口径，数值逐位一致）
//   v3 run::Session 对 train 变体显式拒绝（executor.cpp:404，V3R1006），故训练侧由
//   plan 驱动同一批算子；executor 前向与顺序前向的位级一致性由 T4 质量门取证。
// - 损失：由 plan 的损失节点规格（loss/LossSpec）计算，dPerOutput 分路写回各输出
//   value 的梯度槽。
// - 反向：**按 plan.backward_order 逐节点调用算子 backward**（不是手写逆序循环），
//   梯度按节点端口累积；**执行期梯度缓冲就是 plan.memory 的 "grad/<value>" 槽**：
//   静态轴槽在构造期按 MemorySlot::size_bytes 分进单块 arena（指针落槽内），动态轴槽
//   首次写入时按需分配（T2「动态轴执行期分配」同口径）；step 内不再有局部 vgrad。
//   参数梯度由算子自己的 Parameter::grad 承载（v1 训练基建只读复用，不进 plan）。
// - 优化器/调度器：来自 plan.binding（training::Optimizer，v1 训练基建只读复用）。
//
// 错误码（确定性前缀 V3TR）：
//   V3TR1006 计划不是 train 变体 / 算子数与节点数不符 / 损失为空
//   V3TR1007 前向/损失/反向执行失败（含端口数不匹配）
//   V3TR1008 检查点格式错误 / 计划 hash 不符 / 有状态优化器不可续训
//   V3TR1009 输入数或目标形状不符

#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "AI/neural_network/basic/parameter.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/training/optimizer.h"
#include "AI/neural_network/v3/loss/loss.h"
#include "AI/neural_network/v3/train/train_plan.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::train {

enum class ForwardMode { sequential, parallel };
const char* forward_mode_name(ForwardMode m) noexcept;

struct TrainInputs {
    std::vector<Tensor> inputs;  // 按 plan.input_values 序（= 图输入序）
    loss::DetTarget det;
    loss::KptTarget kpt;
};

// ── 执行期梯度缓冲视图（唯一来源：plan.grad_buffers + plan.memory 的 grad/<value> 槽）──
// 静态轴槽（size_bytes > 0）：构造期分配进单块 arena，offset 为 arena 内 float 偏移；
// 动态轴槽（size_bytes == 0）：dynamic=true，首次写入按需分配（不进 arena）。
struct GradBufferView {
    std::string value;       // "grad/<value>"（与 plan.grad_buffers 同名）
    int slot = -1;           // plan.memory.slots 槽号（计划权威）
    std::int64_t bytes = 0;  // 计划槽字节数（0 = 动态轴）
    std::size_t offset = 0;  // arena 内 float 偏移（dynamic 无效）
    std::size_t count = 0;   // 静态槽元素数 = bytes/4（dynamic = 0）
    bool dynamic = false;
};

class TrainRunner {
public:
    // plan 必须比 runner 长寿（只借用；训练通过 operator 实例改写参数，plan 结构不变）
    explicit TrainRunner(const TrainPlan& plan, ForwardMode mode = ForwardMode::sequential);

    TrainRunner(const TrainRunner&) = delete;
    TrainRunner& operator=(const TrainRunner&) = delete;

    bool valid() const noexcept { return error_.empty(); }
    const std::string& error() const noexcept { return error_; }
    const TrainPlan& plan() const noexcept { return plan_; }
    ForwardMode forward_mode() const noexcept { return mode_; }
    void set_forward_mode(ForwardMode m) noexcept { mode_ = m; }
    std::uint64_t steps() const noexcept { return steps_; }

    // 一次完整训练步：前向 → 损失 → 反向（plan 序）→ 优化器更新
    mylib::result<loss::LossResult> step(const TrainInputs& in);

    // 只跑前向（不反向、不更新）；返回 plan.outputs 序的张量（诊断/回载对比用）
    mylib::result<std::vector<Tensor>> forward(const std::vector<Tensor>& inputs);

    // 最近一步的值梯度（按 value 名；未参与 = 缺省）与参数梯度快照（位级对拍用）
    const std::map<std::string, std::vector<float>>& value_grads() const noexcept {
        return last_value_grads_;
    }
    std::vector<std::pair<std::string, std::vector<float>>> param_grad_snapshot() const;

    // 检查点：参数位精确 + 步数（无状态 SGD 口径；有状态优化器拒绝续训）
    mylib::result<std::string> save_checkpoint() const;
    mylib::result<void> load_checkpoint(const std::string& text);

    // 参数视图（供「训练后权重回载推理」用例按名搬运）
    const std::vector<Parameter*>& parameters() const noexcept { return params_; }
    const std::vector<std::string>& parameter_names() const noexcept { return param_names_; }

    // 执行期梯度缓冲视图（来自 plan.memory 的 grad 槽；执行期取证用）
    const std::vector<GradBufferView>& grad_buffers() const noexcept { return grad_buffers_; }
    const GradBufferView* grad_buffer(const std::string& value) const;
    // 槽缓冲首地址：静态槽落在 arena 内（== grad_arena_base() + offset）；无此槽返回 nullptr
    const float* grad_buffer_data(const std::string& value) const;
    const float* grad_arena_base() const noexcept {
        return grad_arena_.empty() ? nullptr : grad_arena_.data();
    }
    std::size_t grad_arena_size() const noexcept { return grad_arena_.size(); }  // floats

private:
    mylib::result<void> forward_slots(const std::vector<Tensor>& inputs);
    mylib::result<loss::LossResult> run_loss(const TrainInputs& in);

    const TrainPlan& plan_;
    ForwardMode mode_ = ForwardMode::sequential;
    std::unique_ptr<training::Optimizer> opt_;
    std::vector<Parameter*> params_;
    std::vector<std::string> param_names_;
    std::map<std::string, std::size_t> value_idx_;
    std::map<std::string, std::size_t> node_idx_;
    std::vector<Tensor> slots_;   // 每次前向重建（值槽，按 plan.values 下标）
    std::map<std::string, std::vector<float>> last_value_grads_;
    std::vector<GradBufferView> grad_buffers_;      // 与 plan.grad_buffers 同名同槽
    std::vector<float> grad_arena_;                 // 静态梯度槽的连续缓冲
    std::vector<std::vector<float>> dyn_grads_;     // 动态轴槽的按需缓冲
    std::vector<std::size_t> grad_view_of_value_;   // plan.values 下标 → 槽视图下标
    std::map<std::string, std::size_t> grad_view_of_name_;  // "grad/<value>" → 槽视图下标
    std::string error_;
    std::uint64_t steps_ = 0;
};

}  // namespace AI::neural_network::v3::train
