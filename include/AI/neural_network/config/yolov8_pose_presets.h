// yolov8_pose_presets.h - YOLOv8 pose 系列预设网络配置（严格对齐上游 YAML 与 python 真源）
// 提供两份 pose 预设 JSON（38 算子 / 45 连接，层结构逐点对应）：
//   YOLOV8N_POSE_JSON          - 上游 Ultralytics yolov8-pose.yaml（scale n）标准结构
//   YOLOV8N_POSE_KEYPOINT_JSON - 框选-关键点魔改变体（python 真源 kpt_shape=[3,3]）
//
// 架构来源:
//   ultralytics/cfg/models/v8/yolov8-pose.yaml（scale n: depth 0.33 width 0.25）
//   E:\文档\work_space\python\除草机-框选-关键点模型\configs\dataset.yaml
//   E:\文档\work_space\python\除草机-框选-关键点模型\src\keypoint_schema.py
// Backbone: Conv(down) -> C2f x 4 -> SPPF
// Head (PANet): Upsample -> Concat -> C2f x 2 + Conv(down) -> Concat -> C2f x 2
//   -> Pose（本库拆成 detect_head 与 pose_head 两个复合算子）
//
// 头拆分说明：Ultralytics 的 Pose 头 = Detect 分支（cv2 box / cv3 cls）+ cv4 关键点分支；
//   本库把前者落成 detect_head 节点（名 detect），后者落成 pose_head 节点（名 pose_head），
//   两者接收同一组三尺度特征（c2f_6 / c2f_7 / c2f_8）。共享尾 connections 同时含
//   detect 与 pose_head 的入边，最后三条指向 pose_head。
//
// 层结构对齐（两版一致，通道 = base x 0.25；对照 python 真源与上游 yaml）:
//   backbone channels=[16,32,64,128,256]  backbone repeats=[1,2,2,1]
//   head repeats=[1,1,1,1]
//   c2f 输入/输出 = 384->128, 192->64, 192->128, 384->256
//   detect_head: in_channels_list=[64,128,256] reg_max=16 branch_depth=3
//                reg_branch_channels=[64,64,64] cls_branch_channels=[64,64,64]
//   pose_head:   in_channels_list=[64,128,256] strides=[8,16,32] branch_depth=3
//                decode_folded=true
//                cv4 通道 c4=max(ch[0]/4, nk)，nk=K*3:
//                  标准条 K=17 -> nk=51, c4=51, cbs_channels=[51,51,51] x 3
//                  魔改条 K=3  -> nk=9,  c4=16, cbs_channels=[16,16,9] x 3
//                （魔改条通道已对照仓内真实资产的 model.22.cv4.0/.1/.2 权重形状：
//                  examples/yolov8_demo/res/models/yolov8n-pose-关键点-框选/
//                  yolov8n-pose-关键点-框选.onnx）
//
// 魔改条 python 真源结构键:
//   kpt_shape=[3,3]、flip_idx=[0,1,2]（configs/dataset.yaml；KPT_SHAPE / FLIP_IDX 来自
//   src/keypoint_schema.py 的 NUM_GRASS=3）。num_classes 按 D10 统一落
//   detect_head.params.num_classes="auto"（read_nc_state 支持字符串 auto），由 v3 trainer
//   从数据集类别数派生；源 yaml 的 nc 键（标准 1 / python 4）不复刻为顶层键。
//   顶层 kpt_shape / flip_idx 属结构来源元数据，ConfigParser 不消费（未知顶层键忽略），
//   pose_head.params.kpt_shape 才是算子契约。
//
// 共享尾组成: version + loss + connections（两版一致），经宏字面量 + 相邻字符串字面量
//   编译期拼接，物理只存一份；用完立即 #undef。
//   loss.params 在 det 版同款键基础上带关键点损失键 loss_pose / loss_vis
//   （v3/loss 的 LossWeights 键名，取 python 训练配置 pose=12.0 / kobj=1.0）。

#pragma once

#include <string>

namespace AI::neural_network::yolov8::presets {

// ============================================================================
// 共享尾说明（version + loss + connections，两版完全一致，物理只存一份）
//
// 损失配置说明（JSON 内不可写注释，故置于字符串外）:
// loss.type 走 LossRegistry（"yolov8"）；loss.params 的 assigner_type 与分配器/loss 侧
// 白名单键沿用 yolov8_presets.h 的校准值（详见 docs/开发手册/ai/neural_network/config/
// yolov8_presets.md 与 yolov8_pose_presets.md），供 v1 Yolov8Loss 与 v3 损失桥消费；
// 其中 loss_pose / loss_vis 是 pose 关键点损失的权重键（v3/loss 的 apply_loss_params）:
//   loss_pose=12.0（pose 项）、loss_vis=1.0（vis 项，python 侧的 kobj）。
// 关键点布局键（nc/reg_max/max_k/class_kpt_offset/class_kpt_channels）由 v3 训练
// 从 head spec 派生后合并，不写进本尾（ConfigParser 的 loss.params 也不解析数组）。
//
// 连接说明: 逐条对齐上游 yolov8-pose.yaml 的 from 字段（scale n）；注意两处跳连
// concat_3 第二入 = c2f_5（yaml 层 12，不是 backbone c2f_3）、
// concat_4 第二入 = sppf（yaml 层 9）；Pose 层 feeding 三尺度 c2f_6/7/8 同时进
// detect 与 pose_head（det 三条在前，pose_head 三条在后）。
// ============================================================================

// ---- 共享尾字面量: version + loss + connections（与通道无关，两版共用）----
// 相邻字符串字面量拼接只对字面量生效，故用宏而非 constexpr 变量；
// 定义后紧接两份预设使用并立即 #undef，避免宏泄漏到包含方。
#define MYLIB_YOLOV8_POSE_SHARED_TAIL R"(,
  "version": "1.0",
  "loss": {"type": "yolov8", "params": {"assigner_type": "cqglw_taa", "behavior_rev": "V1", "beta": 2, "stage_a_score_ema": 0.9, "conflict_rule": "order", "min_pos_iou": 0.2, "denom_scope": "sample", "size_weighted_loss": 1, "loss_pose": 12.0, "loss_vis": 1.0}},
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
    {"from": "c2f_5", "to": "concat_3"},
    {"from": "concat_3", "to": "c2f_7"},

