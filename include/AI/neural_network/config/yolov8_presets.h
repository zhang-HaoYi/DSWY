// yolov8_presets.h - YOLOv8 系列预设网络配置（严格对齐官方 YAML）
// 提供两份拓扑同构的预设 JSON（37 算子 / 42 连接，两版逐点对应）：
//   YOLOV8N_JSON      - 官方 Ultralytics yolov8n 真实参数（w=0.25 d=0.33）
//   YOLOV8_SMALL_JSON - 库内窄通道快速版（原 YOLOV8N_JSON 内容原样保留，符号改名）
//
// 架构来源: ultralytics/cfg/models/v8/yolov8.yaml
// Backbone: Conv(down) → C2f × 4 → SPPF
// Head (PANet): Upsample→Concat→C2f × 2 + Conv(down)→Concat→C2f × 2 → Detect
//
// 去重切分：每版独有 = name 头部 + operators 段（通道类参数不同）；
// 共享尾 = version + loss + connections（一切与通道无关的库特殊配置），
// 经宏字面量 + 相邻字符串字面量编译期拼接物理只存一份（见 MYLIB_YOLOV8_SHARED_TAIL）。
//
// 通道与重复数说明：
//   YOLOV8N_JSON（官方）:    channels=[16,32,64,128,256]（base×0.25）
//                            backbone repeats=[1,2,2,1] head repeats=[1,1,1,1]
//                            （yaml repeats [3,6,6,3]/[3,3,3,3] × depth 0.33）
//                            detect in_channels_list=[64,128,256]
//   YOLOV8_SMALL_JSON（收窄）: channels=[4,8,16,32,64]（base×0.0625）
//                            repeats 全为 2（库内历史取值，原样保留）
//                            detect in_channels_list=[16,32,64]
//   上述官方值已对照仓内真实 yolov8n.onnx 层表核实
//   （tests/ai/demo/yolov8/res/models/models/yolov8n/yolov8n.onnx，Conv 序列反推：
//    model.2/4/6/8 c2f n=[1,2,2,1]，model.12/15/18/21 c2f n=[1,1,1,1]，通道 16..256）
//   YOLOv8 s/m/l/x 三档自 3af14c5a 起不再提供。
//
// 其余规模历史参考（base channels）:
//   YOLOv8s:  w=0.50 d=0.33 (small,  ~11.2M params)  channels=[8,16,32,64,128]
//   YOLOv8m:  w=0.75 d=0.67 (medium, ~25.9M params)  channels=[12,24,48,96,192]
//   YOLOv8l:  w=1.00 d=1.00 (large,  ~43.7M params)  channels=[16,32,64,128,256]
//   YOLOv8x:  w=1.25 d=1.00 (xlarge, ~68.2M params)  channels=[20,40,80,160,320]

#pragma once

#include <string>

