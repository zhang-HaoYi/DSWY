// test_yolov8.cpp - YOLOv8兼容层专项测试示例
// 展示YOLOv8模型构建、前向传播和后处理完整管线
//
// 编译（需在 CMakeLists.txt 中启用）：
//   add_executable(example_yolov8 test_yolov8.cpp)
//   target_link_libraries(example_yolov8 PRIVATE mylib_ai_network)
//
// 预期输出：
//   1. 模型变体参数验证
//   2. 算子评估报告
//   3. 各层前向传播测试结果
//   4. NMS后处理测试结果
//   5. 着色器兼容性验证
//   6. 完整推理管线演示

#include "AI/network/Compatible/yolov8/yolov8.h"
#include "AI/network/Compatible/yolov8/core/silu.h"
#include "AI/network/Compatible/yolov8/core/bbox_utils.h"
#include "AI/network/Compatible/yolov8/core/nms.h"
#include "AI/network/Compatible/yolov8/layers/c2f_layer.h"
#include "AI/network/Compatible/yolov8/layers/sppf_layer.h"
#include "AI/network/Compatible/yolov8/layers/upsample_layer.h"
#include "AI/network/Compatible/yolov8/layers/concat_layer.h"
#include "AI/network/Compatible/yolov8/layers/detect_head.h"
#include "AI/network/Compatible/yolov8/parser/yaml_parser.h"
#include "AI/network/Compatible/yolov8/utils/image_utils.h"
#include "message/print.hpp"
#include <iostream>
#include <cassert>
#include <vector>
#include <string>
#include <cmath>
#include <algorithm>

// ============================================================
// 1. 模型变体参数测试
// ============================================================
void test_model_variants() {
    print(MES::_inf, "===== 1. 模型变体参数测试 =====");

    using namespace AI::network::compatible::yolov8;

    // 验证各变体的缩放参数
    auto nano = VARIANT_SCALING.at(model_variant::NANO);
    assert(std::abs(nano.depth - 0.33f) < 0.01f);
    assert(std::abs(nano.width - 0.25f) < 0.01f);
    print(MES::_inf, "YOLOv8n: depth=" + std::to_string(nano.depth) +
          " width=" + std::to_string(nano.width));

    auto large = VARIANT_SCALING.at(model_variant::LARGE);
    assert(std::abs(large.depth - 1.0f) < 0.01f);
    assert(std::abs(large.width - 1.0f) < 0.01f);
    print(MES::_inf, "YOLOv8l: depth=" + std::to_string(large.depth) +
          " width=" + std::to_string(large.width));

    // 测试通道缩放
    int scaled = scale_channels(64, nano.width, 1024);
    print(MES::_inf, "YOLOv8n 通道缩放 64->" + std::to_string(scaled));
    assert(scaled > 0 && scaled <= 1024);

    // 测试深度缩放
    int depth = scale_depth(3, nano.depth);
    print(MES::_inf, "YOLOv8n 深度缩放 3->" + std::to_string(depth));
    assert(depth >= 1);

    print(MES::_inf, "模型变体参数测试通过");
}

// ============================================================
// 2. SiLU激活函数测试
// ============================================================
void test_silu() {
    print(MES::_inf, "===== 2. SiLU激活函数测试 =====");

    using namespace AI::network::compatible::yolov8::core;

    // 关键点测试
    assert(std::abs(silu(0.0f) - 0.0f) < 1e-6f);
    assert(silu(10.0f) > 9.9f);   // 大正值近似线性
    assert(std::abs(silu(-10.0f)) < 1e-4f);  // 大负值趋近0

    // 批量测试
    std::vector<float> input = {-2.0f, -1.0f, 0.0f, 1.0f, 2.0f};
    std::vector<float> output(input.size());
    silu_batch_cpu(input.data(), output.data(), input.size());

    for (size_t i = 0; i < input.size(); ++i) {
        float expected = silu(input[i]);
        assert(std::abs(output[i] - expected) < 1e-6f);
    }
    print(MES::_inf, "SiLU批量计算验证通过");

    // 导数测试
    for (float x = -5.0f; x <= 5.0f; x += 0.5f) {
        float y = silu(x);
        float grad = silu_derivative(x);
        assert(std::isfinite(y));
        assert(std::isfinite(grad));
    }

    // 向量API测试
    auto vec_result = silu_vector(input);
    assert(vec_result.size() == input.size());
    print(MES::_inf, "SiLU激活函数测试通过");
}

