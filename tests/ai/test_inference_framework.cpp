// test_inference_framework.cpp - 黑盒推理框架测试
//
// 功能：
//   验证 AI::inference 统一入口的加载-推理-类型安全结果链路：
//   - 结果类型（tensor_data / inference_result）
//   - 设备选择、模型注册表、can_load 识别
//   - YOLOv8 端到端：YAML构建 → 保存 .json → from().run() 推理
//
// 用法：test_inference_framework

#include <debug/test.hpp>
#include "AI/inference/inference.h"
#include "AI/network/Compatible/yolov8/yolov8_network.h"
#include "message/print.hpp"
#include "mylib/result.hpp"

#include <filesystem>
#include <fstream>
#include <vector>
#include <string>

// 避免 debug 符号歧义（yolov8::debug 与 ::debug 冲突）
using ::debug::test::init;
using ::debug::test::run_all_tests;

namespace inf = AI::inference;
namespace yv8 = AI::network::compatible::yolov8;

static const std::string DEFAULT_YAML = "E:\\文档\\work_space\\C++\\My_lib\\res\\yolov8.yaml";

// 复用 test_model_save 的 YAML → model_config 加载辅助
static yv8::parser::model_config load_yaml_config(const std::string& yaml_path) {
    yv8::parser::model_config config;
    yv8::parser::yaml_parser yaml_parser;
    yv8::parser::yaml_node root;

    if (!yaml_parser.parse(yaml_path, root)) {
        print(MES::_err, "YAML解析失败: {}", yaml_parser.get_error());
        return config;
    }

    if (root.has("nc")) config.nc = root["nc"].as_int();
    if (root.has("depth_multiple")) config.depth_multiple = root["depth_multiple"].as_float();
    if (root.has("width_multiple")) config.width_multiple = root["width_multiple"].as_float();

    auto parse_list = [](const yv8::parser::yaml_node& list, std::vector<yv8::parser::layer_config>& out) {
        for (size_t i = 0; i < list.size(); ++i) {
            const auto& item = list[i];
            yv8::parser::layer_config lc;
            lc.index = static_cast<int>(i);
            if (item.is_sequence() && item.size() >= 3) {
                if (item[0].is_scalar()) {
                    lc.from.push_back(std::to_string(item[0].as_int()));
                } else if (item[0].is_sequence()) {
                    for (size_t j = 0; j < item[0].size(); ++j)
                        lc.from.push_back(std::to_string(item[0][j].as_int()));
                }
                if (item[1].is_scalar()) lc.repeats = item[1].as_int();
                if (item[2].is_scalar()) lc.type = item[2].as_string();
                if (item.size() >= 4 && item[3].is_sequence()) {
                    for (size_t j = 0; j < item[3].size(); ++j) {
                        try { lc.args.push_back(item[3][j].as_int()); }
                        catch (...) { lc.args.push_back(0); }
                    }
                }
            }
            out.push_back(lc);
        }
    };

    if (root.has("backbone")) parse_list(root["backbone"], config.backbone);
    if (root.has("head")) parse_list(root["head"], config.head);
    return config;
}

// ── 单元测试：结果类型 ──
DEBUG_TEST(inference_framework, result_types) {
    print(MES::_inf, "[inference] 结果类型单元测试");

    // tensor_data
    auto t = inf::make_tensor({1.0f, 2.0f, 3.0f}, {3});
    DEBUG_EXPECT_EQ(t.size(), 3u);
    DEBUG_EXPECT_EQ(t.shape[0], 3ll);

    // inference_result 成功路径
    inf::inference_result ok(inf::make_tensor({1,2,3}), 1.5f);
    DEBUG_EXPECT_TRUE(ok.ok());
    DEBUG_EXPECT_EQ(ok.raw().data.size(), 3u);
    DEBUG_EXPECT_TRUE(std::abs(ok.elapsed_ms() - 1.5f) < 1e-6f);

    // inference_result 失败路径
    auto fail = inf::inference_result::failure("boom");
    DEBUG_EXPECT_FALSE(fail.ok());
    DEBUG_EXPECT_TRUE(fail.error().find("boom") != std::string::npos);

    // 类型安全结果容器
    inf::detect_result dr;
    inf::detect_result::detection d;
    d.x1 = 1; d.y1 = 2; d.x2 = 3; d.y2 = 4; d.class_id = 0; d.confidence = 0.9f; d.label = "cat";
    dr.detections.push_back(d);

    inf::inference_result r(inf::tensor_data{}, 0.0f);
    r.set(dr);
    auto out = r.as<inf::detect_result>();
    DEBUG_EXPECT_EQ(out.detections.size(), 1u);
    DEBUG_EXPECT_EQ(out.detections[0].class_id, 0);
    DEBUG_EXPECT_EQ(out.detections[0].label, std::string("cat"));
    // alias
    auto out2 = r.output<inf::detect_result>();
    DEBUG_EXPECT_EQ(out2.detections[0].confidence, 0.9f);

    // classify_result
    inf::classify_result cf;
    cf.top_class = 2; cf.confidence = 0.7f; cf.probabilities = {0.1f, 0.2f, 0.7f};
    inf::inference_result rc(inf::tensor_data{}, 0.0f);
    rc.set(cf);
    DEBUG_EXPECT_EQ(rc.as<inf::classify_result>().top_class, 2);

    print(MES::_inf, "[inference] 结果类型单元测试 通过");
}

