// lower.h - 最小 NetworkConfig → IR lowering（T2 过渡件）
//
// 职责边界（检查点决策）：把 v1 NetworkConfig 的算子/连接事实搬到 IR，产出与
// V1 `InferenceEngine::forward_dag` 语义一一对应的图，供 T2 编译/解释器与 V1
// 位级对拍。**T3 前端（JSON/ONNX → IR）将接管本模块**，届时本文件降级为
// JSON 兼容入口或被吸收。
//
// 语义复刻点（全部对齐 v1，保证 memcmp 全等）：
// - 多输入端口序：V1 = input_index 升序、-1 按连接出现序稳定排最后
//   （inference_engine.cpp 的 stable_sort 比较器）；IR 端口命名零填充
//   input_00/input_01…，map 字典序即执行取入序
// - 输出收集镜像 forward_dag：有 detect_head 节点 ⇒ 只收集其输出；否则取叶节点
// - operator_fusion 布尔**不进 IR**（C11 无 mode 字段）：融合只由注册表规则
//   在编译期决定
// - 值命名：节点输出 value = "v_<节点名>"（value 与 unit 不得同名，T1 校验 1001）；
//   图输入 value：单源 = "input"，多源 = "input__<源节点名>"（源序 = 字典序，
//   与 V1 Kahn 先出全部源且按字典序的口径一致）

#pragma once

#include <string>

#include "AI/neural_network/core/config.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::compile {

// 向（通常是 Registry::global() 或测试隔离实例）幂等登记内置算子契约。
// 端口约定：input_00 必需、input_01..input_11 可选、output_00 必需；
// 参数 schema 覆盖 v1 setup 实际读取的键（全部非破坏性类型标注）。
void ensure_builtin_registered(registry::Registry& reg);

// NetworkConfig → IR。失败给确定性错误（前缀 V3L<code>）。
mylib::result<Ir> lower_network_config(const NetworkConfig& cfg);

}  // namespace AI::neural_network::v3::compile