namespace AI::neural_network::yolov8::presets {

// ============================================================================
// 共享尾说明（loss.params 等库特殊配置，两版完全一致，物理只存一份）：
//
// 损失配置说明（JSON 内不可写注释，故置于字符串外）：
// loss.type 走 LossRegistry；loss.params 透传 Yolov8Loss.setup，其中 assigner_type
// 与白名单 24 键（19 分配器键 + 末五键 loss 侧 cls_monitor_interval/pos_cls_denom/
// neg_cls_denom/denom_scope/size_weighted_loss，与 yolov8_loss.cpp assigner_keys 白名单逐字一致）
// 经 AssignerRegistry 下发到分配器 configure（默认 cqglw_taa；未写的键走分配器模块内建默认值）
// beta=2（模块默认 6，预设校准为 2）：降 align 的 IoU 锐化减缓阶段B 换人——与 align_ema 滑窗叠加后 280 轮废框全灭、好框 0.91 稳（2026-09-28 验收定稿）
// 训练旋钮显式写入——改预设值即切换口径，无需另备网络 JSON（仓内先例）。其中
// **预设三键 = 正向优化包（demo 长跑验收口径，2026-10 尺寸加权赌注定案）**：
//   stage_a_score_ema=0.9（缺省 0=关；A2 探针建议值——阶段A 选样键 EMA）；
//   min_pos_iou=0.2（缺省 0=关；阶段B 质量门槛，过滤低质正样本）；
//   size_weighted_loss=1（缺省 0=关位级保旧；1=温和 sqrt 尺寸加权，2=激进 area）。
// 改这三键任一值即离开 demo 长跑口径；其余键仍为缺省显式写入（缺省值显式写
// 位级等价已证：λ=0/order/sample，FNV 0x7eef06dda455951e+hex34 铁证）：
//   conflict_rule 冲突规则（"order"=序号先到先得缺省 | "iou"=官方最高IoU，诊断臂）；
//   denom_scope 分母作用域（"sample"=缺省位级保旧 | "batch"=批级共享分母两遍协议）
// R1 选样键尺寸因子 size_select_gamma：预设**不预置该键**（缺省不配 = 0 关闭位级
// 保旧）；demo 长跑实验臂经本 JSON 的 loss.params 加 "size_select_gamma": 0/0.5/1.0
// 切换（经白名单透传分配器 configure，回环 serialize 同通路）。
// behavior_rev 是本预设的语义锚点（2026-10-25 显式钉 "V1"，见 cqglw_taa_assigner.md
// §5.9）：改任何分配器默认值前，先确认验收结论属于哪个 rev——默认值一变，未写该键的
// 存量模型/配置行为即静默漂移；rev 把"没说的地方用哪套默认"钉成唯一版本号。V1 与今天
// 的库默认逐值相同（显式写 V1 位级等价已由 15 套件金标证实），故本行是零行为纯锚点。
// ============================================================================

// ── 共享尾字面量：version + loss + connections（与通道无关，两版共用）──
// 相邻字符串字面量拼接只对字面量生效，故用宏而非 constexpr 变量；
// 定义后紧接两份预设使用并立即 #undef，避免宏泄漏到包含方。
#define MYLIB_YOLOV8_SHARED_TAIL R"(,
  "version": "1.0",
  "loss": {"type": "yolov8", "params": {"assigner_type": "cqglw_taa", "behavior_rev": "V1", "beta": 2, "stage_a_score_ema": 0.9, "conflict_rule": "order", "min_pos_iou": 0.2, "denom_scope": "sample", "size_weighted_loss": 1}},
  "connections": [
    {"from": "conv_1", "to": "bn_1"},
    {"from": "bn_1", "to": "silu_1"},
    {"from": "silu_1", "to": "conv_2"},
    {"from": "conv_2", "to": "bn_2"},
    {"from": "bn_2", "to": "silu_2"},
    {"from": "silu_2", "to": "c2f_1"},
    {"from": "c2f_1", "to": "conv_3"},
    {"from": "conv_3", "to": "bn_3"},
    {"from": "bn_3", "to": "silu_3"},
    {"from": "silu_3", "to": "c2f_2"},
    {"from": "c2f_2", "to": "conv_4"},
    {"from": "conv_4", "to": "bn_4"},
    {"from": "bn_4", "to": "silu_4"},
    {"from": "silu_4", "to": "c2f_3"},
    {"from": "c2f_3", "to": "conv_5"},
    {"from": "conv_5", "to": "bn_5"},
    {"from": "bn_5", "to": "silu_5"},
    {"from": "silu_5", "to": "c2f_4"},
    {"from": "c2f_4", "to": "sppf"},

    {"from": "sppf", "to": "up_1"},
    {"from": "up_1", "to": "concat_1"},
    {"from": "c2f_3", "to": "concat_1"},
    {"from": "concat_1", "to": "c2f_5"},

    {"from": "c2f_5", "to": "up_2"},
    {"from": "up_2", "to": "concat_2"},
    {"from": "c2f_2", "to": "concat_2"},
    {"from": "concat_2", "to": "c2f_6"},

    {"from": "c2f_6", "to": "conv_6"},
    {"from": "conv_6", "to": "bn_6"},
    {"from": "bn_6", "to": "silu_6"},
    {"from": "silu_6", "to": "concat_3"},
    {"from": "c2f_3", "to": "concat_3"},
    {"from": "concat_3", "to": "c2f_7"},

    {"from": "c2f_7", "to": "conv_7"},
    {"from": "conv_7", "to": "bn_7"},
    {"from": "bn_7", "to": "silu_7"},
    {"from": "silu_7", "to": "concat_4"},
    {"from": "c2f_4", "to": "concat_4"},
    {"from": "concat_4", "to": "c2f_8"},

    {"from": "c2f_6", "to": "detect"},
    {"from": "c2f_7", "to": "detect"},
    {"from": "c2f_8", "to": "detect"}
  ]
})";