// ── 单元测试：设备选择 ──
DEBUG_TEST(inference_framework, device_selector) {
    print(MES::_inf, "[inference] 设备选择单元测试");

    DEBUG_EXPECT_EQ(inf::device_selector::normalize("CPU"), std::string("cpu"));
    DEBUG_EXPECT_EQ(inf::device_selector::normalize("rhi-gl"), std::string("rhi-gl"));
    DEBUG_EXPECT_EQ(inf::device_selector::normalize("rhi-dx"), std::string("rhi-dx"));
    DEBUG_EXPECT_EQ(inf::device_selector::normalize("d3d12"), std::string("rhi-dx"));  // 别名

    DEBUG_EXPECT_EQ(inf::device_selector::resolve("cpu").type, std::string("cpu"));
    DEBUG_EXPECT_EQ(inf::device_selector::resolve("rhi-dx").type, std::string("rhi-dx"));
    DEBUG_EXPECT_EQ(inf::device_selector::resolve("rhi-gl").type, std::string("rhi-gl"));

    auto r = inf::device_selector::resolve("auto");
    DEBUG_EXPECT_TRUE(r.type == "cpu" || r.type == "rhi-gl" || r.type == "rhi-dx");

    auto dcpu = inf::device_selector::resolve("cpu");
    DEBUG_EXPECT_TRUE(!inf::device_selector::is_rhi(dcpu));
    DEBUG_EXPECT_TRUE(inf::device_selector::to_network_device(dcpu) == AI::network::device_type::CPU);
    auto dgl = inf::device_selector::resolve("rhi-gl");
    DEBUG_EXPECT_TRUE(inf::device_selector::is_rhi(dgl));
    DEBUG_EXPECT_TRUE(inf::device_selector::to_network_device(dgl) == AI::network::device_type::GPU);

    print(MES::_inf, "[inference] 设备选择单元测试 通过");
}

// ── 单元测试：模型注册表 ──
DEBUG_TEST(inference_framework, model_registry) {
    print(MES::_inf, "[inference] 模型注册表单元测试");

    auto& reg = inf::model_registry::instance();
    auto names = reg.registered_names();
    bool has_yolo = false;
    for (auto& n : names) if (n == "yolov8") has_yolo = true;
    DEBUG_EXPECT_TRUE(has_yolo);
    print(MES::_inf, "[inference] 已注册适配器: {} 个 (含 yolov8={})", names.size(), has_yolo);

    // 不存在的文件 → 返回空
    auto a = reg.find("E:/nonexistent_model_xyz.pt");
    DEBUG_EXPECT_TRUE(a == nullptr);

    print(MES::_inf, "[inference] 模型注册表单元测试 通过");
}

// ── 单元测试：can_load 识别 ──
DEBUG_TEST(inference_framework, can_load) {
    print(MES::_inf, "[inference] can_load 识别测试");

    auto dir = std::filesystem::temp_directory_path() / "inference_canload";
    std::filesystem::create_directories(dir);

    inf::yolo_adapter adapter;

    // 合法 YOLOv8 JSON 主文件 → true
    auto yolo_file = dir / "fake.pt";
    {
        std::ofstream ofs(yolo_file);
        ofs << "{\"type\":\"yolov8\",\"num_classes\":80,\"num_layers\":0,\"config\":{}}";
    }
    DEBUG_EXPECT_TRUE(adapter.can_load(yolo_file.string()));

    // 非 JSON / 无关文件 → false
    auto junk_file = dir / "junk.txt";
    { std::ofstream ofs(junk_file); ofs << "hello world not a model"; }
    DEBUG_EXPECT_FALSE(adapter.can_load(junk_file.string()));

    // 标准 ONNX protobuf（最小合法 ModelProto，metadata model_type=yolov8）→ true
    auto onnx_file = dir / "m.onnx";
    {
        const std::vector<uint8_t> bytes = {
            0x08, 0x07,                                             // ir_version=7
            0x12, 0x06, 'm', 'y', '-', 'l', 'i', 'b',              // producer "my-lib"
            0x3a, 0x00,                                            // graph {}
            0x72, 0x14,                                            // metadata_props
            0x0a, 0x0a, 'm', 'o', 'd', 'e', 'l', '_', 't', 'y', 'p', 'e',
            0x12, 0x06, 'y', 'o', 'l', 'o', 'v', '8'
        };
        std::ofstream ofs(onnx_file, std::ios::binary);
        ofs.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
    }
    DEBUG_EXPECT_TRUE(adapter.can_load(onnx_file.string()));

    std::filesystem::remove_all(dir);
    print(MES::_inf, "[inference] can_load 识别测试 通过");
}

