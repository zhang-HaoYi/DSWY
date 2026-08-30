// yolov8_presets.h - YOLOv8 系列预设网络配置
// 提供 YOLOv8n/s/m/l/x 五种规模的 JSON 配置字符串
//
// 使用方式:
//   #include "AI/neural_network/config/yolov8_presets.h"
//   auto net = NetworkBuilder::from_json(yolov8::presets::YOLOV8S_JSON);
//
// 通道数与深度说明:
//   YOLOv8n:  w=0.25 d=0.33 (nano,   ~3.2M params)
//   YOLOv8s:  w=0.50 d=0.33 (small,  ~11.2M params)
//   YOLOv8m:  w=0.75 d=0.67 (medium, ~25.9M params)
//   YOLOv8l:  w=1.00 d=1.00 (large,  ~43.7M params)
//   YOLOv8x:  w=1.25 d=1.00 (xlarge, ~68.2M params)

#pragma once

#include <string>

namespace AI::neural_network::yolov8::presets {

// ============================================================================
// YOLOv8n (Nano)
// ============================================================================
inline constexpr char YOLOV8N_JSON[] = R"({
  "name": "yolov8n",
  "version": "1.0",
  "operators": [
    {"type": "conv2d", "name": "stem_conv", "params": {"in_channels": 3, "out_channels": 16, "kernel_size": 3, "stride": 2, "padding": 1}},
    {"type": "batch_norm", "name": "stem_bn", "params": {"num_features": 16}},
    {"type": "silu", "name": "stem_silu"},

    {"type": "c2f", "name": "stage2", "params": {"in_channels": 16, "out_channels": 16, "n": 1, "shortcut": true}},
    {"type": "c2f", "name": "stage3", "params": {"in_channels": 16, "out_channels": 32, "n": 1, "shortcut": true}},
    {"type": "c2f", "name": "stage4", "params": {"in_channels": 32, "out_channels": 64, "n": 1, "shortcut": true}},
    {"type": "c2f", "name": "stage5", "params": {"in_channels": 64, "out_channels": 128, "n": 1, "shortcut": true}},

    {"type": "sppf", "name": "sppf", "params": {"in_channels": 128, "out_channels": 64, "kernel_size": 5}},

    {"type": "upsample", "name": "upsample1", "params": {"scale_factor": 2, "mode": "nearest"}},
    {"type": "concat", "name": "neck_concat1", "params": {"dim": 1}},
    {"type": "c2f", "name": "neck_c2f1", "params": {"in_channels": 128, "out_channels": 64, "n": 1, "shortcut": false}},

    {"type": "upsample", "name": "upsample2", "params": {"scale_factor": 2, "mode": "nearest"}},
    {"type": "concat", "name": "neck_concat2", "params": {"dim": 1}},
    {"type": "c2f", "name": "neck_c2f2", "params": {"in_channels": 96, "out_channels": 32, "n": 1, "shortcut": false}},

    {"type": "detect_head", "name": "detect", "params": {"in_channels_list": [32, 64, 128], "num_classes": 80, "reg_max": 16}}
  ],
  "loss": {"type": "ciou"},
  "connections": [
    {"from": "stem_silu", "to": "stage2"},
    {"from": "stage2", "to": "stage3"},
    {"from": "stage3", "to": "stage4"},
    {"from": "stage4", "to": "stage5"},
    {"from": "stage5", "to": "sppf"},
    {"from": "sppf", "to": "upsample1"},
    {"from": "upsample1", "to": "neck_concat1"},
    {"from": "stage4", "to": "neck_concat1"},
    {"from": "neck_concat1", "to": "neck_c2f1"},
    {"from": "neck_c2f1", "to": "upsample2"},
    {"from": "upsample2", "to": "neck_concat2"},
    {"from": "stage3", "to": "neck_concat2"},
    {"from": "neck_concat2", "to": "neck_c2f2"},
    {"from": "neck_c2f2", "to": "detect"},
    {"from": "neck_c2f1", "to": "detect"},
    {"from": "stage5", "to": "detect"}
  ],
  "training": {"epochs": 100, "batch_size": 16, "optimizer": "sgd", "learning_rate": 0.01}
})";