// ============================================================================
// YOLOV8n 官方参数版 - w=0.25 d=0.33
// channels=[16,32,64,128,256]  backbone repeats=[1,2,2,1] head repeats=[1,1,1,1]
// 转置对齐增补：sppf mid_channels=128（官方 SPPF 内部中间通道 = c//2）；
// detect branch_depth=3 + 分支通道 reg=[64,64,64] cls=[64,64,64]
// （Ultralytics v8Detect 的 c2/c3 由 ch[0] 单次计算、三尺度共用：
//   c2=max(16, ch[0]/4, reg_max*4)=max(16,64/4,64)=64、
//   c3=max(ch[0], min(nc,100))=max(64,80)=64，
//   `for x in ch` 仅改变各分支首层 Conv 输入通道；yolov8n ch=[64,128,256]
//   故三尺度 reg/cls 分支通道均预设 64/64）—— 两处均为官方 yolov8n 对齐取值。
//
// Backbone (10 ops):
//   0:conv_1(3→16,s2) 1:conv_2(16→32,s2) 2:c2f_1(32,n=1) 3:conv_3(32→64,s2)
//   4:c2f_2(64,n=2) 5:conv_4(64→128,s2) 6:c2f_3(128,n=2) 7:conv_5(128→256,s2)
//   8:c2f_4(256,n=1) 9:sppf(256→256)
// Head (9 ops):
//   10:up_1(×2) 11:concat_1([10,6]→C2f 384→128) 12:up_2(×2) 13:concat_2([12,4]→C2f 192→64)
//   14:conv_6(64→64,s2) 15:concat_3([14,9]→C2f 192→128) 16:conv_7(128→128,s2)
//   17:concat_4([16,12]→C2f 384→256) 18:detect([64,128,256])
// ============================================================================
inline constexpr char YOLOV8N_JSON[] = R"({
  "name": "yolov8n",
  "operators": [
    {"type": "conv2d", "name": "conv_1", "params": {"in_channels": 3, "out_channels": 16, "kernel_size": 3, "stride": 2, "padding": 1}},
    {"type": "batch_norm", "name": "bn_1", "params": {"num_features": 16}},
    {"type": "silu", "name": "silu_1"},

    {"type": "conv2d", "name": "conv_2", "params": {"in_channels": 16, "out_channels": 32, "kernel_size": 3, "stride": 2, "padding": 1}},
    {"type": "batch_norm", "name": "bn_2", "params": {"num_features": 32}},
    {"type": "silu", "name": "silu_2"},
    {"type": "c2f", "name": "c2f_1", "params": {"in_channels": 32, "out_channels": 32, "n": 1, "shortcut": true}},

    {"type": "conv2d", "name": "conv_3", "params": {"in_channels": 32, "out_channels": 64, "kernel_size": 3, "stride": 2, "padding": 1}},
    {"type": "batch_norm", "name": "bn_3", "params": {"num_features": 64}},
    {"type": "silu", "name": "silu_3"},
    {"type": "c2f", "name": "c2f_2", "params": {"in_channels": 64, "out_channels": 64, "n": 2, "shortcut": true}},

    {"type": "conv2d", "name": "conv_4", "params": {"in_channels": 64, "out_channels": 128, "kernel_size": 3, "stride": 2, "padding": 1}},
    {"type": "batch_norm", "name": "bn_4", "params": {"num_features": 128}},
    {"type": "silu", "name": "silu_4"},
    {"type": "c2f", "name": "c2f_3", "params": {"in_channels": 128, "out_channels": 128, "n": 2, "shortcut": true}},

    {"type": "conv2d", "name": "conv_5", "params": {"in_channels": 128, "out_channels": 256, "kernel_size": 3, "stride": 2, "padding": 1}},
    {"type": "batch_norm", "name": "bn_5", "params": {"num_features": 256}},
    {"type": "silu", "name": "silu_5"},
    {"type": "c2f", "name": "c2f_4", "params": {"in_channels": 256, "out_channels": 256, "n": 1, "shortcut": true}},

    {"type": "sppf", "name": "sppf", "params": {"in_channels": 256, "out_channels": 256, "kernel_size": 5, "mid_channels": 128}},

    {"type": "upsample", "name": "up_1", "params": {"scale_factor": 2, "mode": "nearest"}},
    {"type": "concat", "name": "concat_1", "params": {"dim": 1}},
    {"type": "c2f", "name": "c2f_5", "params": {"in_channels": 384, "out_channels": 128, "n": 1, "shortcut": false}},

    {"type": "upsample", "name": "up_2", "params": {"scale_factor": 2, "mode": "nearest"}},
    {"type": "concat", "name": "concat_2", "params": {"dim": 1}},
    {"type": "c2f", "name": "c2f_6", "params": {"in_channels": 192, "out_channels": 64, "n": 1, "shortcut": false}},

    {"type": "conv2d", "name": "conv_6", "params": {"in_channels": 64, "out_channels": 64, "kernel_size": 3, "stride": 2, "padding": 1}},
    {"type": "batch_norm", "name": "bn_6", "params": {"num_features": 64}},
    {"type": "silu", "name": "silu_6"},
    {"type": "concat", "name": "concat_3", "params": {"dim": 1}},
    {"type": "c2f", "name": "c2f_7", "params": {"in_channels": 192, "out_channels": 128, "n": 1, "shortcut": false}},

    {"type": "conv2d", "name": "conv_7", "params": {"in_channels": 128, "out_channels": 128, "kernel_size": 3, "stride": 2, "padding": 1}},
    {"type": "batch_norm", "name": "bn_7", "params": {"num_features": 128}},
    {"type": "silu", "name": "silu_7"},
    {"type": "concat", "name": "concat_4", "params": {"dim": 1}},
    {"type": "c2f", "name": "c2f_8", "params": {"in_channels": 384, "out_channels": 256, "n": 1, "shortcut": false}},

    {"type": "detect_head", "name": "detect", "params": {"in_channels_list": [64, 128, 256], "num_classes": "auto", "reg_max": 16, "branch_depth": 3, "reg_branch_channels": [64, 64, 64], "cls_branch_channels": [64, 64, 64]}}
  ])" MYLIB_YOLOV8_SHARED_TAIL;