// ============================================================
// 3. 边界框工具测试
// ============================================================
void test_bbox_utils() {
    print(MES::_inf, "===== 3. 边界框工具测试 =====");

    using namespace AI::network::compatible::yolov8::core;

    // 格式转换测试
    bbox_xywh center_box = {100.0f, 100.0f, 50.0f, 50.0f, 0, 0.9f};
    bbox_xyxy corner_box = xywh_to_xyxy(center_box);

    assert(std::abs(corner_box.x1 - 75.0f) < 1e-5f);
    assert(std::abs(corner_box.y1 - 75.0f) < 1e-5f);
    assert(std::abs(corner_box.x2 - 125.0f) < 1e-5f);
    assert(std::abs(corner_box.y2 - 125.0f) < 1e-5f);

    // 双向转换验证
    bbox_xywh back = xyxy_to_xywh(corner_box);
    assert(std::abs(back.x - 100.0f) < 1e-5f);
    assert(std::abs(back.y - 100.0f) < 1e-5f);
    assert(std::abs(back.w - 50.0f) < 1e-5f);
    assert(std::abs(back.h - 50.0f) < 1e-5f);

    // IoU计算测试
    bbox_xyxy box1 = {0.0f, 0.0f, 100.0f, 100.0f, 0, 1.0f};
    bbox_xyxy box2 = {50.0f, 50.0f, 150.0f, 150.0f, 0, 1.0f};

    float iou_val = iou(box1, box2);
    print(MES::_inf, "IoU(重叠50%): " + std::to_string(iou_val));
    assert(std::abs(iou_val - 0.25f) < 0.01f);  // 150x150 total, overlap 50x50

    // 不重叠框
    bbox_xyxy box3 = {200.0f, 200.0f, 300.0f, 300.0f, 0, 1.0f};
    float iou_disjoint = iou(box1, box3);
    assert(std::abs(iou_disjoint) < 1e-6f);

    // GIoU测试
    float giou_val = giou(box1, box3);
    print(MES::_inf, "GIoU(不重叠): " + std::to_string(giou_val));
    assert(giou_val < 0.0f);  // 不重叠时GIoU为负

    // 裁剪测试
    bbox_xyxy clip_box = {-10.0f, -10.0f, 110.0f, 110.0f, 0, 1.0f};
    clip_bbox(clip_box, 100, 100);
    assert(std::abs(clip_box.x1) < 1e-6f);
    assert(std::abs(clip_box.y1) < 1e-6f);
    assert(std::abs(clip_box.x2 - 100.0f) < 1e-6f);
    assert(std::abs(clip_box.y2 - 100.0f) < 1e-6f);

    // DFL解码测试
    float dist[16] = {};
    dist[7] = 1.0f;  // 设置一个峰值
    float decoded = dfl_decode(dist, 16);
    print(MES::_inf, "DFL解码(峰值@7): " + std::to_string(decoded));
    assert(std::abs(decoded - 7.0f) < 1.0f);

    print(MES::_inf, "边界框工具测试通过");
}

