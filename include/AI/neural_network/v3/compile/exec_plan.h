// exec_plan.h - V3 编译产物 ExecPlan（节点执行序 / 位图 / 调度 / 内存计划 / 变体）
//
// 方案 §6 T2：编译器 IR→ExecPlan 的最终产物。参考解释器（v3/run）与后续并行
// 执行器（T4）只消费本结构——节点序、块划分、缓冲与输出全部来自 plan（C4 执行
// 同源、C5 编译期重活，执行期零图变换）。
//
// 设计约束（方案 §1 / 检查点决策）：
// - C12 确定性：plan_hash 只覆盖确定性结构字段——权重字节 / 指针 / 时间戳一律
//   不入 hash；权重经 compile::bind_weights 在编译后按算子名回填，operators[]
//   与 canonical_json 无关
// - C10 位图：blocks = f(整数成本, thread_budget)，全程整数运算；bitmap.version
//   哈希**含预算** ⇒ 不同预算必产不同 bitmap_version 且 plan_hash 可区分
// - C11 变体：train|infer 是编译变体字段（variant 进 plan，IR 中无 mode 字段）
// - C8 显式桥：plan.bridges 只来自 IR 声明，编译器零隐式插适配器逻辑
// - plan 对执行侧只读（Interpreter 只收 const ExecPlan&）

#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/v3/ir/ir.h"

