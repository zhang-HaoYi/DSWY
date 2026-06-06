// ann_network.cpp - 人工神经网络实现
// 实现多层感知机的训练、推理和模型持久化

#include "AI/network/models/ann_network.h"
#include <random>

namespace AI {
namespace network {
namespace models {

ann_network::ann_network() : optimizer(_SGD) {}

std::vector<float> ann_network::forward(const std::vector<float>& input, int batch_size) {
    if (layers.empty()) {
        return input;
    }

    std::vector<float> current = input;

    for (size_t i = 0; i < layers.size(); ++i) {
        layers[i]->forward(current, batch_size);
        current = layers[i]->output;
    }

    return current;
}

void ann_network::backward(const std::vector<float>& loss_grad, int batch_size) {
    if (layers.empty()) return;

    std::vector<float> current_grad = loss_grad;

    for (int i = static_cast<int>(layers.size()) - 1; i >= 0; --i) {
        if (i > 0) {
            std::vector<float> din;
            layers[i]->backward(current_grad, &din, batch_size, true);
            current_grad = din;
        } else {
            layers[i]->backward(current_grad, nullptr, batch_size, true);
        }
    }
}

void ann_network::update_weights(float learning_rate, float momentum, float beta1, float beta2, float epsilon) {
    if (layers.empty()) return;

    switch (optimizer) {
    case _SGD:
        for (auto& l : layers) {
            for (size_t j = 0; j < l->weights.size(); ++j) {
                l->weights[j] -= learning_rate * l->dw[j];
            }
            for (size_t j = 0; j < l->bias.size(); ++j) {
                l->bias[j] -= learning_rate * l->db[j];
            }
        }
        break;

    case _MOMENTUM: {
        if (momentum_w.empty()) {
            momentum_w.resize(layers.size());
            momentum_b.resize(layers.size());
            for (size_t i = 0; i < layers.size(); ++i) {
                momentum_w[i].resize(layers[i]->weights.size(), 0.0f);
                momentum_b[i].resize(layers[i]->bias.size(), 0.0f);
            }
        }

        for (size_t i = 0; i < layers.size(); ++i) {
            auto& w = layers[i]->weights;
            auto& b = layers[i]->bias;
            auto& dw = layers[i]->dw;
            auto& db = layers[i]->db;
            auto& mw = momentum_w[i];
            auto& mb = momentum_b[i];

            for (size_t j = 0; j < w.size(); ++j) {
                mw[j] = momentum * mw[j] + learning_rate * dw[j];
                w[j] -= mw[j];
            }
            for (size_t j = 0; j < b.size(); ++j) {
                mb[j] = momentum * mb[j] + learning_rate * db[j];
                b[j] -= mb[j];
            }
        }
        break;
    }

    case _ADAM: {
        if (adam_w.empty()) {
            adam_w.resize(layers.size());
            adam_b.resize(layers.size());
            adam_v_w.resize(layers.size());
            adam_v_b.resize(layers.size());
            adam_t.resize(layers.size(), 0);
            for (size_t i = 0; i < layers.size(); ++i) {
                adam_w[i].resize(layers[i]->weights.size(), 0.0f);
                adam_b[i].resize(layers[i]->bias.size(), 0.0f);
                adam_v_w[i].resize(layers[i]->weights.size(), 0.0f);
                adam_v_b[i].resize(layers[i]->bias.size(), 0.0f);
            }
        }

        for (size_t i = 0; i < layers.size(); ++i) {
            adam_t[i]++;
            float lr_t = learning_rate * static_cast<float>(std::sqrt(1.0 - std::pow(static_cast<double>(beta2), adam_t[i])) /
                (1.0 - std::pow(static_cast<double>(beta1), adam_t[i])));

            auto& w = layers[i]->weights;
            auto& b = layers[i]->bias;
            auto& dw = layers[i]->dw;
            auto& db = layers[i]->db;
            auto& mw = adam_w[i];
            auto& mb = adam_b[i];
            auto& vw = adam_v_w[i];  // 二阶矩（权重）
            auto& vb = adam_v_b[i];  // 二阶矩（偏置）

            for (size_t j = 0; j < w.size(); ++j) {
                mw[j] = beta1 * mw[j] + (1.0f - beta1) * dw[j];
                vw[j] = beta2 * vw[j] + (1.0f - beta2) * dw[j] * dw[j];  // 修复：使用正确的二阶矩更新
                w[j] -= lr_t * mw[j] / (std::sqrt(vw[j]) + epsilon);      // 修复：分母使用二阶矩 vw 而非一阶矩 mw
            }
            for (size_t j = 0; j < b.size(); ++j) {
                mb[j] = beta1 * mb[j] + (1.0f - beta1) * db[j];
                vb[j] = beta2 * vb[j] + (1.0f - beta2) * db[j] * db[j];  // 修复：使用正确的二阶矩更新
                b[j] -= lr_t * mb[j] / (std::sqrt(vb[j]) + epsilon);      // 修复：分母使用二阶矩 vb 而非一阶矩 mb
            }
        }
        break;
    }
    }
}

void ann_network::set_optimizer(optimizer_type opt) {
    optimizer = opt;
}

// 设置core优化器对象
void ann_network::set_optimizer(std::unique_ptr<core::optimizer_base> opt) {
    core_optimizer_ = std::move(opt);
}

// 使用core优化器系统更新权重
void ann_network::update_weights_core(float learning_rate) {
    if (!core_optimizer_) {
        // 如果未设置core优化器，回退到旧式更新
        update_weights(learning_rate);
        return;
    }

    for (auto& l : layers) {
        core::param_group group;
        group.params = &l->weights;
        group.grads = &l->dw;
        group.lr = learning_rate;
        core_optimizer_->update(group);
        core_optimizer_->step();
    }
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

bool ann_network::save_model(const std::string& filename) const {
    if (layers.empty()) {
        print(MES::_err, "<AI_NET_ANN> 保存失败: 网络为空");
        return false;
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
        return false;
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
            return false;
        }
        file << j.dump(4);
        file.close();

        print(MES::_inf, "<AI_NET_ANN> 模型已保存至: " + save_path);
        return true;
    }
    catch (const nlohmann::json::exception& e) {
        print(MES::_err, "<AI_NET_ANN> JSON序列化失败: " + std::string(e.what()));
        return false;
    }
    catch (const std::exception& e) {
        print(MES::_err, "<AI_NET_ANN> 保存失败: " + std::string(e.what()));
        return false;
    }
}

bool ann_network::load_model(const std::string& filename) {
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
        return false;
    }

