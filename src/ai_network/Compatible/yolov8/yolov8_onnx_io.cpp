// yolov8_onnx_io.cpp - YOLOv8 标准 ONNX 导出/加载实现
//
// 从 yolov8_network.h 拆分：采用标准 ONNX protobuf（复用 parser/onnx 解析器）。
// 拆分到独立编译单元，避免在 header 引入顶层 parser 命名空间而产生的命名歧义。

#include "AI/network/Compatible/yolov8/yolov8_network.h"

#include "parser/onnx/onnx_parser.h"
#include "parser/onnx/onnx_writer.h"

#include <cstring>
#include <cstdlib>

namespace AI {
namespace network {
namespace compatible {
namespace yolov8 {

// ======================= 标准 ONNX 导出 =======================
AI::network::result<void> yolov8_network::export_onnx(const std::string& path) {
    try {
        // 1. 收集所有参数（包含 DETECT 头）
        std::vector<float> all_params = get_parameters();

        // 2. 构建标准 ONNX ModelProto（真实 protobuf，可被外部生态解析）
        ::parser::onnx::model m;
        m.ir_version = 7;
        m.ir_version_set = true;
        m.producer_name = "my-lib";

        ::parser::onnx::operator_set_id opset;
        opset.version = 13;
        opset.version_set = true;
        m.opset_import.push_back(opset);

        // 模型信息入 metadata_props（含内嵌网络结构 config，供自包含重建）
        m.metadata_props.emplace_back("model_type", "yolov8");
        m.metadata_props.emplace_back("num_classes", std::to_string(num_classes_));
        m.metadata_props.emplace_back("input_height", std::to_string(input_height_));
        m.metadata_props.emplace_back("input_width", std::to_string(input_width_));
        m.metadata_props.emplace_back("num_layers", std::to_string(layers_.size()));
        m.metadata_props.emplace_back("parameter_count", std::to_string(all_params.size()));
        m.metadata_props.emplace_back("mylib_config",
            model_config_to_json(config_).dump());

        auto g = std::make_shared<::parser::onnx::graph>();
        g->name = "yolov8";

        // 权重写入 graph.initializer（扁平 float，raw_data 存储）
        ::parser::onnx::tensor w;
        w.dims = { static_cast<int64_t>(all_params.size()) };
        w.data_type = static_cast<int32_t>(::parser::onnx::data_type::float_);
        w.name = "params";
        w.has_raw = true;
        w.raw_data.resize(all_params.size() * sizeof(float));
        if (!all_params.empty()) {
            std::memcpy(w.raw_data.data(), all_params.data(), all_params.size() * sizeof(float));
        }
        g->initializer.push_back(std::move(w));

        // 输入/输出占位（依输入规格）
        ::parser::onnx::value_info vi;
        vi.name = "images";
        vi.type = std::make_shared<::parser::onnx::type_proto>();
        vi.type->tensor = std::make_shared<::parser::onnx::type_tensor>();
        vi.type->tensor->elem_type = static_cast<int32_t>(::parser::onnx::data_type::float_);
        ::parser::onnx::shape_dimension d1; d1.dim_value = 1; d1.dim_value_set = true;
        ::parser::onnx::shape_dimension d3; d3.dim_value = 3; d3.dim_value_set = true;
        ::parser::onnx::shape_dimension dh; dh.dim_value = input_height_; dh.dim_value_set = true;
        ::parser::onnx::shape_dimension dw; dw.dim_value = input_width_; dw.dim_value_set = true;
        vi.type->tensor->shape.dim = { d1, d3, dh, dw };
        g->input.push_back(vi);

        ::parser::onnx::value_info vo;
        vo.name = "output";
        vo.type = std::make_shared<::parser::onnx::type_proto>();
        vo.type->tensor = std::make_shared<::parser::onnx::type_tensor>();
        vo.type->tensor->elem_type = static_cast<int32_t>(::parser::onnx::data_type::float_);
        g->output.push_back(vo);

        m.graph = g;

        // 3. 写入标准 ONNX 文件
        auto wr = ::parser::onnx::to_file(m, path);
        if (!wr.ok()) {
            return AI::network::result<void>::failure(
                AI::network::network_error::file_write_error,
                "ONNX 导出失败: " + wr.error_string());
        }
        return AI::network::result<void>::success();
    } catch (const std::exception& e) {
        return AI::network::result<void>::failure(
            AI::network::network_error::file_write_error,
            "ONNX导出失败: " + std::string(e.what()));
    }
}

// ======================= 标准 ONNX 加载 =======================
AI::network::result<void> yolov8_network::load_onnx(const std::string& path) {
    try {
        // 用通用标准 ONNX 解析器读取（自研 protobuf）
        auto pr = ::parser::onnx::parse_from_file(path);
        if (!pr.ok()) {
            return AI::network::result<void>::failure(
                AI::network::network_error::serialization_error,
                "ONNX 解析失败: " + pr.error_string());
        }
        const ::parser::onnx::model& m = pr.value();

        // 验证类型
        const std::string* mt = m.get_metadata("model_type");
        if (!mt || *mt != "yolov8") {
            return AI::network::result<void>::failure(
                AI::network::network_error::invalid_dimension, "不是YOLOv8模型");
        }

        // 读取元数据字段
        if (const std::string* p = m.get_metadata("num_classes")) num_classes_ = std::atoi(p->c_str());
        if (const std::string* p = m.get_metadata("input_height")) input_height_ = std::atoi(p->c_str());
        if (const std::string* p = m.get_metadata("input_width")) input_width_ = std::atoi(p->c_str());

        // 自包含标准 ONNX：含网络结构 config（mylib_config）→ 网络未构建时就地重建（无需外部 YAML）
        if (layers_.empty()) {
            const std::string* cfgjson = m.get_metadata("mylib_config");
            if (cfgjson && !cfgjson->empty()) {
                auto cfg = model_config_from_json(nlohmann::json::parse(*cfgjson));
                auto rebuild = init_from_config(cfg, input_height_, input_width_);
                if (!rebuild.ok()) {
                    return AI::network::result<void>::failure(
                        AI::network::network_error::invalid_dimension,
                        "从 ONNX config 重建网络失败");
                }
                print(MES::_inf, "  已从标准 ONNX 内嵌 config 重建网络: {} 层", layers_.size());
            } else {
                print(MES::_war, "  标准 ONNX 缺少结构 config，请先构建网络（build_from_config/YAML）");
            }
        }

        // 网络层已构建 → 从 graph.initializer("params") 读取权重
        if (!layers_.empty() && m.graph) {
            const ::parser::onnx::tensor* t = m.graph->get_initializer("params");
            if (t) {
                std::vector<float> params;
                if (t->to_floats(params)) {
                    set_parameters(params);
                    print(MES::_inf, "  已从标准 ONNX 加载 {} 个参数", params.size());
                } else {
                    return AI::network::result<void>::failure(
                        AI::network::network_error::serialization_error,
                        "标准 ONNX 权重张量格式不支持");
                }
            }
        }

        return AI::network::result<void>::success();
    } catch (const std::exception& e) {
        return AI::network::result<void>::failure(
            AI::network::network_error::file_not_found, "加载失败: " + std::string(e.what()));
    }
}

} // namespace yolov8
} // namespace compatible
} // namespace network
} // namespace AI