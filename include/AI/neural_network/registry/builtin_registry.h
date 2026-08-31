// builtin_registry.h - 内置算子/损失/优化器/数据集/分配器统一注册
// 收敛所有静态 registrar 为配置引擎入口的一次性注册
//
// 设计要点：
// - ensure_built_in_registered()：幂等，首次调用注册全部内置组件，重复调用无副作用
// - 锚定 ConfigParser::parse 入口，覆盖所有网络构建路径
// - 插件/外部自定义算子仍需手动 register_operator（开放注册本意）

#pragma once

namespace AI::neural_network {

// 一次性注册全部内置算子、损失、优化器、数据集、分配器
// 幂等：多次调用安全，内部用 std::once_flag 保证
void ensure_built_in_registered();

} // namespace AI::neural_network
