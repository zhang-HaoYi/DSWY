#pragma once

/**
 * @file message_compat.h
 * @brief message 模块命名空间兼容再导出头（STANDARDS §1.4）
 *
 * 规范命名空间为 MES::node / MES::core（主分支缩写 MES，见 STANDARDS §1.3）。
 * 历史写法 message::node / message::core 视为笔误，本头在旧命名空间内以
 * using-directive 再导出规范命名空间，使未迁移的 examples/ 与旧引用
 * （message::node::xxx、using namespace message::node）继续编译。
 *
 * 例外：include/message/node/typed_payload.h 仍以 message::node 定义
 * payload_traits / payload_track / byte_writer / byte_reader（examples/Robot Control
 * 的 topic_msgs.h 在该命名空间内显式特化 payload_traits，跨命名空间特化非法），
 * 并把上述符号以 using-declaration 再导出到 MES::node；待示例迁移后收口。
 */

#include "../config.hpp"

// 先声明规范命名空间，保证本头可在任意头文件顶部引入（using-directive 在查找时生效）
namespace MES {
namespace node {}
namespace core {}
}  // namespace MES

// ==============================================================================
// 变量别名向后兼容区（message::node / message::core 旧名再导出到 MES::node / MES::core）
// ==============================================================================

namespace message {
namespace node {
using namespace MES::node;
}
namespace core {
using namespace MES::core;
}
}  // namespace message
