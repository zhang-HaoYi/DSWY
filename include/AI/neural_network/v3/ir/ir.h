// ir.h - V3 规范化中间表示（IR）核心类型
//
// V3 以规范化 IR 为唯一真源：JSON / ONNX 两个前端产出同一份 IR，
// 编译管线从 IR 派生 ExecPlan（T2+）。本文件只定义数据结构与最小
// 辅助函数，不含任何执行器 / DAG / 调度语义（T1 红线）。
//
// 设计约束（方案 §1 / §4）：
// - C7 多任务一等：tasks[] / outputs[] 从 T1 起就是 IR 字段
// - C8 显式桥接：bridges[] 是 IR 一等节点，禁止隐式插适配器
// - C11 图字段无模式污染：序列化中不出现 mode / operator_fusion 之类布尔
// - C12 确定性：规范化序列化只覆盖确定性字段（无时间戳 / 指针 /
//   遍历顺序敏感项），容器在规范化时排序

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <variant>
#include <vector>

namespace AI::neural_network::v3 {

// ── schema 版本 ─────────────────────────────────────────────────────────────
// IR 结构变更时递增；序列化 / 校验以它为第一道闸门
inline constexpr int kIrSchemaVersion = 1;

// ── 基础枚举 ────────────────────────────────────────────────────────────────
enum class DType { f32, f16, i32, i64, u8, boolean };
enum class Layout { nchw, nhwc, sequence, scalar };
enum class BitmapSpace { none, channel, spatial, gemm };
enum class ValueKind { input, constant, activation };

// 枚举 ⇄ 名称（序列化与错误信息用；解析失败返回 false）
const char* dtype_name(DType d) noexcept;
const char* layout_name(Layout l) noexcept;
const char* bitmap_space_name(BitmapSpace b) noexcept;
const char* value_kind_name(ValueKind k) noexcept;

bool dtype_from_name(const std::string& s, DType& out) noexcept;
bool layout_from_name(const std::string& s, Layout& out) noexcept;
bool bitmap_space_from_name(const std::string& s, BitmapSpace& out) noexcept;
bool value_kind_from_name(const std::string& s, ValueKind& out) noexcept;

// ── 类型化参数 ──────────────────────────────────────────────────────────────
// 节点参数必须带类型；序列化用显式类型标签保证往返无歧义
using ParamValue = std::variant<bool, std::int64_t, double, std::string,
                                std::vector<std::int64_t>, std::vector<double>>;
using Params = std::map<std::string, ParamValue>;  // map ⇒ 按键排序，天然确定性

// ── IR 结构 ─────────────────────────────────────────────────────────────────

// 值（张量边）：图的唯一数据通道
struct Value {
    std::string name;
    ValueKind kind = ValueKind::activation;
    DType dtype = DType::f32;
    std::vector<std::int64_t> shape;  // -1 表示符号维（动态轴）
    Layout layout = Layout::nchw;
    BitmapSpace bitmap_space = BitmapSpace::none;
    // 生产者：节点 / bridge 名；空 = 图输入或常量
    std::string producer;
    // 消费者：节点 / bridge 名集合（规范化序列化时排序去重）
    std::vector<std::string> consumers;
};

// 节点：算子的一次实例化。端口按名绑定（port → value）
struct Node {
    std::string name;
    std::string op_key;  // 注册表算子键
    int version = 1;     // 算子契约版本
    std::map<std::string, std::string> inputs;   // 输入端口 → value 名
    std::map<std::string, std::string> outputs;  // 输出端口 → value 名
    Params params;
};

// 任务（多任务一等公民）：kind / outputs / head spec / 后处理 / 损失 / 指标。
// T1 只定字段结构与校验，语义在 T5/T6/T7 填充。
struct Task {
    std::string name;
    std::string kind;  // 注册表登记的 task kind
    std::vector<std::string> outputs;  // value 名，必须在 Ir::outputs 中声明
    Params head_spec;                  // 声明式 head 规格（T5 消费）
    std::string post_processor;        // 注册表 processor key；空 = 无
    std::string loss;                  // 损失 key；空 = 纯推理任务
    std::vector<std::string> metrics;
};

// 桥（C8 一等节点）：位图空间 / 布局转换只以显式 bridge 出现
struct Bridge {
    std::string name;
    std::string bridge_key;  // 注册表 bridge kind
    std::string input;       // value 名
    std::string output;      // value 名
    Params params;
};

// IR 顶层。序列化字段顺序固定；集合字段在规范化时按名排序
struct Ir {
    int schema_version = kIrSchemaVersion;
    std::string name;
    std::vector<Value> values;
    std::vector<Node> nodes;
    std::vector<Task> tasks;
    std::vector<std::string> outputs;  // 图输出 value 名（有序，语义保留）
    std::vector<Bridge> bridges;

    // 由 nodes / bridges 重建 producer 与 consumers
    // （确定性：按名排序去重；重复生产者记入重复清单由校验 pass 报错）
    void rebuild_connectivity();

    const Value* find_value(const std::string& vname) const noexcept;
    const Node* find_node(const std::string& nname) const noexcept;
    const Bridge* find_bridge(const std::string& bname) const noexcept;
};

}  // namespace AI::neural_network::v3
