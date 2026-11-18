// validate.h - IR 校验 pass（端口 / 形状 / dtype / layout / 任务 / 位图空间 / 输出声明）
//
// 失败给确定性错误码 + 节点清单：错误码是稳定整数（枚举显式取值，
// 测试断言数值不漂移），每条诊断携带涉及单元清单（排序去重）。
//
// 校验需要注册表（算子契约是形状/端口/位图规则的来源）；
// connectivity（producer/consumers）由 nodes/bridges 推导，须与声明一致。

#pragma once

#include <string>
#include <vector>

#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3 {

// 确定性错误码：显式取值，测试按数值断言（禁止改值）
enum class ValidateCode : int {
    ok = 0,
    // 1xxx 结构
    duplicate_name = 1001,
    unknown_value_ref = 1002,       // 端口绑定了不存在的 value
    unknown_op = 1003,              // op_key 不在注册表
    connectivity_mismatch = 1004,   // producer/consumers 与 nodes/bridges 推导不符
    duplicate_producer = 1005,      // 同一 value 被多个单元生产
    // 2xxx 端口 / 参数
    missing_port = 2001,            // 必需端口未绑定（缺端口）
    unknown_port = 2002,            // 绑定了算子未声明的端口
    param_missing = 2003,           // 必需参数缺失
    param_type_mismatch = 2004,     // 参数类型与 schema 不符
    // 3xxx 形状 / dtype / layout
    shape_mismatch = 3001,          // shape_fn 推导与声明形状不符（形状不符）
    dtype_mismatch = 3002,
    layout_mismatch = 3003,
    // 4xxx 输出声明
    undeclared_output = 4001,       // 有产无消且未声明 outputs[]（多输出未声明）
    unknown_output_decl = 4002,     // outputs[] 引用不存在的 value
    // 5xxx 任务
    unknown_task_kind = 5001,
    task_output_undeclared = 5002,  // task.outputs 不在 outputs[] 中
    unknown_processor = 5003,
    bad_head_spec = 5004,       // head spec 与分支节点不一致 / 作物类有 kpt 通道
    // 6xxx 位图空间
    bitmap_space_mismatch = 6001,   // 位图空间不匹配
    // 7xxx 桥
    unknown_bridge = 7001,
    bridge_value_missing = 7002,
    // 8xxx schema
    schema_version_unsupported = 8001,
    // 9xxx 参数值
    invalid_param = 9001,           // 非有限浮点等不可序列化参数值
};

const char* validate_code_name(ValidateCode code) noexcept;

struct Diagnostic {
    ValidateCode code = ValidateCode::ok;
    std::string message;              // 单条详情（不含清单段）
    std::vector<std::string> nodes;   // 涉及单元清单（节点/桥/value/task 名，排序去重）

    // 规范错误文本：V3IR<code> <name>: <message> (nodes: a, b)
    std::string format() const;
};

struct ValidateReport {
    std::vector<Diagnostic> diagnostics;

    bool ok() const noexcept { return diagnostics.empty(); }
    // 每行一条 format()，按 (code, 文本) 升序 ⇒ 同输入同输出
    std::string to_string() const;
    // 首个指定码的诊断；无则 nullptr
    const Diagnostic* first(ValidateCode code) const noexcept;
};

// 校验 pass：收集全部诊断（非 fail-fast），最终排序保证确定性
ValidateReport validate(const Ir& ir, const registry::Registry& reg);

}  // namespace AI::neural_network::v3
