// test_net_fusion_common.h - T9 融合整网「检测结果级」判据（用例私有头，不单独成 target）
//
// 先例：test_op_parity_common.h:1（同样是「用例私有头、不单独成 target」，靠同目录相对
// include 解析，CMake 零改动——头文件不需要登记到 target 源列表）。
//
// 为什么抽出来：同一份「检测输出一致性」判据要在两个用例里复用——
//   ① GPU 档：test_gpu_net_fusion_parity.cpp（DX12 整网 fused vs unfused）
//   ② CPU 档：test_op_parity_fusion.cpp 的 office_37nodes_fusion_end_to_end
// 抽成头避免两份逻辑漂移（T9 S6 裁定）。原文逐字搬迁，语义未改。
//
// 判据口径（原文保留）：
// office ONNX（yolov8n-office，80 类 COCO）的整网输出是**平铺检测张量**
// [1, N]（DFL 解码前的最终拼接布局，4 维探针不适用）。对拍口径：
//   ① 形状/元素数一致（硬）；
//   ② 通道块 argmax 模式一致：把平铺向量按 office 的 detect 布局切通道块
//      （每块 4*reg_max + num_classes = 64+80 = 144），块内空间位置取
//      「类别段尾部 80 通道」的 argmax —— 两臂逐位置类别判定一致（硬）。
// 坐标回归段（4*reg_max）允许 ULP 级差异（由 max_abs 记录，不在此判）。
//
// 依赖：只有 core/tensor.h（Tensor 的 .size()/.data()）+ <string>/<vector>。
// 无 debug/test.hpp、无 op_parity 依赖、无 GPU 依赖。

#pragma once

#include "AI/neural_network/core/tensor.h"

#include <cstddef>
#include <string>
#include <vector>

namespace net_fusion {

using AI::neural_network::Tensor;

struct BoxStructure {
    bool ok = false;
    int outputs = 0;
    int blocks_compared = 0;
    std::string err;
};

inline BoxStructure boxes_structure_equal(const std::vector<Tensor>& fused,
                                          const std::vector<Tensor>& unfused,
                                          int num_classes, int reg_max) {
    BoxStructure r;
    if (fused.size() != unfused.size()) {
        r.err = "输出张量数不同";
        return r;
    }
    r.outputs = static_cast<int>(fused.size());
    for (std::size_t o = 0; o < fused.size(); ++o) {
        const Tensor& a = fused[o];
        const Tensor& b = unfused[o];
        if (a.size() != b.size() || a.size() == 0) {
            r.err = "输出张量 " + std::to_string(o) + " 元素数不同/为空";
            return r;
        }
        const std::size_t n = a.size();
        const std::size_t block = static_cast<std::size_t>(4 * reg_max + num_classes);
        if (num_classes <= 0 || reg_max <= 0 || n % block != 0) {
            r.err = "平铺长度 " + std::to_string(n) + " 不被块长 " +
                    std::to_string(block) + " 整除（office detect 布局假设不成立）";
            return r;
        }
        const std::size_t cls_seg = static_cast<std::size_t>(num_classes);
        const std::size_t positions = n / block;
        for (std::size_t p = 0; p < positions; ++p) {
            const float* pa = a.data() + p * block + (block - cls_seg);
            const float* pb = b.data() + p * block + (block - cls_seg);
            std::size_t a_best = 0, b_best = 0;
            float a_max = -3.0e30f, b_max = -3.0e30f;
            for (std::size_t c = 0; c < cls_seg; ++c) {
                if (pa[c] > a_max) { a_max = pa[c]; a_best = c; }
                if (pb[c] > b_max) { b_max = pb[c]; b_best = c; }
            }
            if (a_best != b_best) {
                r.err = "检测位置 " + std::to_string(p) + "/" +
                        std::to_string(positions) + " 类别 argmax 不一致";
                return r;
            }
        }
        r.blocks_compared += static_cast<int>(positions);
    }
    r.ok = true;
    return r;
}

}  // namespace net_fusion