    try {
        std::ifstream file(load_path);
        if (!file.is_open()) {
            print(MES::_err, "<AI_NET_ANN> 加载失败: 无法打开文件 " + load_path);
            return false;
        }

        nlohmann::json j;
        file >> j;
        file.close();

        if (!j.contains("metadata") || !j["metadata"].contains("framework")) {
            print(MES::_err, "<AI_NET_ANN> 加载失败: 无效的模型文件格式，缺少框架标识");
            return false;
        }

        std::string framework = j["metadata"]["framework"];
        if (framework != "mylib_ann") {
            print(MES::_err, "<AI_NET_ANN> 加载失败: 框架不匹配，期望 mylib_ann，实际 " + framework);
            return false;
        }

        if (!j.contains("layers") || !j["layers"].is_array()) {
            print(MES::_err, "<AI_NET_ANN> 加载失败: 无效的模型文件格式");
            return false;
        }

        size_t layer_count = j["layers"].size();
        if (j.contains("metadata") && j["metadata"].contains("optimizer")) {
            optimizer = static_cast<optimizer_type>(j["metadata"]["optimizer"]);
        }

        momentum_w.clear();
        momentum_b.clear();
        adam_w.clear();
        adam_b.clear();
        adam_v_w.clear();
        adam_v_b.clear();
        adam_t.clear();

        layers.clear();
        for (size_t i = 0; i < layer_count; ++i) {
            const auto& layer_json = j["layers"][i];
            int in_size = layer_json["in_size"];
            int out_size = layer_json["out_size"];
            core::activate_type act_type = static_cast<core::activate_type>(layer_json["act_type"]);

            auto new_layer = std::make_unique<layers::layer>(in_size, out_size, act_type);
            new_layer->from_json(layer_json.dump());

            layers.push_back(std::move(new_layer));
        }

        print(MES::_inf, "<AI_NET_ANN> 模型已从 " + load_path + " 加载");
        return true;
    }
    catch (const nlohmann::json::exception& e) {
        print(MES::_err, "<AI_NET_ANN> JSON解析失败: " + std::string(e.what()));
        return false;
    }
    catch (const std::exception& e) {
        print(MES::_err, "<AI_NET_ANN> 加载失败: " + std::string(e.what()));
        return false;
    }
}

}
}
}