namespace AI::neural_network::v3 {

// ── 编译变体（C11：同一 IR 派生两份 plan） ──────────────────────────────────
enum class PlanVariant { infer, train };
const char* plan_variant_name(PlanVariant v) noexcept;
bool plan_variant_from_name(const std::string& s, PlanVariant& out) noexcept;

// ── 计划节点（执行序 = nodes 向量序） ───────────────────────────────────────
struct PlanNode {
    std::string name;
    std::string op_key;  // 注册表算子键（= v1 算子类型名）
    int version = 1;
    std::map<std::string, std::string> inputs;   // 输入端口 → value 名（字典序 = 执行取入序）
    std::map<std::string, std::string> outputs;  // 输出端口 → value 名（T2：恰 1 个）
    Params params;
    // 权重重排轴置换（编译期权重重排，C5 逐位对拍）：
    // 空 = 恒等（v1 原生布局）；否则 dst 轴 d 取 src 轴 perm[d]
    std::vector<int> weight_axis_perm;
    // 哲学修复轮（R1/gate 7）：该节点可用的块内核种类（来自注册表
    // OperatorDesc::block_kernel_kind 的编译期快照；空 = 无块内核）。
    // 执行器**只按本字段**选择块内核实现，找不到实现时回落整节点前向并计数。
    // 不入 canonical_json / plan_hash：kind 由 op_key 派生、不改变计划的数值语义，
    // 且规则集段已进 plan_hash（保 T2 基线 dc1972e3b1876bbb 逐字节不变；同 PlanFusion 先例）。
    std::string block_kernel_kind;
    // T10.3：该节点在**编译期**决定的目标执行后端（"cpu"/"dx12"）。由注册表能力
    // `OperatorDesc::gpu_backends` + 成本模型（本节点的整数 cost > 0）派生；空 = "cpu"。
    // **不入 canonical_json / plan_hash**：与 block_kernel_kind 同款先例——后端不改变
    // 计划的数值语义（GPU 档按容差门、回退档位级等价），且规则集段已进 plan_hash
    // （保 T2 基线 dc1972e3b1876bbb 与 office 三值逐字节不变，方案 G7）。
    // 执行侧只按本字段 + 运行期设备事实（compile::build_gpu_device_plan）路由，
    // 不在执行期重新做后端选择。
    std::string backend;
};

// 显式桥（C8）：只从 IR 的 bridges[] 物化，编译器不合成
struct PlanBridge {
    std::string name;
    std::string bridge_key;  // 注册表 bridge kind
    std::string input;       // value 名
    std::string output;      // value 名
    Params params;
};

// 融合溯源（T9 前置 D）：融合后的计划节点 ← 哪些 IR 源节点、按哪条注册表规则。
// 载权时 bind_frontend_weights 用它把多源权重包折叠成融合节点的一组权重
// （合成公式本身在注册表 FusionRule::weight_fold 里，这里只记事实）。
// 不入 canonical_json / plan_hash：节点集合与 op_key 已经区分了融合与未融合计划，
// 溯源是冗余元数据，进 hash 会改变既有 plan_hash 口径。
struct PlanFusion {
    std::string node;                   // 融合后的计划节点名（= 链末端 IR 名，v1 口径）
    std::string rule;                   // FusionRule::name
    std::vector<std::string> sources;   // 链上源 IR 节点名（pattern 序）
    std::vector<Params> source_params;  // 各源节点的 IR 结构参数（eps / out_channels …）
};

// pose 事实（T13-A）：ONNX matcher 早已算出的 kpt 分支事实，经 IR pose_head 节点
// 参数（kpt_channels / kpt_shape，frontend_onnx → lower_network_config 原样搬运）
// 在编译期搬到这里，供 demo/诊断做「是否 pose 链路」的形态推导。
// 语义：present=false 表示 det-only 图（office 就是这一档，pose_head 节点不发射）。
// **不入 canonical_json / plan_hash**（与 PlanFusion / block_kernel_kind 同款先例：
// 这些是冗余只读事实，节点与 params 已完整表达计划语义；保 5 个 plan_hash 台账逐值不变）。
struct PoseFacts {
    bool present = false;                 // 计划里有 pose_head 节点
    std::int64_t kpt_channels = 0;        // 3K（x/y/vis 三通道 × K 点）
    std::vector<std::int64_t> kpt_shape;  // {K, 3}
    std::string head_node;                // pose_head 计划节点名（IR canonical 名，如 n37）
};

// [T13-C] pose 事实自洽性检查（**启动期即可判定**，纯函数、无副作用）：
// 返回空串 = 自洽；非空 = 一句可直接入日志的原因。
// 口径：present == false 恒自洽（det-only 图，office 就是这一档）；
// present == true 时结构性自相矛盾必须在启动期就判出来（不许留到逐帧后处理）：
//   ① kpt_channels <= 0（K 点乘 3 至少是 3）；
//   ② kpt_shape 为空 / kpt_shape[0] <= 0；
//   ③ kpt_channels != 3 * kpt_shape[0]（通道数与关键点个数互相矛盾）。
// 刻意与 head_spec_from_pose（multitask.cpp:297-335）的校验集**逐条对齐**：闸放行的
// 事实一定能构造通用 spec，闸拒绝的一定构造不出来 —— 闸不额外加严，避免把 T13-B 能跑
// 的 IR 变成启动期退出（既有行为不变）。kpt_shape[1] 不参与判定（库侧只按 3*K 定通道）。
inline std::string pose_facts_consistency_error(const PoseFacts& f) {
    if (!f.present) return {};
    if (f.kpt_channels <= 0) {
        return "IR pose 事实 kpt_channels=" + std::to_string(f.kpt_channels) +
               " 必须 > 0（present=true 表示计划里有 pose_head 节点）";
    }
    if (f.kpt_shape.empty()) {
        return "IR pose 事实 kpt_shape 为空（应为 {K,3}，K>=1）";
    }
    if (f.kpt_shape[0] <= 0) {
        return "IR pose 事实 kpt_shape[0]=" + std::to_string(f.kpt_shape[0]) +
               " 必须 > 0（应为 {K,3}，K>=1）";
    }
    const std::int64_t want = 3 * f.kpt_shape[0];
    if (f.kpt_channels != want) {
        return "IR pose 事实 kpt_channels=" + std::to_string(f.kpt_channels) +
               " 与 3*kpt_shape[0]=" + std::to_string(want) + " 不一致";
    }
    return {};
}

// ── 位图（C10：节点块划分 + space + version） ────────────────────────────────
struct BitmapEntry {
    std::string node;
    BitmapSpace space = BitmapSpace::none;  // 取该节点输出 value 的 bitmap_space
    int blocks = 1;
    int width = 1;              // 本计划的节点宽度（= blocks，运行期零启发式）
    std::int64_t cost = 0;      // 整数成本（派生自 op_key + params，无浮点）
};

struct Bitmap {
    int thread_budget = 1;
    std::vector<BitmapEntry> entries;  // 与 plan.nodes 同序
    std::string version;               // fnv1a64_hex(规范化文本，含 thread_budget)
};

// ── 调度计划（编译期成本模型 → 每节点宽度/块数；运行期只消费） ──────────────
struct ScheduleEntry {
    std::string node;
    int blocks = 1;
    int width = 1;
    std::int64_t cost = 0;
};

// ── 内存计划（生命周期 / arena 槽 / 别名 / 峰值核算，全整数） ────────────────
struct MemorySlot {
    int slot = -1;
    std::string value;
    std::int64_t size_bytes = 0;  // 未知（符号维）= 0 且 dynamic=true
    bool dynamic = false;         // 动态轴：执行期分配（T2 只登记不核算）
    int first_step = -1;          // 定义步 = 生产者节点下标；图输入 = -1
    int last_step = -1;           // 最后使用步 = 末端消费者节点下标（输出值 = 末步）
};

struct MemoryPlan {
    std::vector<MemorySlot> slots;                  // 每 value 一条（按 value 名升序）
    std::vector<std::pair<std::string, int>> aliases;  // 复用同一槽的 value → slot
    std::int64_t peak_bytes = 0;   // 已知尺寸值的最大同时存活字节
    std::int64_t arena_bytes = 0;  // 槽尺寸之和（含动态槽按 0 计）
};

// ── ExecPlan ────────────────────────────────────────────────────────────────
struct ExecPlan {
    int schema_version = 1;  // ExecPlan 结构版本（非 IR schema）
    std::string ir_hash;           // 输入 IR 的规范化 hash（缓存键之根）
    std::string rule_set_version;  // 编译所用注册表的 RuleSetVersion
    std::string bitmap_version;    // == bitmap.version（缓存键第三元）
    PlanVariant variant = PlanVariant::infer;

