// onnx_network_config.cpp - 单 onnx → NetworkConfig 重建实现
//
// 与 examples/yolov8_demo/run_yolov8.cpp 原就地逻辑等价（下沉而非改写）：
//   parse_from_file → get_metadata("mylib_config") → ConfigParser::parse_json
// 额外收敛点：
// - 错误码/文案统一（旧版是散落的 LOG_ERROR），调用方只需看 result；
// - 模型缺 graph、键缺失、JSON 非法三种失败各有独立可断言文案。

#include "AI/neural_network/versioning/onnx/onnx_network_config.h"

#include "parser/onnx/onnx_parser.h"

#include <string>

namespace AI::neural_network::versioning::onnx {

mylib::result<NetworkConfig> network_config_from_onnx_model(const parser::onnx::model& m) {
    if (!m.graph) {
        return mylib::result<NetworkConfig>::failure(
            mylib::error_code::serialization_error,
            "onnx_network_config: ONNX 模型缺少 graph，无法重建 NetworkConfig");
    }
    const std::string* embedded = m.get_metadata(kMyLibConfigMetadataKey);
    if (!embedded || embedded->empty()) {
        return mylib::result<NetworkConfig>::failure(
            mylib::error_code::serialization_error,
            std::string("onnx_network_config: ONNX 缺少 metadata 键 ") +
                kMyLibConfigMetadataKey +
                "（旧版导出或外部模型不含内嵌结构），无法重建 NetworkConfig；"
                "请重新训练导出，或改用外部 <name>_config.json");
    }
    auto parsed = ConfigParser::parse_json(*embedded);
    if (!parsed.ok()) {
        return mylib::result<NetworkConfig>::failure(
            parsed.error(),
            "onnx_network_config: 内嵌 " + std::string(kMyLibConfigMetadataKey) +
                " 解析失败: " + parsed.message());
    }
    return mylib::result<NetworkConfig>::success(std::move(parsed.value()));
}

mylib::result<NetworkConfig> load_network_config_from_onnx(const std::string& onnx_path) {
    auto parsed = parser::onnx::parse_from_file(onnx_path);
    if (!parsed.ok()) {
        return mylib::result<NetworkConfig>::failure(
            mylib::error_code::parse_error,
            "onnx_network_config: 无法解析 ONNX 文件: " + onnx_path +
                "（" + parsed.error_string() + "）");
    }
    auto built = network_config_from_onnx_model(parsed.value());
    if (!built.ok()) {
        return mylib::result<NetworkConfig>::failure(
            built.error(), built.message() + "（文件: " + onnx_path + "）");
    }
    return built;
}

} // namespace AI::neural_network::versioning::onnx
