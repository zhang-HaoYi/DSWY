// config.h - 神经网络配置结构定义
// 提供网络配置、连接关系和配置解析器
//
// 功能：
// - Connection 网络连接（DAG节点连接关系）
// - NetworkConfig 网络完整配置（算子列表、连接、损失）
// - ConfigParser 配置解析器（文件/JSON解析 + 验证）

#pragma once

#include <string>
#include <vector>
#include <map>
#include <any>
#include "operator.h"
#include "loss.h"
#include "mylib/result.hpp"

namespace AI::neural_network {

// 数据集配置（用于 DatasetRegistry 驱动数据集创建）
namespace data {
struct DatasetConfig {
    std::string type = "ndjson";                       // 数据集类型（ndjson / coco / dswy）
    std::vector<std::string> fallback;                 // 回退类型列表（主类型失败时依次尝试）
    std::string path;                                  // 数据集文件路径（NDJSON 或 COCO JSON）
    std::string images_dir;                            // 图像目录
    int img_size = 1024;                               // letterbox 目标尺寸
    int cache_size = 8;                                // LRU 缓存容量
    bool download_images = true;                      // 是否自动下载图像
};
} // namespace data

// 网络连接
struct Connection {
    std::string from;       // 源节点名称
    std::string to;         // 目标节点名称
    int input_index = -1;   // 多输入时的输入索引（-1 = 自动按出现顺序）
};

// 网络配置
struct NetworkConfig {
    std::string name;                               // 网络名称
    std::string version;                            // 网络版本
    std::vector<OperatorConfig> operators;          // 算子配置列表
    std::vector<Connection> connections;            // 连接配置
    LossConfig loss;                                // 损失函数配置
    data::DatasetConfig dataset;                    // 数据集配置
    bool operator_fusion = true;                    // 是否启用算子自动融合 pass（默认开；关闭则保留原始独立算子，供训练态走各自 GPU forward+backward）
};

// 配置解析器接口
class ConfigParser {
public:
    // 解析网络配置文件
    static mylib::result<NetworkConfig> parse_network(const std::string& config_path);

    // 解析JSON字符串
    static mylib::result<NetworkConfig> parse_json(const std::string& json_str);

    // 验证配置
    static mylib::result<void> validate(const NetworkConfig& config);

    // 把 NetworkConfig 序列化为 JSON 字符串（parse_json 的逆操作）
    // 字段口径与 json_to_config 解析分支一一对应（name/version/operators+params/
    // connections/loss/dataset/operator_fusion），保证写出的字符串能被 parse_json
    // 完整回读。供 ONNX metadata mylib_config（A 方案）与训练侧 _config.json 落盘共用。
    // 全程 mylib::result：不抛异常穿透（nlohmann dump 异常在此捕获转错误码）。
    static mylib::result<std::string> to_json(const NetworkConfig& config);
};

// 模型版本信息（版本路由器使用）
struct ModelVersion {
    int major;
    int minor;
    int patch;
};

} // namespace AI::neural_network