    {"from": "c2f_7", "to": "conv_7"},
    {"from": "conv_7", "to": "bn_7"},
    {"from": "bn_7", "to": "silu_7"},
    {"from": "silu_7", "to": "concat_4"},
    {"from": "sppf", "to": "concat_4"},
    {"from": "concat_4", "to": "c2f_8"},

    {"from": "c2f_6", "to": "detect"},
    {"from": "c2f_7", "to": "detect"},
    {"from": "c2f_8", "to": "detect"},
    {"from": "c2f_6", "to": "pose_head"},
    {"from": "c2f_7", "to": "pose_head"},
    {"from": "c2f_8", "to": "pose_head"}
  ]
})";

// ============================================================================
// YOLOV8n-pose 标准版（上游 Ultralytics yolov8-pose.yaml，scale n）- 17 关键点
// 拓扑（yaml 层号 0..22；Conv 拆成 conv2d+batch_norm+silu，Pose 拆成 detect+pose_head）:
//   0:conv_1(3->16,s2) 1:conv_2(16->32,s2) 2:c2f_1(32,n=1) 3:conv_3(32->64,s2)
//   4:c2f_2(64,n=2) 5:conv_4(64->128,s2) 6:c2f_3(128,n=2) 7:conv_5(128->256,s2)
//   8:c2f_4(256,n=1) 9:sppf(256->256)
//   10:up_1(x2) 11:concat_1([up_1,c2f_3]) 12:c2f_5(384->128,n=1,shortcut=false)
//   13:up_2(x2) 14:concat_2([up_2,c2f_2]) 15:c2f_6(192->64,n=1,shortcut=false)
//   16:conv_6(64->64,s2) 17:concat_3([silu_6,c2f_5]) 18:c2f_7(192->128,n=1,shortcut=false)
//   19:conv_7(128->128,s2) 20:concat_4([silu_7,sppf]) 21:c2f_8(384->256,n=1,shortcut=false)
//   22:detect([64,128,256]) + pose_head([64,128,256], K=17 -> 51 通道)
// ============================================================================
inline constexpr char YOLOV8N_POSE_JSON[] = R"({
  "name": "yolov8n-pose",
  "kpt_shape": [17, 3],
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

    {"type": "detect_head", "name": "detect", "params": {"in_channels_list": [64, 128, 256], "num_classes": "auto", "reg_max": 16, "branch_depth": 3, "reg_branch_channels": [64, 64, 64], "cls_branch_channels": [64, 64, 64]}},
    {"type": "pose_head", "name": "pose_head", "params": {"kpt_channels": 51, "kpt_shape": [17, 3], "strides": [8, 16, 32], "in_channels_list": [64, 128, 256], "decode_folded": true, "branch_depth": 3, "cbs_channels": [51, 51, 51, 51, 51, 51, 51, 51, 51]}}
  ])" MYLIB_YOLOV8_POSE_SHARED_TAIL;

// ============================================================================
// YOLOV8n-pose 框选-关键点魔改变体 - python 真源（kpt_shape=[3,3] / flip_idx=[0,1,2]）
// 层结构与标准版逐层一致（同一 yolov8-pose.yaml、scale n），仅关键点分支不同:
//   K=3 -> nk=9, c4=max(64/4,9)=16 -> pose_head.kpt_channels=9
//   pose_head.cbs_channels=[16,16,9] x 3（首层 64->16、次层 16->16、1x1 尾 16->9）
//   detect 分支保持 [64,64,64] 三尺度（python 训练 nc=4 时 cls 中间通道同为 64）
// ============================================================================
inline constexpr char YOLOV8N_POSE_KEYPOINT_JSON[] = R"({
  "name": "yolov8n-pose-kpt",
  "kpt_shape": [3, 3],
  "flip_idx": [0, 1, 2],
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

    {"type": "detect_head", "name": "detect", "params": {"in_channels_list": [64, 128, 256], "num_classes": "auto", "reg_max": 16, "branch_depth": 3, "reg_branch_channels": [64, 64, 64], "cls_branch_channels": [64, 64, 64]}},
    {"type": "pose_head", "name": "pose_head", "params": {"kpt_channels": 9, "kpt_shape": [3, 3], "strides": [8, 16, 32], "in_channels_list": [64, 128, 256], "decode_folded": true, "branch_depth": 3, "cbs_channels": [16, 16, 9, 16, 16, 9, 16, 16, 9]}}
  ])" MYLIB_YOLOV8_POSE_SHARED_TAIL;

// 拼接完成，立即撤销宏，避免泄漏到包含方
#undef MYLIB_YOLOV8_POSE_SHARED_TAIL

} // namespace AI::neural_network::yolov8::presets