// ── 单元测试：无效路径错误路径（不崩溃） ──
DEBUG_TEST(inference_framework, invalid_file_graceful) {
    print(MES::_inf, "[inference] 无效模型路径 错误路径测试");

    auto b = inf::from("E:/definitely_not_exist.pt");
    DEBUG_EXPECT_TRUE(!b.ok());

    auto res = b.device("cpu").run(inf::tensor_data{});
    DEBUG_EXPECT_FALSE(res.ok());
    DEBUG_EXPECT_FALSE(res.error().empty());

    print(MES::_inf, "[inference] 无效模型路径 错误路径测试 通过; 错误: {}", res.error());
}

// ── 端到端：YOLOv8 构建 → 保存 → from().run() ──
DEBUG_TEST(inference_framework, yolo_end_to_end) {
    print(MES::_inf, "[inference] YOLOv8 端到端推理测试");

    // 1. 构建网络 + 保存
    auto model_cfg = load_yaml_config(DEFAULT_YAML);
    DEBUG_EXPECT_TRUE(model_cfg.backbone.size() > 0);

    auto build_result = yv8::yolov8_network::build_from_config(model_cfg, 640, 640);
    DEBUG_EXPECT_TRUE(build_result.ok());
    auto net = std::move(build_result.value());

    auto dir = std::filesystem::temp_directory_path() / "inference_e2e";
    std::filesystem::create_directories(dir);
    auto model_path = (dir / "model.pt").string();
    DEBUG_EXPECT_TRUE(net.save(model_path).ok());
    DEBUG_EXPECT_TRUE(std::filesystem::exists(model_path));
    print(MES::_inf, "[inference] 模型保存完成: {}, 参数 {}", model_path, net.get_parameter_count());

    // 2. 统一入口加载 + 推理（纯 CPU，随机权重）
    auto builder = inf::from(model_path);
    builder.device("cpu").conf_threshold(0.25f).iou_threshold(0.45f);

    // 元数据（加载在 run 时发生，先触发一次 can_load 后的 meta 需 ensure）
    int w = 128, h = 128;
    std::vector<float> image(static_cast<size_t>(w) * h * 3, 0.0f);
    // 中心一个亮块，模拟目标
    for (int y = 40; y < 88; ++y)
        for (int x = 40; x < 88; ++x)
            for (int c = 0; c < 3; ++c)
                image[static_cast<size_t>(y * w + x) * 3 + c] = 240.0f;

    auto res = builder.run(image, w, h);
    DEBUG_EXPECT_TRUE(res.ok());
    if (!res.ok()) {
        print(MES::_err, "  端到端推理失败: {}", res.error());
    }

    // 3. 断言中
    // 元数据
    const auto& meta = builder.meta();
    DEBUG_EXPECT_EQ(meta.model_type, std::string("yolov8"));
    DEBUG_EXPECT_EQ(meta.file_path, model_path);
    DEBUG_EXPECT_GT(meta.num_classes, 0);
    DEBUG_EXPECT_EQ(meta.device, std::string("cpu"));
    print(MES::_inf, "[inference] meta: type={} nc={} param={} device={}",
          meta.model_type, meta.num_classes, meta.param_count, meta.device);

    // 结果可解析（随机权重可能无高置信度检测，detections 可为空但链路完整）
    auto dets = res.as<inf::detect_result>();
    print(MES::_inf, "[inference] 检测数: {}, 耗时: {} ms", dets.detections.size(), res.elapsed_ms());
    DEBUG_EXPECT_GE(res.elapsed_ms(), 0.0f);

    std::filesystem::remove_all(dir);
    print(MES::_inf, "[inference] YOLOv8 端到端推理测试 通过");
}

// ── 主函数 ──
int main(int argc, char** argv) {
    auto config = init(&argc, argv);

    print(MES::_inf, "========================================================");
    print(MES::_inf, "  黑盒推理框架测试");
    print(MES::_inf, "========================================================");

    return run_all_tests(config);
}