// ============================================================================
// YOLOv8s (Small)
// ============================================================================
inline constexpr char YOLOV8S_JSON[] = R"({
  "name": "yolov8s",
  "version": "1.0",
  "operators": [
    {"type": "conv2d", "name": "stem_conv", "params": {"in_channels": 3, "out_channels": 32, "kernel_size": 3, "stride": 2, "padding": 1}},
    {"type": "batch_norm", "name": "stem_bn", "params": {"num_features": 32}},
    {"type": "silu", "name": "stem_silu"},

    {"type": "c2f", "name": "stage2", "params": {"in_channels": 32, "out_channels": 32, "n": 1, "shortcut": true}},
    {"type": "c2f", "name": "stage3", "params": {"in_channels": 32, "out_channels": 64, "n": 2, "shortcut": true}},
    {"type": "c2f", "name": "stage4", "params": {"in_channels": 64, "out_channels": 128, "n": 2, "shortcut": true}},
    {"type": "c2f", "name": "stage5", "params": {"in_channels": 128, "out_channels": 256, "n": 1, "shortcut": true}},

    {"type": "sppf", "name": "sppf", "params": {"in_channels": 256, "out_channels": 128, "kernel_size": 5}},

    {"type": "upsample", "name": "upsample1", "params": {"scale_factor": 2, "mode": "nearest"}},
    {"type": "concat", "name": "neck_concat1", "params": {"dim": 1}},
    {"type": "c2f", "name": "neck_c2f1", "params": {"in_channels": 256, "out_channels": 128, "n": 1, "shortcut": false}},

    {"type": "upsample", "name": "upsample2", "params": {"scale_factor": 2, "mode": "nearest"}},
    {"type": "concat", "name": "neck_concat2", "params": {"dim": 1}},
    {"type": "c2f", "name": "neck_c2f2", "params": {"in_channels": 192, "out_channels": 64, "n": 1, "shortcut": false}},

    {"type": "detect_head", "name": "detect", "params": {"in_channels_list": [64, 128, 256], "num_classes": 80, "reg_max": 16}}
  ],
  "loss": {"type": "ciou"},
  "connections": [
    {"from": "stem_silu", "to": "stage2"},
    {"from": "stage2", "to": "stage3"},
    {"from": "stage3", "to": "stage4"},
    {"from": "stage4", "to": "stage5"},
    {"from": "stage5", "to": "sppf"},
    {"from": "sppf", "to": "upsample1"},
    {"from": "upsample1", "to": "neck_concat1"},
    {"from": "stage4", "to": "neck_concat1"},
    {"from": "neck_concat1", "to": "neck_c2f1"},
    {"from": "neck_c2f1", "to": "upsample2"},
    {"from": "upsample2", "to": "neck_concat2"},
    {"from": "stage3", "to": "neck_concat2"},
    {"from": "neck_concat2", "to": "neck_c2f2"},
    {"from": "neck_c2f2", "to": "detect"},
    {"from": "neck_c2f1", "to": "detect"},
    {"from": "stage5", "to": "detect"}
  ],
  "training": {"epochs": 100, "batch_size": 16, "optimizer": "sgd", "learning_rate": 0.01}
})";

