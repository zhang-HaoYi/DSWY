// layout.h - 神经网络布局抽象
// 定义算子的布局类型（image / sequence）及兼容性校验
//
// 设计要点：
// - LayoutKind 枚举：image（[B,C,H,W]）/ sequence（[B,T,C]）
// - 布局兼容性：同布局直接连边；不同布局须经转换算子桥接
// - 运行期校验：首次前向时校验相邻节点布局一致性

#pragma once

#include <string>
#include <stdexcept>

namespace AI::neural_network {

// 布局类型枚举
enum class LayoutKind {
    image,      // CNN 图布局：[B, C, H, W]
    sequence    // 序列布局：[B, T, C]
};

// 获取布局名称（用于错误信息）
inline const char* layout_name(LayoutKind kind) {
    switch (kind) {
        case LayoutKind::image:    return "image";
        case LayoutKind::sequence: return "sequence";
    }
    return "unknown";
}

// 两个布局是否兼容（可直接连边）
inline bool layouts_compatible(LayoutKind a, LayoutKind b) {
    return a == b;
}

// 布局不兼容时的错误信息
inline std::string layout_mismatch_error(
    const std::string& from_node, LayoutKind from_layout,
    const std::string& to_node, LayoutKind to_layout)
{
    return "布局不兼容: 节点 \"" + from_node + "\" 输出布局为 "
        + layout_name(from_layout) + "，但节点 \"" + to_node + "\" 期望布局为 "
        + layout_name(to_layout)
        + "。不同布局的算子不能直接连边，须通过布局转换算子桥接。";
}

} // namespace AI::neural_network