// ============================================================================
// YOLOv8 窄通道快速版（库内收窄参数，原 YOLOV8N_JSON 内容原样保留）-
// channels=[4,8,16,32,64]  repeats 全为 2（库内历史取值）
//
// Backbone (10 ops):
//   0:conv_1(3→4,s2) 1:conv_2(4→8,s2) 2:c2f_1(8,n=2) 3:conv_3(8→16,s2)
//   4:c2f_2(16,n=2) 5:conv_4(16→32,s2) 6:c2f_3(32,n=2) 7:conv_5(32→64,s2)
//   8:c2f_4(64,n=2) 9:sppf(64→64)
// Head (9 ops):
//   10:up_1(×2) 11:concat_1([10,6]→C2f→32) 12:up_2(×2) 13:concat_2([12,4]→C2f→16)
//   14:conv_6(16→16,s2) 15:concat_3([14,9]→C2f→32) 16:conv_7(32→32,s2)
//   17:concat_4([16,12]→C2f→64) 18:detect([16,32,64])
// ============================================================================
inline constexpr char YOLOV8_SMALL_JSON[] = R"({
  "name": "small",
  "operators": [
    {"type": "conv2d", "name": "conv_1", "params": {"in_channels": 3, "out_channels": 4, "kernel_size": 3, "stride": 2, "padding": 1}},
    {"type": "batch_norm", "name": "bn_1", "params": {"num_features": 4}},
    {"type": "silu", "name": "silu_1"},

    {"type": "conv2d", "name": "conv_2", "params": {"in_channels": 4, "out_channels": 8, "kernel_size": 3, "stride": 2, "padding": 1}},
    {"type": "batch_norm", "name": "bn_2", "params": {"num_features": 8}},
    {"type": "silu", "name": "silu_2"},
    {"type": "c2f", "name": "c2f_1", "params": {"in_channels": 8, "out_channels": 8, "n": 2, "shortcut": true}},

    {"type": "conv2d", "name": "conv_3", "params": {"in_channels": 8, "out_channels": 16, "kernel_size": 3, "stride": 2, "padding": 1}},
    {"type": "batch_norm", "name": "bn_3", "params": {"num_features": 16}},
    {"type": "silu", "name": "silu_3"},
    {"type": "c2f", "name": "c2f_2", "params": {"in_channels": 16, "out_channels": 16, "n": 2, "shortcut": true}},

    {"type": "conv2d", "name": "conv_4", "params": {"in_channels": 16, "out_channels": 32, "kernel_size": 3, "stride": 2, "padding": 1}},
    {"type": "batch_norm", "name": "bn_4", "params": {"num_features": 32}},
    {"type": "silu", "name": "silu_4"},
    {"type": "c2f", "name": "c2f_3", "params": {"in_channels": 32, "out_channels": 32, "n": 2, "shortcut": true}},

    {"type": "conv2d", "name": "conv_5", "params": {"in_channels": 32, "out_channels": 64, "kernel_size": 3, "stride": 2, "padding": 1}},
    {"type": "batch_norm", "name": "bn_5", "params": {"num_features": 64}},
    {"type": "silu", "name": "silu_5"},
    {"type": "c2f", "name": "c2f_4", "params": {"in_channels": 64, "out_channels": 64, "n": 2, "shortcut": true}},

    {"type": "sppf", "name": "sppf", "params": {"in_channels": 64, "out_channels": 64, "kernel_size": 5}},

    {"type": "upsample", "name": "up_1", "params": {"scale_factor": 2, "mode": "nearest"}},
    {"type": "concat", "name": "concat_1", "params": {"dim": 1}},
    {"type": "c2f", "name": "c2f_5", "params": {"in_channels": 96, "out_channels": 32, "n": 2, "shortcut": false}},

    {"type": "upsample", "name": "up_2", "params": {"scale_factor": 2, "mode": "nearest"}},
    {"type": "concat", "name": "concat_2", "params": {"dim": 1}},
    {"type": "c2f", "name": "c2f_6", "params": {"in_channels": 48, "out_channels": 16, "n": 2, "shortcut": false}},

    {"type": "conv2d", "name": "conv_6", "params": {"in_channels": 16, "out_channels": 16, "kernel_size": 3, "stride": 2, "padding": 1}},
    {"type": "batch_norm", "name": "bn_6", "params": {"num_features": 16}},
    {"type": "silu", "name": "silu_6"},
    {"type": "concat", "name": "concat_3", "params": {"dim": 1}},
    {"type": "c2f", "name": "c2f_7", "params": {"in_channels": 48, "out_channels": 32, "n": 2, "shortcut": false}},

    {"type": "conv2d", "name": "conv_7", "params": {"in_channels": 32, "out_channels": 32, "kernel_size": 3, "stride": 2, "padding": 1}},
    {"type": "batch_norm", "name": "bn_7", "params": {"num_features": 32}},
    {"type": "silu", "name": "silu_7"},
    {"type": "concat", "name": "concat_4", "params": {"dim": 1}},
    {"type": "c2f", "name": "c2f_8", "params": {"in_channels": 96, "out_channels": 64, "n": 2, "shortcut": false}},

    {"type": "detect_head", "name": "detect", "params": {"in_channels_list": [16, 32, 64], "num_classes": "auto", "reg_max": 16}}
  ])" MYLIB_YOLOV8_SHARED_TAIL;

// 拼接完成，立即撤销宏，避免泄漏到包含方
#undef MYLIB_YOLOV8_SHARED_TAIL

} // namespace AI::neural_network::yolov8::presets
