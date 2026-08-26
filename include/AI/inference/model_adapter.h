// model_adapter.h - 推理框架模型适配层
//
// 功能：
// - 定义模型适配器抽象基类 model_adapter_base
// - 定义模型元数据 model_meta、设备配置 device_config、推理覆盖参数 inference_config
// - 提供模型识别（can_load）、加载（load）、预处理（preprocess）、后处理（postprocess）
//
// 说明：
// - 每个适配器处理一种网络类型，将黑盒模型封装为统一的加载-推理流程
// - 后处理所需的坐标映射上下文（scale/pad/原图尺寸）由适配器在 preprocess 阶段
//   保存到实例状态，postprocess 阶段读取；单输入推理场景下适配器实例天然串行，安全
// - 错误通过 mylib::result<T, network_error> 承载，不抛异常

#pragma once

#include <functional>
#include <string>
#include <vector>
#include <memory>

#include "mylib/result.hpp"
#include "AI/network/api/network_base.h"
#include "AI/network/core/error.h"
#include "inference_result.h"

namespace AI {
namespace inference {

// 在推理命名空间内复用 network 域的基础类型与错误类型
using AI::network::network_base;
using AI::network::network_error;

// 预处理函数签名：原始数据 → 模型输入 tensor（可被链式 API 覆盖）
using preprocess_fn = std::function<tensor_data(const tensor_data& raw)>;

// ======================= 设备配置 =======================
struct device_config {
    std::string type = "auto";   // "auto" | "cpu" | "rhi-gl" | "rhi-dx"
};

// ======================= 推理覆盖参数（默认值语义化） =======================
struct inference_config {
    float conf_threshold = 0.25f;   // YOLO 置信度阈值
    float iou_threshold = 0.45f;    // YOLO NMS IoU 阈值
    int max_detections = 300;       // 最大检测数（Top-K，0=不限制）
};

// ======================= 模型元数据 =======================
struct model_meta {
    std::string model_type;              // "yolov8" | "mlp" | ...
    std::string file_path;               // 加载的文件路径
    int num_classes = 0;                 // 类别数
    std::vector<long long> input_shape;  // 输入维度（如 {1,3,640,640}）
    size_t param_count = 0;              // 参数量
    std::string device;                  // 当前设备（"cpu"/"rhi-gl"/...）
    std::vector<std::string> class_names;// 类别名称（可选）
};

// ======================= 模型适配器基类 =======================
class model_adapter_base {
public:
    virtual ~model_adapter_base() = default;

    // 识别：能否加载此文件？（按文件头魔数 / 扩展名 / 内容特征）
    virtual bool can_load(const std::string& path) const = 0;

    // 加载模型，返回已加载的底层网络（network_base 抽象）
    virtual mylib::result<std::shared_ptr<network_base>, network_error>
    load(const std::string& path, const device_config& dev) = 0;

    // 默认预处理：原始数据 → 模型输入 tensor
    virtual tensor_data preprocess(const tensor_data& raw) const = 0;

    // 默认后处理：模型输出 tensor → 类型安全结果
    virtual inference_result postprocess(const tensor_data& output) const = 0;

    // 模型元数据（返回成员引用，避免按值拷贝产生悬垂）
    virtual const model_meta& meta() const = 0;

    // 应用推理覆盖参数（置信度/IoU 阈值等）。默认空实现，检测类适配器覆写。
    virtual void apply_config(const inference_config& /*cfg*/) {}

    // 是否可接受"原始图像"输入（默认 false）
    virtual bool accepts_image() const { return false; }

    // 统一推理编排（默认实现）：preprocess → network_->predict → postprocess
    // 检测类适配器可覆写以接入其专用前向/后处理
    virtual inference_result run(const tensor_data& input) {
        if (!net_) return inference_result::failure("模型未加载");
        auto pre = preprocess(input);
        std::vector<float> flat(pre.data.begin(), pre.data.end());
        auto res = net_->predict(flat);
        tensor_data out = make_tensor(std::move(res.output));
        return postprocess(out);
    }

    // 图像输入便捷入口：把 HWC 像素包装为 tensor 后调用 run()
    virtual inference_result run_image(const std::vector<float>& img, int w, int h) {
        if (img.empty() || w <= 0 || h <= 0)
            return inference_result::failure("图像数据为空或尺寸非法");
        int channels = static_cast<int>(img.size()) / (w * h);
        if (channels <= 0) channels = 3;
        tensor_data t;
        t.shape = {h, w, channels};
        t.data = img;
        return run(t);
    }

    // 使用"已预处理"的模型输入直接前向 + 后处理（默认实现）。
    // 链式 API 覆盖预处理函数时调用，跳过适配器内置 preprocess。
    virtual inference_result run_preprocessed(const tensor_data& model_input) {
        if (!net_) return inference_result::failure("模型未加载");
        std::vector<float> flat(model_input.data.begin(), model_input.data.end());
        auto res = net_->predict(flat);
        tensor_data out = make_tensor(std::move(res.output));
        return postprocess(out);
    }

protected:
    std::shared_ptr<network_base> net_;  // 已加载的底层网络
    model_meta meta_;
};

} // namespace inference
} // namespace AI