// ============================================================
// 4. NMS测试
// ============================================================
void test_nms() {
    print(MES::_inf, "===== 4. NMS测试 =====");

    using namespace AI::network::compatible::yolov8::core;

    // 创建一组检测框
    std::vector<bbox_xyxy> detections = {
        {10.0f, 10.0f, 50.0f, 50.0f, 0, 0.95f},   // 高置信度
        {12.0f, 12.0f, 52.0f, 52.0f, 0, 0.90f},   // 重叠框
        {15.0f, 15.0f, 55.0f, 55.0f, 0, 0.85f},   // 重叠框
        {100.0f, 100.0f, 200.0f, 200.0f, 1, 0.80f}, // 不同类别
        {300.0f, 300.0f, 350.0f, 350.0f, 2, 0.75f},  // 不同类别
        {10.0f, 10.0f, 50.0f, 50.0f, 0, 0.50f}    // 低置信度重叠
    };

    // 标准NMS
    auto result = nms(detections, 0.5f, iou_type::IOU);
    print(MES::_inf, "标准NMS: " + std::to_string(result.kept_boxes.size()) + " 保留, " +
          std::to_string(result.suppressed_indices.size()) + " 抑制");
    assert(result.kept_boxes.size() > 0);

    // 按类别NMS
    auto class_result = nms_by_class(detections, 0.5f, iou_type::CIOU);
    print(MES::_inf, "按类别NMS: " + std::to_string(class_result.kept_boxes.size()) + " 保留");
    assert(class_result.kept_boxes.size() > 0);

    // Soft-NMS
    auto soft_result = soft_nms(detections, 0.5f);
    print(MES::_inf, "Soft-NMS: " + std::to_string(soft_result.kept_boxes.size()) + " 保留");

    // 完整后处理管线
    auto filtered = post_process(detections, 0.8f, 0.5f, 10.0f, 10.0f, iou_type::CIOU);
    print(MES::_inf, "完整后处理(conf>0.8, width/height>10): " +
          std::to_string(filtered.size()) + " 保留");
    assert(filtered.size() > 0);

    print(MES::_inf, "NMS测试通过");
}