// ============================================================================
// YOLOv8m (Medium)
// ============================================================================
inline constexpr char YOLOV8M_JSON[] = R"({
  "name": "yolov8m",
  "version": "1.0",
  "operators": [
    {"type": "conv2d", "name": "stem_conv", "params": {"in_channels": 3, "out_channels": 48, "kernel_size": 3, "stride": 2, "padding": 1}},
    {"type": "batch_norm", "name": "stem_bn", "params": {"num_features": 48}},
    {"type": "silu", "name": "stem_silu"},

    {"type": "c2f", "name": "stage2", "params": {"in_channels": 48, "out_channels": 48, "n": 2, "shortcut": true}},
    {"type": "c2f", "name": "stage3", "params": {"in_channels": 48, "out_channels": 96, "n": 4, "shortcut": true}},
    {"type": "c2f", "name": "stage4", "params": {"in_channels": 96, "out_channels": 192, "n": 4, "shortcut": true}},
    {"type": "c2f", "name": "stage5", "params": {"in_channels": 192, "out_channels": 384, "n": 2, "shortcut": true}},

    {"type": "sppf", "name": "sppf", "params": {"in_channels": 384, "out_channels": 192, "kernel_size": 5}},

    {"type": "upsample", "name": "upsample1", "params": {"scale_factor": 2, "mode": "nearest"}},
    {"type": "concat", "name": "neck_concat1", "params": {"dim": 1}},
    {"type": "c2f", "name": "neck_c2f1", "params": {"in_channels": 384, "out_channels": 192, "n": 2, "shortcut": false}},

    {"type": "upsample", "name": "upsample2", "params": {"scale_factor": 2, "mode": "nearest"}},
    {"type": "concat", "name": "neck_concat2", "params": {"dim": 1}},
    {"type": "c2f", "name": "neck_c2f2", "params": {"in_channels": 288, "out_channels": 96, "n": 2, "shortcut": false}},

    {"type": "detect_head", "name": "detect", "params": {"in_channels_list": [96, 192, 384], "num_classes": 80, "reg_max": 16}}
  ],
  "loss": {"type": "ciou"},
  "connections": [
    {"from": "stem_silu", "to": "stage2"},
    {"from": "stage2", "to": "stage3"},
    {"from": "stage3", "to": "stage4"},
    {"from": "stage4", "to": "stage5"},
    {"from": "stage5", "to": "sppf"},
    {"from": "sppf", "to": "upsample1"},
    {"from": "upsample1", "to": "neck_concat1"},
    {"from": "stage4", "to": "neck_concat1"},
    {"from": "neck_concat1", "to": "neck_c2f1"},
    {"from": "neck_c2f1", "to": "upsample2"},
    {"from": "upsample2", "to": "neck_concat2"},
    {"from": "stage3", "to": "neck_concat2"},
    {"from": "neck_concat2", "to": "neck_c2f2"},
    {"from": "neck_c2f2", "to": "detect"},
    {"from": "neck_c2f1", "to": "detect"},
    {"from": "stage5", "to": "detect"}
  ],
  "training": {"epochs": 100, "batch_size": 16, "optimizer": "sgd", "learning_rate": 0.01}
})";

// ============================================================================
// YOLOv8l (Large)
// ============================================================================
inline constexpr char YOLOV8L_JSON[] = R"({
  "name": "yolov8l",
  "version": "1.0",
  "operators": [
    {"type": "conv2d", "name": "stem_conv", "params": {"in_channels": 3, "out_channels": 64, "kernel_size": 3, "stride": 2, "padding": 1}},
    {"type": "batch_norm", "name": "stem_bn", "params": {"num_features": 64}},
    {"type": "silu", "name": "stem_silu"},

    {"type": "c2f", "name": "stage2", "params": {"in_channels": 64, "out_channels": 64, "n": 2, "shortcut": true}},
    {"type": "c2f", "name": "stage3", "params": {"in_channels": 64, "out_channels": 128, "n": 4, "shortcut": true}},
    {"type": "c2f", "name": "stage4", "params": {"in_channels": 128, "out_channels": 256, "n": 4, "shortcut": true}},
    {"type": "c2f", "name": "stage5", "params": {"in_channels": 256, "out_channels": 512, "n": 2, "shortcut": true}},

    {"type": "sppf", "name": "sppf", "params": {"in_channels": 512, "out_channels": 256, "kernel_size": 5}},

    {"type": "upsample", "name": "upsample1", "params": {"scale_factor": 2, "mode": "nearest"}},
    {"type": "concat", "name": "neck_concat1", "params": {"dim": 1}},
    {"type": "c2f", "name": "neck_c2f1", "params": {"in_channels": 512, "out_channels": 256, "n": 2, "shortcut": false}},

    {"type": "upsample", "name": "upsample2", "params": {"scale_factor": 2, "mode": "nearest"}},
    {"type": "concat", "name": "neck_concat2", "params": {"dim": 1}},
    {"type": "c2f", "name": "neck_c2f2", "params": {"in_channels": 384, "out_channels": 128, "n": 2, "shortcut": false}},

    {"type": "detect_head", "name": "detect", "params": {"in_channels_list": [128, 256, 512], "num_classes": 80, "reg_max": 16}}
  ],
  "loss": {"type": "ciou"},
  "connections": [
    {"from": "stem_silu", "to": "stage2"},
    {"from": "stage2", "to": "stage3"},
    {"from": "stage3", "to": "stage4"},
    {"from": "stage4", "to": "stage5"},
    {"from": "stage5", "to": "sppf"},
    {"from": "sppf", "to": "upsample1"},
    {"from": "upsample1", "to": "neck_concat1"},
    {"from": "stage4", "to": "neck_concat1"},
    {"from": "neck_concat1", "to": "neck_c2f1"},
    {"from": "neck_c2f1", "to": "upsample2"},
    {"from": "upsample2", "to": "neck_concat2"},
    {"from": "stage3", "to": "neck_concat2"},
    {"from": "neck_concat2", "to": "neck_c2f2"},
    {"from": "neck_c2f2", "to": "detect"},
    {"from": "neck_c2f1", "to": "detect"},
    {"from": "stage5", "to": "detect"}
  ],
  "training": {"epochs": 100, "batch_size": 16, "optimizer": "sgd", "learning_rate": 0.01}
})";

