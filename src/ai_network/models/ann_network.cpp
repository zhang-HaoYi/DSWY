// ann_network.cpp - 人工神经网络实现
// 实现多层感知机的训练、推理和模型持久化
//
// 优化器统一：使用core::optimizer系统，删除内联实现

#include "AI/network/models/ann_network.h"
#include <random>

namespace AI {
namespace network {
namespace models {

ann_network::ann_network() : optimizer(_SGD) {}

core::aligned_vector<float> ann_network::forward(const core::aligned_vector<float>& input, int batch_size) {
    if (layers.empty()) {
        return input;
    }

    print(MES::_log, "[前向传播] ann_network 前向传播: " + std::to_string(layers.size()) +
          " 层, batch_size=" + std::to_string(batch_size));
    core::aligned_vector<float> current = input;

    for (size_t i = 0; i < layers.size(); ++i) {
        layers[i]->forward(current, batch_size);
        current = layers[i]->output;
    }

    return current;
}

void ann_network::backward(const core::aligned_vector<float>& loss_grad, int batch_size) {
    if (layers.empty()) return;

    print(MES::_log, "[反向传播] ann_network 反向传播: " + std::to_string(layers.size()) +
          " 层, batch_size=" + std::to_string(batch_size));
    core::aligned_vector<float> current_grad = loss_grad;

    for (int i = static_cast<int>(layers.size()) - 1; i >= 0; --i) {
        if (i > 0) {
            core::aligned_vector<float> din;
            layers[i]->backward(current_grad, &din, batch_size, true);
            current_grad = din;
        } else {
            layers[i]->backward(current_grad, nullptr, batch_size, true);
        }
    }
}

// 统一权重更新：使用core::optimizer系统
void ann_network::update_weights(float learning_rate, float momentum, float beta1, float beta2, float epsilon) {
    if (layers.empty()) return;

    // 如果未设置core优化器，根据optimizer类型自动创建
    if (!core_optimizer_) {
        switch (optimizer) {
        case _SGD:
            core_optimizer_ = core::create_optimizer(core::optimizer_type::_SGD, learning_rate);
            break;
        case _MOMENTUM:
            core_optimizer_ = core::create_optimizer(core::optimizer_type::_MOMENTUM, learning_rate, momentum);
            break;
        case _ADAM:
            core_optimizer_ = std::make_unique<core::adam_optimizer>(learning_rate, beta1, beta2, epsilon);
            break;
        }
    }

    // 使用core优化器更新所有层的权重和偏置
    for (auto& l : layers) {
        // 更新权重
        core::param_group weight_group;
        weight_group.params = &l->weights;
        weight_group.grads = &l->dw;
        weight_group.lr = learning_rate;
        core_optimizer_->update(weight_group);

        // 更新偏置
        core::param_group bias_group;
        bias_group.params = &l->bias;
        bias_group.grads = &l->db;
        bias_group.lr = learning_rate;
        core_optimizer_->update(bias_group);
    }

    // 步进优化器状态
    core_optimizer_->step();
}

// 设置优化器类型（向后兼容）
void ann_network::set_optimizer(optimizer_type opt) {
    optimizer = opt;
    // 清除现有core优化器，下次update_weights时自动创建
    core_optimizer_.reset();
}

// 设置core优化器对象（推荐方式）
void ann_network::set_optimizer(std::unique_ptr<core::optimizer_base> opt) {
    core_optimizer_ = std::move(opt);
}

// 使用core优化器系统更新权重
void ann_network::update_weights_core(float learning_rate) {
    if (!core_optimizer_) {
        // 如果未设置core优化器，回退到统一更新
        update_weights(learning_rate);
        return;
    }

    for (auto& l : layers) {
        // 更新权重
        core::param_group weight_group;
        weight_group.params = &l->weights;
        weight_group.grads = &l->dw;
        weight_group.lr = learning_rate;
        core_optimizer_->update(weight_group);

        // 更新偏置
        core::param_group bias_group;
        bias_group.params = &l->bias;
        bias_group.grads = &l->db;
        bias_group.lr = learning_rate;
        core_optimizer_->update(bias_group);
    }

    core_optimizer_->step();
}

void ann_network::init_weights(std::function<float(int, int)> initializer) {
    if (initializer == nullptr) {
        initializer = [this](int fan_in, int fan_out) {
            return he_initializer(fan_in, fan_out);
        };
    }

    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_real_distribution<float> dist(-1.0f, 1.0f);

    for (auto& l : layers) {
        float scale = initializer(l->in_size, l->out_size);
        for (auto& w : l->weights) {
            w = dist(gen) * scale;
        }
        for (auto& b : l->bias) {
            b = 0.0f;
        }
    }
}

int ann_network::get_total_params() const {
    int total = 0;
    for (const auto& l : layers) {
        total += l->in_size * l->out_size + l->out_size;
    }
    return total;
}

void ann_network::print_structure() const {
    print(MES::_inf, "<AI_NET_ANN> 网络结构:");
    for (size_t i = 0; i < layers.size(); ++i) {
        print(MES::_inf, "  Layer " + std::to_string(i) + ": " +
            std::to_string(layers[i]->in_size) + " -> " +
            std::to_string(layers[i]->out_size) + ", 激活函数: " +
            std::to_string(static_cast<int>(layers[i]->act_type)));
    }
    print(MES::_inf, "  总参数数量: " + std::to_string(get_total_params()));
}

std::string get_default_model_path(const std::string& filename) {
    std::filesystem::path exe_path = std::filesystem::current_path();
    std::filesystem::path model_dir = exe_path / "res" / "model" / "ann";
    if (!filename.empty()) {
        return (model_dir / filename).string();
    }
    return model_dir.string();
}

result<void> ann_network::save_model(const std::string& filename) const {
    if (layers.empty()) {
        print(MES::_err, "<AI_NET_ANN> 保存失败: 网络为空");
        return result<void>::failure(
            network_error::not_initialized, "保存失败: 网络为空");
    }

    std::string save_path;
    if (filename.empty()) {
        save_path = get_default_model_path("model.json");
    }
    else if (filename.find('/') == std::string::npos && filename.find('\\') == std::string::npos && filename.find(':') == std::string::npos) {
        save_path = get_default_model_path(filename);
    }
    else {
        save_path = filename;
    }

    try {
        std::filesystem::path dir = std::filesystem::path(save_path).parent_path();
        if (!dir.empty() && !std::filesystem::exists(dir)) {
            std::filesystem::create_directories(dir);
        }
    }
    catch (const std::exception& e) {
        print(MES::_err, "<AI_NET_ANN> 创建目录失败: " + std::string(e.what()));
        return result<void>::failure(
            network_error::file_write_error, std::string("创建目录失败: ") + e.what());
    }

    try {
        nlohmann::json j;
        j["metadata"]["framework"] = "mylib_ann";
        j["metadata"]["version"] = "1.0";
        j["metadata"]["layer_count"] = layers.size();
        j["metadata"]["optimizer"] = static_cast<int>(optimizer);

        for (size_t i = 0; i < layers.size(); ++i) {
            nlohmann::json layer_json = nlohmann::json::parse(layers[i]->to_json());
            j["layers"].push_back(layer_json);
        }

        std::ofstream file(save_path);
        if (!file.is_open()) {
            print(MES::_err, "<AI_NET_ANN> 保存失败: 无法打开文件 " + save_path);
            return result<void>::failure(
                network_error::file_write_error, "无法打开文件 " + save_path);
        }
        file << j.dump(4);
        file.close();

        print(MES::_inf, "<AI_NET_ANN> 模型已保存至: " + save_path);
        return result<void>::success();
    }
    catch (const nlohmann::json::exception& e) {
        print(MES::_err, "<AI_NET_ANN> JSON序列化失败: " + std::string(e.what()));
        return result<void>::failure(
            network_error::serialization_error, std::string("JSON序列化失败: ") + e.what());
    }
    catch (const std::exception& e) {
        print(MES::_err, "<AI_NET_ANN> 保存失败: " + std::string(e.what()));
        return result<void>::failure(
            network_error::unknown_error, std::string("保存失败: ") + e.what());
    }
}

result<void> ann_network::load_model(const std::string& filename) {
    std::string load_path;
    if (filename.empty()) {
        load_path = get_default_model_path("model.json");
    }
    else if (filename.find('/') == std::string::npos && filename.find('\\') == std::string::npos && filename.find(':') == std::string::npos) {
        load_path = get_default_model_path(filename);
    }
    else {
        load_path = filename;
    }

    if (!std::filesystem::exists(load_path)) {
        print(MES::_err, "<AI_NET_ANN> 加载失败: 文件不存在 " + load_path);
        return result<void>::failure(
            network_error::file_not_found, "文件不存在 " + load_path);
    }

    try {
        std::ifstream file(load_path);
        if (!file.is_open()) {
            print(MES::_err, "<AI_NET_ANN> 加载失败: 无法打开文件 " + load_path);
            return result<void>::failure(
                network_error::file_write_error, "无法打开文件 " + load_path);
        }

        nlohmann::json j;
        file >> j;
        file.close();

        if (!j.contains("metadata") || !j["metadata"].contains("framework")) {
            print(MES::_err, "<AI_NET_ANN> 加载失败: 无效的模型文件格式，缺少框架标识");
            return result<void>::failure(
                network_error::serialization_error, "无效的模型文件格式，缺少框架标识");
        }

        std::string framework = j["metadata"]["framework"];
        if (framework != "mylib_ann") {
            print(MES::_err, "<AI_NET_ANN> 加载失败: 框架不匹配，期望 mylib_ann，实际 " + framework);
            return result<void>::failure(
                network_error::serialization_error, "框架不匹配，期望 mylib_ann，实际 " + framework);
        }

        if (!j.contains("layers") || !j["layers"].is_array()) {
            print(MES::_err, "<AI_NET_ANN> 加载失败: 无效的模型文件格式");
            return result<void>::failure(
                network_error::serialization_error, "无效的模型文件格式");
        }

        size_t layer_count = j["layers"].size();
        if (j.contains("metadata") && j["metadata"].contains("optimizer")) {
            optimizer = static_cast<optimizer_type>(j["metadata"]["optimizer"]);
        }

        // 清除优化器状态
        core_optimizer_.reset();

        layers.clear();
        for (size_t i = 0; i < layer_count; ++i) {
            const auto& layer_json = j["layers"][i];
            int in_size = layer_json["in_size"];
            int out_size = layer_json["out_size"];
            core::activate_type act_type = static_cast<core::activate_type>(layer_json["act_type"]);

            // 使用dense_layer（layer是别名）
            auto new_layer = std::make_unique<layers::dense_layer>(in_size, out_size, act_type);
            if (auto r = new_layer->from_json(layer_json.dump()); !r.ok()) {
                return r;
            }

            layers.push_back(std::move(new_layer));
        }

        print(MES::_inf, "<AI_NET_ANN> 模型已从 " + load_path + " 加载");
        return result<void>::success();
    }
    catch (const nlohmann::json::exception& e) {
        print(MES::_err, "<AI_NET_ANN> JSON解析失败: " + std::string(e.what()));
        return result<void>::failure(
            network_error::serialization_error, std::string("JSON解析失败: ") + e.what());
    }
    catch (const std::exception& e) {
        print(MES::_err, "<AI_NET_ANN> 加载失败: " + std::string(e.what()));
        return result<void>::failure(
            network_error::unknown_error, std::string("加载失败: ") + e.what());
    }
}

}
}
}
