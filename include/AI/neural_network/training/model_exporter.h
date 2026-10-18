// model_exporter.h - 模型导出器：多格式导出训练后的模型权重
//
// 功能：
// - ModelExporter 封装 TrainConfig::ExportConfig，提供单格式与全格式导出
// - export_model：导出单一格式（json/yaml/onnx），底层委托 CheckpointIO::save
// - export_all_formats：遍历 ExportConfig 中配置的所有格式批量导出
// - supported_formats / format_extension：静态工具方法
//
// 设计说明：
// - Header-only 实现，所有方法 inline
// - 全程 mylib::result，不抛异常
// - ExportConfig::formats 为空时 export_all_formats 视为无操作，返回空列表

#pragma once

#include <string>
#include <vector>
#include <memory>

#include "mylib/result.hpp"
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/versioning/checkpoint_io.h"

namespace AI::neural_network::training {

class ModelExporter {
public:
    // 构造：保存 ExportConfig 的 const 引用（生命周期由调用方保证）
    explicit ModelExporter(const TrainConfig::ExportConfig& cfg)
        : export_cfg_(cfg) {}

    // 导出单一格式：调用 CheckpointIO::save 写出 model_name.output_dir 下的文件
    // format 必须是 supported_formats() 中的值之一
    // 生成文件名规则：output_dir / model_name + format_extension(format)
    // onnx_ctx：ONNX 结构上下文（mylib_config + 父边），仅 .onnx 生效，缺省 nullptr 与旧版一致
    mylib::result<void> export_model(
        const std::vector<std::shared_ptr<neural_network::OperatorBase>>& ops,
        const std::string& model_name,
        const std::string& output_dir,
        const std::string& format,
        const neural_network::OnnxSaveContext* onnx_ctx = nullptr) const
    {
        std::string path = output_dir + "/" + model_name + format_extension(format);
        return neural_network::CheckpointIO::save(ops, path, onnx_ctx);
    }

    // 导出所有配置格式：遍历 export_cfg_.formats，逐个调用 export_model
    // 返回成功导出的文件路径列表；单个格式失败则整体返回错误
    // onnx_ctx：ONNX 结构上下文（mylib_config + 父边），仅 .onnx 生效，缺省 nullptr 与旧版一致
    mylib::result<std::vector<std::string>> export_all_formats(
        const std::vector<std::shared_ptr<neural_network::OperatorBase>>& ops,
        const std::string& model_name,
        const std::string& output_dir,
        const neural_network::OnnxSaveContext* onnx_ctx = nullptr) const
    {
        std::vector<std::string> exported;
        for (const auto& fmt : export_cfg_.formats) {
            std::string path = output_dir + "/" + model_name + format_extension(fmt);
            auto result = neural_network::CheckpointIO::save(ops, path, onnx_ctx);
            if (!result.ok()) {
                return mylib::result<std::vector<std::string>>::failure(
                    mylib::error_code::io_error, result.message());
            }
            exported.push_back(path);
        }
        return mylib::result<std::vector<std::string>>::success(exported);
    }

    // 支持的导出格式列表
    static std::vector<std::string> supported_formats() {
        return {"json", "yaml", "onnx"};
    }

    // 格式 → 文件扩展名映射（带前导点）
    static std::string format_extension(const std::string& format) {
        if (format == "json") return ".json";
        if (format == "yaml") return ".yaml";
        if (format == "onnx") return ".onnx";
        return "." + format;  // 未知格式：原样加点作为兜底
    }

private:
    const TrainConfig::ExportConfig& export_cfg_;
};

} // namespace AI::neural_network::training