// ============================================================================
// YOLOv8x (XLarge)
// ============================================================================
inline constexpr char YOLOV8X_JSON[] = R"({
  "name": "yolov8x",
  "version": "1.0",
  "operators": [
    {"type": "conv2d", "name": "stem_conv", "params": {"in_channels": 3, "out_channels": 80, "kernel_size": 3, "stride": 2, "padding": 1}},
    {"type": "batch_norm", "name": "stem_bn", "params": {"num_features": 80}},
    {"type": "silu", "name": "stem_silu"},

    {"type": "c2f", "name": "stage2", "params": {"in_channels": 80, "out_channels": 80, "n": 2, "shortcut": true}},
    {"type": "c2f", "name": "stage3", "params": {"in_channels": 80, "out_channels": 160, "n": 4, "shortcut": true}},
    {"type": "c2f", "name": "stage4", "params": {"in_channels": 160, "out_channels": 320, "n": 4, "shortcut": true}},
    {"type": "c2f", "name": "stage5", "params": {"in_channels": 320, "out_channels": 640, "n": 2, "shortcut": true}},

    {"type": "sppf", "name": "sppf", "params": {"in_channels": 640, "out_channels": 320, "kernel_size": 5}},

    {"type": "upsample", "name": "upsample1", "params": {"scale_factor": 2, "mode": "nearest"}},
    {"type": "concat", "name": "neck_concat1", "params": {"dim": 1}},
    {"type": "c2f", "name": "neck_c2f1", "params": {"in_channels": 640, "out_channels": 320, "n": 2, "shortcut": false}},

    {"type": "upsample", "name": "upsample2", "params": {"scale_factor": 2, "mode": "nearest"}},
    {"type": "concat", "name": "neck_concat2", "params": {"dim": 1}},
    {"type": "c2f", "name": "neck_c2f2", "params": {"in_channels": 480, "out_channels": 160, "n": 2, "shortcut": false}},

    {"type": "detect_head", "name": "detect", "params": {"in_channels_list": [160, 320, 640], "num_classes": 80, "reg_max": 16}}
  ],
  "loss": {"type": "ciou"},
  "connections": [
    {"from": "stem_silu", "to": "stage2"},
    {"from": "stage2", "to": "stage3"},
    {"from": "stage3", "to": "stage4"},
    {"from": "stage4", "to": "stage5"},
    {"from": "stage5", "to": "sppf"},
    {"from": "sppf", "to": "upsample1"},
    {"from": "upsample1", "to": "neck_concat1"},
    {"from": "stage4", "to": "neck_concat1"},
    {"from": "neck_concat1", "to": "neck_c2f1"},
    {"from": "neck_c2f1", "to": "upsample2"},
    {"from": "upsample2", "to": "neck_concat2"},
    {"from": "stage3", "to": "neck_concat2"},
    {"from": "neck_concat2", "to": "neck_c2f2"},
    {"from": "neck_c2f2", "to": "detect"},
    {"from": "neck_c2f1", "to": "detect"},
    {"from": "stage5", "to": "detect"}
  ],
  "training": {"epochs": 100, "batch_size": 16, "optimizer": "sgd", "learning_rate": 0.01}
})";

// ============================================================================
// 辅助函数
// ============================================================================

/// @brief 根据规模名获取预设配置 JSON
/// @param size "n"/"s"/"m"/"l"/"x"
/// @return 对应的 JSON 字符串，未知规模返回 nullptr
inline const char* get_preset(const std::string& size) {
    if (size == "n" || size == "nano")    return YOLOV8N_JSON;
    if (size == "s" || size == "small")   return YOLOV8S_JSON;
    if (size == "m" || size == "medium")  return YOLOV8M_JSON;
    if (size == "l" || size == "large")   return YOLOV8L_JSON;
    if (size == "x" || size == "xlarge")  return YOLOV8X_JSON;
    return nullptr;
}

/// @brief 所有预设规模名称
inline constexpr const char* SIZES[] = {"n", "s", "m", "l", "x"};
inline constexpr size_t SIZES_COUNT = 5;

} // namespace AI::neural_network::yolov8::presets