    std::vector<PlanNode> nodes;   // 执行序（规范化 Kahn：就绪集取字典序最小）
    std::vector<Value> values;     // 图值（按名升序，供位图/内存/诊断用）
    std::vector<PlanBridge> bridges;
    // T9 前置 D：融合溯源（仅当 CompileOptions::enable_fusion 时非空；不入 hash）
    std::vector<PlanFusion> fusions;
    // T13-A：pose 只读事实（matcher 结论经 IR 参数搬运；**不入 hash**，见 PoseFacts 注释）
    PoseFacts pose_facts;
    std::vector<std::string> outputs;      // 输出 value 名（收集序，镜像 V1）
    std::vector<std::string> input_values; // 图输入 value 名（输入张量 i ↔ 此序）

    Bitmap bitmap;
    std::vector<ScheduleEntry> schedule;
    MemoryPlan memory;
    std::vector<std::string> backward_order;  // train 变体：反向序；infer = 空

    // 权重承载（不入 hash）：由编译 keyed factory 创建，权重由 compile::bind_weights
    // 按算子名回填。编译期与 nodes 等长；train 变体在 train_plan 段 3 追加损失节点后
    // nodes 会比 operators 多出损失节点数（损失节点无算子实例），按节点下标索引
    // operators 时必须带 operators 边界守卫。
    std::vector<std::shared_ptr<OperatorBase>> operators;

    // 确定性结构文本（排除 operators 权重/实例；无指针、无时间戳）
    std::string canonical_json() const;
    // plan_hash = fnv1a64_hex(canonical_json())，16 位小写 hex
    std::string plan_hash() const;
    // 缓存键（C12 三元组）：ir_hash|rule_set_version|bitmap_version
    std::string cache_key() const;
};

// ── 位图派生（C10：删除重建哈希一致；不同预算不同 version） ──────────────────
// 成本模型为纯整数（op_key + params 查表/公式），无浮点 ⇒ 跨进程确定
Bitmap derive_bitmap(const std::vector<PlanNode>& nodes,
                     const std::vector<Value>& values,
                     int thread_budget);
// bitmap.version 文本（含 thread_budget）——与 derive_bitmap 同源
std::string bitmap_version_of(const Bitmap& bm);

}  // namespace AI::neural_network::v3