// ============================================================
// 5. 各层前向传播测试
// ============================================================
void test_layers() {
    print(MES::_inf, "===== 5. 各层前向传播测试 =====");

    using namespace AI::network::compatible::yolov8::layers;

    // 5.1 C2f层测试
    {
        c2f_layer c2f(128, 128, 3, true);
        c2f.set_input_shape(40, 40);

        std::vector<float> input(1 * 128 * 40 * 40, 1.0f);
        std::vector<float> output;
        c2f.forward(input, output, 1);

        size_t expected_size = 1 * 128 * 40 * 40;
        print(MES::_inf, "C2f层: 输入=" + std::to_string(input.size()) +
              " 输出=" + std::to_string(output.size()));
        assert(output.size() == expected_size);
    }

    // 5.2 SPPF层测试
    {
        sppf_layer sppf(256, 5);
        sppf.set_input_shape(20, 20);

        std::vector<float> input(1 * 256 * 20 * 20, 1.0f);
        std::vector<float> output;
        sppf.forward(input, output, 1);

        print(MES::_inf, "SPPF层: 输入=" + std::to_string(input.size()) +
              " 输出=" + std::to_string(output.size()));
        assert(output.size() == input.size());
    }

    // 5.3 上采样层测试
    {
        upsample_layer upsample(2, upsample_mode::NEAREST);
        upsample.set_input_shape(64, 20, 20);

        std::vector<float> input(1 * 64 * 20 * 20, 1.0f);
        std::vector<float> output;
        upsample.forward(input, output, 1);

        auto [c, h, w] = upsample.get_output_shape();
        print(MES::_inf, "上采样层(最近邻): 输入=64x20x20 输出=" +
              std::to_string(c) + "x" + std::to_string(h) + "x" + std::to_string(w));
        assert(c == 64 && h == 40 && w == 40);

        // 双线性插值测试
        upsample_layer upsample_bilinear(2, upsample_mode::BILINEAR);
        upsample_bilinear.set_input_shape(3, 10, 10);
        std::vector<float> input_bl(1 * 3 * 10 * 10);
        for (size_t i = 0; i < input_bl.size(); ++i) {
            input_bl[i] = static_cast<float>(i % 10) / 10.0f;
        }
        std::vector<float> output_bl;
        upsample_bilinear.forward(input_bl, output_bl, 1);
        print(MES::_inf, "上采样层(双线性): 输入=3x10x10 输出=" +
              std::to_string(output_bl.size()) + " 元素");
        assert(output_bl.size() == 1 * 3 * 20 * 20);
    }

    // 5.4 连接层测试
    {
        concat_layer concat(1);
        std::vector<std::tuple<int, int, int>> shapes = {
            {64, 20, 20}, {128, 20, 20}, {256, 20, 20}
        };
        concat.set_input_shapes(shapes);

        std::vector<std::vector<float>> inputs;
        for (const auto& shape : shapes) {
            int c = std::get<0>(shape);
            int h = std::get<1>(shape);
            int w = std::get<2>(shape);
            inputs.emplace_back(1 * c * h * w, 0.5f);
        }

        std::vector<float> output;
        concat.forward(inputs, output, 1);

        auto out_shape = concat.get_output_shape();
        int expected_c = 64 + 128 + 256;
        print(MES::_inf, "Concat层: 输入3路 -> 输出=" +
              std::to_string(std::get<0>(out_shape)) + "x" +
              std::to_string(std::get<1>(out_shape)) + "x" +
              std::to_string(std::get<2>(out_shape)));
        assert(std::get<0>(out_shape) == expected_c);
        assert(static_cast<int>(output.size()) == expected_c * 20 * 20);

        // 测试concat数量
        assert(concat.get_input_count() == 3);
        assert(concat.get_dimension() == 1);
    }

    // 5.5 检测头测试
    {
        detect_head head(detect_config{80, {8, 16, 32}, 16, false});
        head.set_input_shapes({{256, 80, 80}, {512, 40, 40}, {1024, 20, 20}});

        std::vector<float> p3(1 * 256 * 80 * 80, 0.1f);
        std::vector<float> p4(1 * 512 * 40 * 40, 0.1f);
        std::vector<float> p5(1 * 1024 * 20 * 20, 0.1f);

        std::vector<detection> detections;
        head.forward_inference({p3, p4, p5}, detections, 1, 0.25f, 0.45f);

        print(MES::_inf, "检测头: 生成 " + std::to_string(detections.size()) + " 个检测");
    }

    print(MES::_inf, "各层前向传播测试通过");
}

// ============================================================
// 6. YAML解析器测试
// ============================================================
void test_yaml_parser() {
    print(MES::_inf, "===== 6. YAML解析器测试 =====");

    using namespace AI::network::compatible::yolov8::parser;

    yaml_parser parser;
    yaml_node root;

    // 测试内联序列解析
    std::string yaml_content = R"(
nc: 80
depth_multiple: 0.33
width_multiple: 0.50
backbone:
  - [-1, 1, Conv, [64, 3, 2]]
  - [-1, 1, Conv, [128, 3, 2]]
  - [-1, 3, C2f, [128, True]]
  - [-1, 1, SPPF, [256, 5]]
)";

    bool ok = parser.parse_string(yaml_content, root);
    assert(ok);
    print(MES::_inf, "YAML解析: " + std::string(ok ? "成功" : "失败"));

    // 验证值
    assert(root.has("nc"));
    assert(root.has("depth_multiple"));
    assert(root.has("backbone"));
    assert(root["nc"].as_int() == 80);
    assert(std::abs(root["depth_multiple"].as_float() - 0.33f) < 0.01f);

    // 验证backbone结构
    const auto& backbone = root["backbone"];
    assert(backbone.is_sequence());
    assert(backbone.size() == 4);

    // 验证第一个层配置
    const auto& first_layer = backbone[0];
    assert(first_layer.is_sequence());
    assert(first_layer.size() >= 3);
    assert(first_layer[0].as_int() == -1);
    print(MES::_inf, "Backbone第1层: from=" + first_layer[0].as_string() +
          " type=" + first_layer[2].as_string());

    // 通过 load_config_from_yaml 测试
    auto config = AI::network::compatible::yolov8::load_config_from_yaml("dummy.yaml");
    // 文件不存在时应返回空配置
    assert(config.nc == 80);  // 默认值

    print(MES::_inf, "YAML解析器测试通过");
}

