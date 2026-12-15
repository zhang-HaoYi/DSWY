// export_ir.h - V3 IR → 标准 ONNX 导出（T5 建立，T12 收口扩标注协议，
//               T4-A 扩 c2f 分解，T4-B1 扩 sppf 分解）
//
// 口径（方案 §6 T5 / §7 2026-11-15 单 ONNX 主路径裁定 / T4 C4 标准域硬要求）：
// - 标准 ONNX：opset 13 / ir_version 7；图输入/output 的 dims 与 dtype 写全；
//   initializer 完整（权重 + BN 统计 + Resize scales + 复合算子权重）。
// - c2f（T4-A）：展开为标准算子子图，落盘件里不含任何自定义域节点：
//     cv1 CBS（Conv 1x1 → BatchNormalization → Sigmoid·Mul）→ Split(2, axis=1) →
//     n×Bottleneck（CBS 3x3 ×2，shortcut 时尾部 Add(residual)）→ Concat(axis=1) →
//     cv2 CBS（Conv 1x1 → BN → SiLU）。结构与权重序逐层对齐
//     src/AI/neural_network/operators/c2f_operator.cpp 的 setup / forward 子算子序，
//     不按论文猜；内部 BN 的 epsilon 固定 1e-5（复合算子内部 BN 的缺省值，不可注入）。
//   分解后的图能被自家 matcher 按同一结构重新识别回 c2f 节点（round-trip 同 ir_hash）。
// - sppf（T4-B1）：同样展开为标准算子子图：
//     cv1 CBS（Conv 1x1 → BatchNormalization → Sigmoid·Mul；cv1_act=false 时是裸 Conv）
//     → mp1/mp2/mp3 三连串行 MaxPool(kernel_size, strides=1, pads=kernel_size/2)
//     → Concat(4 路, axis=1, 序 x0/x1/x2/x3) → cv2 CBS（Conv 1x1 → BN → SiLU）。
//     结构与权重序逐层对齐 src/AI/neural_network/operators/sppf_operator.cpp 的
//     setup / forward，padding 按算子实现的 (kernel, 1, kernel/2) 逐层核；内部 BN 的
//     epsilon 固定 1e-5（与 c2f 同一常量）。分解后的图能被自家 matcher 按同一结构
//     重新识别回 sppf 节点（round-trip 同 ir_hash / plan_hash）。
// - detect_head（T4-B2）：与 c2f / sppf 同款标准域展开，结构与权重序逐层对齐
//     src/AI/neural_network/operators/detect_head_operator.cpp 的 setup / forward_multi：
//     逐尺度 [cls 分支, reg 分支]（depth=1 = 单层 1x1 Conv；depth=3 = CBS 3x3 → CBS 3x3
//     → Conv 1x1）→ 逐尺度展平 Reshape（reg [0,4*reg_max,-1] / cls [0,nc,-1]）→
//     跨尺度 Concat(axis=2) → 单份 DFL（Reshape → Transpose[0,2,1,3] → Softmax(axis=1)
//     → Conv 1x1（权重 arange(reg_max)，无偏置）→ Reshape [0,4,-1]）→ cls Sigmoid →
//     出口 Concat([dbox, cls], axis=1)。展平/DFL 的目标形状与 anchor 取 graph_ir 的
//     同一组函数（与 matcher::recognize_detect_head 的判据同源）。
//     边界：标准出口固定 [dbox, cls] 且识别侧不写 block_order ⇒ 只支持缺省 cls_first，
//     reg_first 确定性拒绝（V3C1032）；导出件里因此没有任何自定义域节点。
// - 支持面：conv2d / batch_norm / silu / concat / upsample / max_pool2d / c2f / sppf /
//   detect_head 全部标准域导出；其余 op_key（如 nms）⇒ V3C1030 确定性拒绝 + 节点清单
//   （不静默跳过）；bridge / 图输入数 ≠ 1 / IR 无法 canonicalize / 无输出同样 V3C1030。
// - 多输出：IR.outputs 声明序原样写成 graph.output（单输出拼接与多输出同一条路径）。
// - 标注协议（方案 §7 2026-11-15 (c)：外部可解析，不要求可执行；metadata 一律 string）：
//     mylib_graph_form / mylib_ir_hash（canonical IR hash）/ mylib_source_ir_hash /
//     mylib_rule_set_version / mylib_export_schema="2" /
//     mylib_annotation_protocol="v3-single-onnx-1" /
//     mylib_tasks_json（tasks[] 全字段 + head spec 全参数 + 派生通道口径）/
//     mylib_postprocess_chain_json（每任务处理器链声明）/
//     mylib_bitmap_json（space + version + hash）。
// - 导出件由自家 parser 读回、再经 v3 matcher 导入（本原语 round-trip 图同构 + 权重逐位）；
//   c2f / sppf / detect_head 分解后的图都能被 matcher 按同一结构重新识别回单个复合节点
//   （标准域内闭环；自定义域计数恒 0，opset_import 不再声明 com.mylib.v3）；
//   外部可加载性（python onnx load + checker）用独立脚本验证（非门禁，见 t12_v3_logs）。
//
// 与 v1 的关系：本模块只读 IR/WeightBundle，不调用 v1 导出器，不改 v1 行为（C1）。

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "AI/neural_network/v3/frontend/frontend.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::frontend {

struct OnnxExportOptions {
    std::string producer_name = "mylib-v3";
    std::string producer_version = "1.0";
    // 图输入的 NCHW 维度（batch=1；-1 = 动态维）
    std::vector<std::int64_t> input_dims = {1, 3, 64, 64};
    std::string rule_set_version;  // 写入 metadata（可空）

    // ── 位图声明（T12 标注协议；值由编译结果传入，导出端不自行编造）──────────
    // per-value bitmap space：value canonical 名 → space 名（如 "channel"/"spatial"）。
    // 空 = 由 IR Value.bitmap_space 派生（前端 IR 未声明时即 "none"）。
    std::map<std::string, std::string> bitmap_space;
    // 编译期位图版本（ExecPlan::bitmap_version）。空串 ⇒ metadata 里该键为空。
    std::string bitmap_version;
    // 位图声明的哈希。本库 bitmap.version 本身即 fnv1a64_hex ⇒ 缺省与 version 同值；
    // 调用方可原样传入编译结果，导出端不重算、不编造。
    std::string bitmap_hash;
};

struct OnnxExportReport {
    std::size_t nodes = 0;          // 写出的 ONNX 节点数（silu 展开为 2 个）
    std::size_t initializers = 0;   // initializer 条目数（含 Reshape 目标的整型形状常量）
    std::size_t elements = 0;       // float 载荷元素数（整型形状常量不计入该口径）
    std::size_t outputs = 0;
    std::size_t custom_nodes = 0;   // 自定义域节点数（T4-B2 起恒 0：三个复合算子均标准分解）
    std::string ir_hash;            // canonical IR hash（== metadata mylib_ir_hash）
};

// IR + 权重包 → 标准 ONNX 文件。weights 按 IR 节点名配对（缺权重 ⇒ 确定性失败）。
// path 原样保留为 filesystem 路径：导出端用自研 writer 的 to_buffer 取字节，再经
// 宽字符入口（Windows 下 _wfopen 收 UTF-16 路径）落盘，不走窄字符 API。
mylib::result<void> export_ir_to_onnx(const Ir& ir, const WeightBundle& weights,
                                      const std::filesystem::path& path,
                                      const OnnxExportOptions& opts = {},
                                      OnnxExportReport* report = nullptr);

}  // namespace AI::neural_network::v3::frontend