// ============================================================
// 7. 图像预处理测试（纯C++版本）
// ============================================================
void test_image_preprocessing() {
    print(MES::_inf, "===== 7. 图像预处理测试 =====");

    // 模拟一个简单的图像数据 (RGB, 100x100)
    int orig_w = 100;
    int orig_h = 100;
    std::vector<float> image_data(3 * orig_h * orig_w);
    for (int i = 0; i < 3 * orig_h * orig_w; ++i) {
        image_data[i] = static_cast<float>(i % 256) / 255.0f;
    }

    // 预处理到640x640
    float scale;
    int pad_x, pad_y;
    auto tensor = AI::network::compatible::yolov8::utils::preprocess_tensor(
        image_data, orig_w, orig_h, 640, scale, pad_x, pad_y
    );

    print(MES::_inf, "预处理: scale=" + std::to_string(scale) +
          " pad=(" + std::to_string(pad_x) + "," + std::to_string(pad_y) + ")");
    assert(static_cast<int>(tensor.size()) == 3 * 640 * 640);
    assert(scale > 0.0f);

    // 坐标转换测试
    auto [x1, y1, x2, y2] = AI::network::compatible::yolov8::utils::model_to_image_coords(
        320.0f, 320.0f, 50.0f, 50.0f, scale, pad_x, pad_y
    );
    print(MES::_inf, "模型->图像坐标: (" +
          std::to_string(x1) + "," + std::to_string(y1) + "," +
          std::to_string(x2) + "," + std::to_string(y2) + ")");

    print(MES::_inf, "图像预处理测试通过");
}

// ============================================================
// 8. 完整推理管线演示
// ============================================================
void test_full_pipeline() {
    print(MES::_inf, "===== 8. 完整推理管线演示 =====");

    using namespace AI::network::compatible::yolov8;

    // 创建测试配置
    parser::model_config config;
    config.nc = 80;
    config.depth_multiple = 0.33f;
    config.width_multiple = 0.50f;

    // 模拟输入张量 (3x640x640)
    std::vector<float> dummy_input(3 * 640 * 640, 0.5f);

    inference_config infer_cfg;
    infer_cfg.img_size = 640;
    infer_cfg.conf_threshold = 0.25f;
    infer_cfg.iou_threshold = 0.45f;

    auto result = run_inference(config, dummy_input, 1920, 1080, infer_cfg);

    print(MES::_inf, "推理结果:\n" + result.to_string());
    assert(result.inference_ms >= 0.0f);
    assert(result.postprocess_ms >= 0.0f);

    print(MES::_inf, "完整推理管线测试通过");
}

// ============================================================
// 主函数
// ============================================================
int main() {
    using namespace AI::network::compatible::yolov8;

    print(MES::_inf, "========================================");
    print(MES::_inf, "  YOLOv8 兼容层全面测试套件");
    print(MES::_inf, "========================================");

    // 执行所有测试
    test_model_variants();
    test_silu();
    test_bbox_utils();
    test_nms();
    test_layers();
    test_yaml_parser();
    test_image_preprocessing();
    test_full_pipeline();

    // 打印模块信息
    print(MES::_inf, "===== 模块信息 =====");
    print(MES::_inf, get_module_info());

    // 执行算子评估
    evaluate_operators();

    // 检查依赖
    check_dependencies();

    print(MES::_inf, "========================================");
    print(MES::_inf, "  YOLOv8 所有测试通过！");
    print(MES::_inf, "========================================");

    return 0;
}