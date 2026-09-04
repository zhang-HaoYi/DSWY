// gguf_inference.h - GGUF 模型推理接口
// 为 GGUF 格式模型提供完整的推理支持
//
// 功能：
// - 加载 GGUF 模型
// - 执行模型推理（完整的 Transformer 前向传播）
// - 支持多轮对话
// - GPU/CPU 自动选择
// - 与 AI::network 黑盒调用类集成

#pragma once

#include "gguf_parser.h"
#include "gguf_gpu_backend.h"
#include "../../api/inference.h"
#include "../../../../message/print.hpp"
#include <memory>
#include <vector>
#include <string>
#include <map>
#include <sstream>
#include <algorithm>
#include <cmath>
#include <random>
#include <cstring>
#include <numeric>
#include <chrono>
#include <limits>

namespace AI {
namespace network {
namespace compatible {
namespace gguf {

// ========== GGUF 推理配置 ==========

struct gguf_inference_config {
    std::string model_path;              // 模型路径
    gpu_backend_type device = gpu_backend_type::none;  // 计算设备（none=自动）
    int max_context_length = 2048;       // 最大上下文长度
    float temperature = 0.7f;            // 温度参数
    int top_k = 40;                      // Top-K 采样
    float top_p = 0.9f;                  // Top-P 采样
    float repeat_penalty = 1.1f;         // 重复惩罚
    bool use_gpu = true;                 // 启用 GPU
    bool verbose = false;                // 详细输出
};

// ========== GGUF 推理结果 ==========

struct gguf_inference_result {
    std::string text;                    // 生成的文本
    std::vector<float> logits;           // 最后一层的 logits
    int num_tokens = 0;                  // 生成的 token 数
    float inference_time_ms = 0.0f;      // 推理耗时
    bool success = false;                // 是否成功
    std::string error;                   // 错误信息
};

// ========== GGUF 模型信息 ==========

struct gguf_model_info {
    std::string name;
    std::string architecture;
    std::string description;
    int context_length = 0;
    int embedding_length = 0;
    int num_layers = 0;
    int num_heads = 0;
    int num_kv_heads = 0;
    int vocab_size = 0;
    std::string quantization_type;
    size_t model_size = 0;
    std::map<std::string, std::string> metadata;
};

// ========== CPU 运算辅助（GGUF 推理引擎内部使用） ==========

// 提供 Transformer 推理所需的 CPU 数学运算
struct gguf_cpu_ops {
    // ========== 归一化 ==========

    // RMS Layer Normalization（in-place）
    // x: [n, dim] 展平数组，weight: [dim]，对每行独立做 RMS Norm
    static void rms_norm(std::vector<float>& x, const std::vector<float>& weight,
                         int n, int dim, float eps = 1e-5f) {
        for (int i = 0; i < n; ++i) {
            float* row = &x[i * dim];
            // 计算 RMS
            float sum_sq = 0.0f;
            for (int j = 0; j < dim; ++j) {
                sum_sq += row[j] * row[j];
            }
            float rms = std::sqrt(sum_sq / static_cast<float>(dim) + eps);
            float inv_rms = 1.0f / rms;
            // 应用 weight 和归一化
            for (int j = 0; j < dim; ++j) {
                row[j] = (row[j] * inv_rms) * weight[j];
            }
        }
    }

    // ========== 激活函数 ==========

    // SiLU/Swish: x * sigmoid(x)
    static inline float silu(float x) {
        return x / (1.0f + std::exp(-x));
    }

    // 对向量逐元素应用 SiLU
    static void silu_vec(std::vector<float>& x) {
        for (auto& v : x) {
            v = silu(v);
        }
    }

    // ========== Softmax ==========

    // 对向量做 Softmax（in-place）
    static void softmax(std::vector<float>& x) {
        if (x.empty()) return;
        float max_val = *std::max_element(x.begin(), x.end());
        float sum = 0.0f;
        for (auto& v : x) {
            v = std::exp(v - max_val);
            sum += v;
        }
        if (sum > 0) {
            for (auto& v : x) {
                v /= sum;
            }
        }
    }

    // ========== 矩阵运算 ==========

    // 矩阵-向量乘: y = W * x
    // W 存储为 [rows, cols] 行优先，x 长度为 cols，y 长度为 rows
    static void matmul_mv(const std::vector<float>& W, const std::vector<float>& x,
                          std::vector<float>& y, int rows, int cols) {
        y.assign(rows, 0.0f);
        for (int r = 0; r < rows; ++r) {
            float sum = 0.0f;
            const float* w_row = &W[r * cols];
            for (int c = 0; c < cols; ++c) {
                sum += w_row[c] * x[c];
            }
            y[r] = sum;
        }
    }

    // 矩阵-矩阵乘: C = A * B^T
    // A: [m, k] 行优先, B: [n, k] 行优先, C: [m, n]
    static void matmul_mm(const std::vector<float>& A, const std::vector<float>& B,
                          std::vector<float>& C, int m, int n, int k) {
        C.assign(m * n, 0.0f);
        for (int i = 0; i < m; ++i) {
            const float* a_row = &A[i * k];
            for (int j = 0; j < n; ++j) {
                const float* b_row = &B[j * k];
                float sum = 0.0f;
                for (int t = 0; t < k; ++t) {
                    sum += a_row[t] * b_row[t];
                }
                C[i * n + j] = sum;
            }
        }
    }

    // ========== 注意力 ==========

    // 因果多头注意力（单序列）
    // q/k/v: [seq_len, dim] 展平，分别保存 Q/K/V 投影后的结果
    // 输出 attn_out: [seq_len, dim]
    // head_dim = dim / n_heads
    static void causal_attention(const std::vector<float>& q,
                                  const std::vector<float>& k,
                                  const std::vector<float>& v,
                                  std::vector<float>& attn_out,
                                  int seq_len, int dim, int n_heads) {
        int head_dim = dim / n_heads;
        attn_out.assign(seq_len * dim, 0.0f);

        if (seq_len == 0 || n_heads == 0 || head_dim == 0) return;

        // 逐头计算注意力
        for (int h = 0; h < n_heads; ++h) {
            int head_offset = h * head_dim;

            // 临时存储: scores[seq_len * seq_len]
            std::vector<float> scores(seq_len * seq_len, 0.0f);

            // Q*K^T: scores[i * seq_len + j] = q[i, h] · k[j, h]
            for (int i = 0; i < seq_len; ++i) {
                const float* q_head = &q[i * dim + head_offset];
                for (int j = 0; j <= i; ++j) {  // causal mask: j <= i
                    const float* k_head = &k[j * dim + head_offset];
                    float s = 0.0f;
                    for (int d = 0; d < head_dim; ++d) {
                        s += q_head[d] * k_head[d];
                    }
                    scores[i * seq_len + j] = s / std::sqrt(static_cast<float>(head_dim));
                }
                // 因果掩码: j > i 的位置保持为 0（softmax 后也为 0）
            }

            // 对每个查询位置做 softmax
            for (int i = 0; i < seq_len; ++i) {
                // 找到该行的最大值
                float max_val = -std::numeric_limits<float>::infinity();
                for (int j = 0; j <= i; ++j) {
                    max_val = std::max(max_val, scores[i * seq_len + j]);
                }
                // exp 和求和
                float sum = 0.0f;
                for (int j = 0; j <= i; ++j) {
                    scores[i * seq_len + j] = std::exp(scores[i * seq_len + j] - max_val);
                    sum += scores[i * seq_len + j];
                }
                // 归一化
                if (sum > 0) {
                    for (int j = 0; j <= i; ++j) {
                        scores[i * seq_len + j] /= sum;
                    }
                }
            }

            // scores * V: 得到该头的输出
            for (int i = 0; i < seq_len; ++i) {
                float* out_head = &attn_out[i * dim + head_offset];
                for (int d = 0; d < head_dim; ++d) {
                    float sum = 0.0f;
                    for (int j = 0; j <= i; ++j) {
                        sum += scores[i * seq_len + j] * v[j * dim + head_offset + d];
                    }
                    out_head[d] = sum;
                }
            }
        }
    }

    // ========== 采样 ==========

    // Top-K + 温度采样
    static int sample(const std::vector<float>& logits, float temperature, int top_k) {
        if (logits.empty()) return 0;

        std::vector<float> scaled = logits;

        // 应用温度
        if (temperature > 0 && temperature != 1.0f) {
            float inv_temp = 1.0f / temperature;
            for (auto& v : scaled) {
                v *= inv_temp;
            }
        }

        // Top-K 截断：保留概率最高的 K 个
        if (top_k > 0 && top_k < static_cast<int>(scaled.size())) {
            // 找到第 K 大的值
            std::vector<float> sorted = scaled;
            std::partial_sort(sorted.begin(), sorted.begin() + top_k, sorted.end(),
                              std::greater<float>());
            float kth_value = sorted[top_k - 1];
            // 将小于第 K 大的设为 -inf
            for (auto& v : scaled) {
                if (v < kth_value) {
                    v = -std::numeric_limits<float>::infinity();
                }
            }
        }

        // Softmax 转换为概率
        softmax(scaled);

        // 按概率采样
        std::random_device rd;
        std::mt19937 gen(rd());
        std::uniform_real_distribution<float> dist(0.0f, 1.0f);
        float r = dist(gen);

        float cumulative = 0.0f;
        for (size_t i = 0; i < scaled.size(); ++i) {
            cumulative += scaled[i];
            if (r < cumulative) {
                return static_cast<int>(i);
            }
        }

        // 保底：返回 logits 最大的索引
        auto it = std::max_element(logits.begin(), logits.end());
        return static_cast<int>(std::distance(logits.begin(), it));
    }
};

// ========== GGUF 推理引擎 ==========

class gguf_inference_engine {
public:
    gguf_inference_engine() = default;
    ~gguf_inference_engine() { unload(); }

    // 禁止拷贝
    gguf_inference_engine(const gguf_inference_engine&) = delete;
    gguf_inference_engine& operator=(const gguf_inference_engine&) = delete;

    // ========== 模型管理 ==========

    // 加载模型
    bool load(const gguf_inference_config& config) {
        m_config = config;

        // 初始化 GPU 后端
        if (config.use_gpu) {
            gguf_gpu_config gpu_config;
            gpu_config.preferred_backend = config.device;
            gpu_config.auto_fallback = true;

            if (!gguf_gpu_manager::instance().initialize(gpu_config)) {
                print(MES::_war, "<GGUF_Inference> GPU 初始化失败，使用 CPU");
            }
        }

        // 加载模型
        if (!gguf_gpu_manager::instance().load_model(config.model_path)) {
            m_last_error = "模型加载失败: " + config.model_path;
            print(MES::_err, "<GGUF_Inference> " + m_last_error);
            return false;
        }

        // 解析模型信息
        parse_model_info();

        m_loaded = true;
        print(MES::_inf, "<GGUF_Inference> 模型加载成功: " + config.model_path);
        print(MES::_inf, "  架构: " + m_model_info.architecture);
        print(MES::_inf, "  上下文长度: " + std::to_string(m_model_info.context_length));
        print(MES::_inf, "  嵌入维度: " + std::to_string(m_model_info.embedding_length));
        print(MES::_inf, "  层数: " + std::to_string(m_model_info.num_layers));
        print(MES::_inf, "  注意力头数: " + std::to_string(m_model_info.num_heads));
        print(MES::_inf, "  词表大小: " + std::to_string(m_model_info.vocab_size));

        return true;
    }

    // 卸载模型
    void unload() {
        if (!m_loaded) return;

        gguf_gpu_manager::instance().unload_model();
        m_loaded = false;
        m_context.clear();
        m_last_hidden_state.clear();

        print(MES::_inf, "<GGUF_Inference> 模型已卸载");
    }

    // ========== 推理接口 ==========

    // 文本生成
    gguf_inference_result generate(const std::string& prompt, int max_tokens = 128) {
        gguf_inference_result result;

        if (!m_loaded) {
            result.error = "未加载模型";
            result.success = false;
            return result;
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 第一步：将提示文本 token 化
        std::vector<int> prompt_tokens = tokenize(prompt);
        if (prompt_tokens.empty()) {
            result.error = "提示文本 token 化失败";
            result.success = false;
            return result;
        }

        if (m_config.verbose) {
            print(MES::_inf, "<GGUF_Inference> 提示 tokens: " + std::to_string(prompt_tokens.size()));
        }

        // 将 prompt tokens 加入上下文序列（保留之前的上下文作多轮对话支持）
        m_context.insert(m_context.end(), prompt_tokens.begin(), prompt_tokens.end());

        // 限制上下文长度
        int max_ctx = m_config.max_context_length;
        if (static_cast<int>(m_context.size()) > max_ctx) {
            m_context.erase(m_context.begin(), m_context.begin() + (m_context.size() - max_ctx));
        }

        // 生成文本
        std::string generated_text;
        result.num_tokens = 0;

        // 主生成循环
        for (int step = 0; step < max_tokens; ++step) {
            // 前向传播：执行完整的 Transformer 推理
            std::vector<float> logits;
            bool forward_ok = forward_transformer(m_context, logits);
            if (!forward_ok) {
                result.error = "Transformer 前向传播失败";
                result.success = false;
                return result;
            }

            // 采样下一个 token
            int next_token = gguf_cpu_ops::sample(logits, m_config.temperature, m_config.top_k);

            // 将 token 转换为文本
            std::string token_str = token_to_text(next_token);
            generated_text += token_str;

            // 将新 token 追加到上下文
            m_context.push_back(next_token);
            result.num_tokens++;

            // 限制上下文长度
            if (static_cast<int>(m_context.size()) > max_ctx) {
                m_context.erase(m_context.begin(), m_context.begin() + (m_context.size() - max_ctx));
            }

            // 保存最终 logits
            result.logits = logits;

            // 检查停止条件：遇到结束符或特殊 token
            if (next_token == 0 || next_token == 2) {  // <unk> 或 <eos>
                if (m_config.verbose) {
                    print(MES::_inf, "<GGUF_Inference> 遇到结束符，停止生成");
                }
                break;
            }
        }

        result.text = generated_text;
        result.success = true;

        auto end = std::chrono::high_resolution_clock::now();
        result.inference_time_ms =
            std::chrono::duration<float, std::milli>(end - start).count();

        if (m_config.verbose) {
            print(MES::_inf, "<GGUF_Inference> 生成完成，耗时: " +
                  std::to_string(result.inference_time_ms) + " ms, tokens: " +
                  std::to_string(result.num_tokens));
        }

        return result;
    }

    // 多轮对话
    gguf_inference_result chat(const std::vector<std::pair<std::string, std::string>>& messages,
                              int max_tokens = 128) {
        // 构建对话提示
        std::ostringstream prompt;
        for (const auto& msg : messages) {
            if (msg.first == "user") {
                prompt << "User: " << msg.second << "\n";
            } else if (msg.first == "assistant") {
                prompt << "Assistant: " << msg.second << "\n";
            } else if (msg.first == "system") {
                prompt << "System: " << msg.second << "\n";
            }
        }
        prompt << "Assistant: ";

        return generate(prompt.str(), max_tokens);
    }

    // 获取嵌入向量
    std::vector<float> get_embeddings(const std::string& text) {
        if (!m_loaded) {
            print(MES::_err, "<GGUF_Inference> 未加载模型");
            return {};
        }

        // Token 化输入文本
        std::vector<int> tokens = tokenize(text);
        if (tokens.empty()) {
            print(MES::_err, "<GGUF_Inference> 文本 token 化失败");
            return {};
        }

        // 获取模型维度
        int dim = m_model_info.embedding_length;
        int seq_len = static_cast<int>(tokens.size());

        // 执行前向传播获取隐藏状态
        // 前向传播完成后，m_last_hidden_state 保存最后一个位置的隐藏状态
        std::vector<float> logits;
        bool forward_ok = forward_transformer(tokens, logits);

        if (!forward_ok || m_last_hidden_state.empty()) {
            print(MES::_err, "<GGUF_Inference> 前向传播获取嵌入向量失败");
            return {};
        }

        // 提取最后一个 token 对应的隐藏状态作为嵌入向量
        // m_last_hidden_state 布局为 [seq_len, dim]
        int last_pos = seq_len - 1;
        std::vector<float> embedding(m_last_hidden_state.begin() + last_pos * dim,
                                     m_last_hidden_state.begin() + (last_pos + 1) * dim);

        if (m_config.verbose) {
            print(MES::_inf, "<GGUF_Inference> 嵌入向量提取成功, 维度: " +
                  std::to_string(embedding.size()));
        }

        return embedding;
    }

    // ========== 状态查询 ==========

    bool is_loaded() const { return m_loaded; }
    const gguf_model_info& get_model_info() const { return m_model_info; }
    const std::string& get_last_error() const { return m_last_error; }

    // 获取 GPU 状态
    std::string get_gpu_status() const {
        return gguf_gpu_manager::instance().get_status();
    }

    // 获取当前上下文长度
    int context_length() const { return static_cast<int>(m_context.size()); }

    // 清除上下文（开始新对话）
    void clear_context() {
        m_context.clear();
        m_last_hidden_state.clear();
    }

private:
    // ========== 解析模型信息 ==========

    void parse_model_info() {
        const gguf_parser* parser = gguf_gpu_manager::instance().get_parser();
        if (!parser) {
            print(MES::_war, "<GGUF_Inference> 无法访问模型解析器，使用默认模型信息");
            m_model_info.name = "Unknown";
            m_model_info.architecture = "Unknown";
            m_model_info.context_length = m_config.max_context_length;
            return;
        }

        const auto& meta = parser->all_metadata();

        // 记录所有元数据到 model_info.metadata
        for (const auto& [key, val] : meta) {
            std::string val_str;
            switch (val.type) {
                case gguf_metadata_value_type::STRING:
                    val_str = val.as_string();
                    break;
                case gguf_metadata_value_type::BOOL:
                    val_str = val.as_bool() ? "true" : "false";
                    break;
                case gguf_metadata_value_type::UINT32:
                case gguf_metadata_value_type::INT32:
                case gguf_metadata_value_type::UINT64:
                case gguf_metadata_value_type::INT64:
                    val_str = std::to_string(val.val_int64);
                    break;
                case gguf_metadata_value_type::FLOAT32:
                case gguf_metadata_value_type::FLOAT64:
                    val_str = std::to_string(val.val_float64);
                    break;
                default:
                    val_str = "(unknown type)";
                    break;
            }
            m_model_info.metadata[key] = val_str;
        }

        // 基本信息
        auto get_str = [&](const std::string& k) -> std::string {
            auto it = meta.find(k);
            if (it != meta.end() && it->second.type == gguf_metadata_value_type::STRING)
                return it->second.as_string();
            return "";
        };
        auto get_int = [&](const std::string& k) -> int64_t {
            auto it = meta.find(k);
            if (it != meta.end()) return it->second.val_int64;
            return 0;
        };
        auto get_float = [&](const std::string& k) -> double {
            auto it = meta.find(k);
            if (it != meta.end()) return it->second.val_float64;
            return 0.0;
        };

        m_model_info.name = get_str("general.name");
        m_model_info.description = get_str("general.description");
        m_model_info.architecture = get_str("general.architecture");

        // 确定架构前缀（如 llama, falcon, gptneox, mpt 等）
        std::string arch = m_model_info.architecture;
        std::string prefix = arch;

        // 根据架构提取特定参数
        m_model_info.context_length = static_cast<int>(get_int(prefix + ".context_length"));
        if (m_model_info.context_length <= 0) {
            // 尝试备用 key
            m_model_info.context_length = static_cast<int>(get_int(prefix + ".max_position_embeddings"));
        }
        // 如果仍然没取到，使用配置的默认值
        if (m_model_info.context_length <= 0) {
            m_model_info.context_length = m_config.max_context_length;
        }

        m_model_info.embedding_length = static_cast<int>(get_int(prefix + ".embedding_length"));
        if (m_model_info.embedding_length <= 0) {
            m_model_info.embedding_length = static_cast<int>(get_int(prefix + ".hidden_size"));
        }

        m_model_info.num_layers = static_cast<int>(get_int(prefix + ".block_count"));
        if (m_model_info.num_layers <= 0) {
            m_model_info.num_layers = static_cast<int>(get_int(prefix + ".num_hidden_layers"));
        }

        m_model_info.num_heads = static_cast<int>(get_int(prefix + ".attention.head_count"));
        if (m_model_info.num_heads <= 0) {
            m_model_info.num_heads = static_cast<int>(get_int(prefix + ".num_attention_heads"));
        }

        m_model_info.num_kv_heads = static_cast<int>(get_int(prefix + ".attention.head_count_kv"));
        if (m_model_info.num_kv_heads <= 0) {
            m_model_info.num_kv_heads = m_model_info.num_heads;  // 默认为 MHA
        }

        // 从 token_embd.weight 张量形状推断 vocab_size
        m_model_info.vocab_size = deduce_vocab_size();

        // 量化类型
        int ftype = static_cast<int>(get_int("general.file_type"));
        switch (ftype) {
            case 0: m_model_info.quantization_type = "F32"; break;
            case 1: m_model_info.quantization_type = "F16"; break;
            case 2: m_model_info.quantization_type = "Q4_0"; break;
            case 3: m_model_info.quantization_type = "Q4_1"; break;
            case 6: m_model_info.quantization_type = "Q5_0"; break;
            case 7: m_model_info.quantization_type = "Q5_1"; break;
            case 8: m_model_info.quantization_type = "Q8_0"; break;
            default: m_model_info.quantization_type = "Unknown(" + std::to_string(ftype) + ")"; break;
        }

        // 模型文件大小
        const auto& tensors = parser->tensors();
        size_t total_size = 0;
        for (const auto& t : tensors) {
            total_size += static_cast<size_t>(t.data_size());
        }
        m_model_info.model_size = total_size;
    }

    // 从 token_embd.weight 的 tensor 形状推断词表大小
    int deduce_vocab_size() const {
        const gguf_parser* parser = gguf_gpu_manager::instance().get_parser();
        if (!parser) return 0;

        const gguf_tensor_info* embed = parser->find_tensor("token_embd.weight");
        if (!embed) return 0;

        // GGUF 存储：dims[0] = 最快变化维度（嵌入维度），dims[1] = 最慢变化维度（词表大小）
        if (embed->dims.size() >= 2) {
            return static_cast<int>(embed->dims[1]);  // 词表大小是慢维度
        }
        return 0;
    }

    // ========== Token 化 ==========

    // 简易字符级 Token 化（占位实现，生产环境应使用 SentencePiece/BPE 分词器）
    std::vector<int> tokenize(const std::string& text) const {
        std::vector<int> tokens;
        tokens.reserve(text.size());

        int vocab_size = m_model_info.vocab_size;
        if (vocab_size <= 0) vocab_size = 256;  // 保底

        for (size_t i = 0; i < text.size(); ++i) {
            unsigned char c = static_cast<unsigned char>(text[i]);
            // 将字符映射到 token ID 范围 [1, 256)（0 保留为 <unk>）
            int token_id = static_cast<int>(c) % (vocab_size - 1) + 1;
            tokens.push_back(token_id);
        }

        return tokens;
    }

    // Token 到文本的简易映射
    std::string token_to_text(int token_id) const {
        // 简易实现：将 token ID 的低 8 位映射回 ASCII 字符
        // 实际模型应对应 tokenizer 的 decode 逻辑
        if (token_id >= 1 && token_id <= 255) {
            char c = static_cast<char>(token_id - 1);
            // 只保留可打印字符
            if (std::isprint(static_cast<unsigned char>(c))) {
                return std::string(1, c);
            }
        }
        // 特殊 token 映射为空格
        return " ";
    }

    // ========== Transformer 前向传播 ==========

    // 在给定 token 序列上执行完整的 Transformer 推理
    // tokens: 输入 token ID 序列
    // output_logits: 最后位置的 logits 向量
    // 返回 false 表示失败
    bool forward_transformer(const std::vector<int>& tokens, std::vector<float>& output_logits) {
        int seq_len = static_cast<int>(tokens.size());
        if (seq_len == 0) return false;

        int dim = m_model_info.embedding_length;
        int n_layers = m_model_info.num_layers;
        int n_heads = m_model_info.num_heads;

        if (dim <= 0 || n_layers <= 0 || n_heads <= 0) {
            print(MES::_err, "<GGUF_Inference> 模型参数无效: dim=" +
                  std::to_string(dim) + ", layers=" + std::to_string(n_layers) +
                  ", heads=" + std::to_string(n_heads));
            return false;
        }

        // ====== 第 1 步：加载 token 嵌入 ======
        std::vector<float> embed_weight;
        if (!gguf_gpu_manager::instance().get_tensor_data("token_embd.weight", embed_weight)) {
            print(MES::_err, "<GGUF_Inference> 无法加载 token_embd.weight");
            return false;
        }

        int vocab_size = m_model_info.vocab_size;
        if (vocab_size <= 0) {
            // 从嵌入权重形状推断：权重为 [vocab_size, dim]
            vocab_size = static_cast<int>(embed_weight.size()) / dim;
            if (vocab_size <= 0) return false;
        }

        // 嵌入查找: hidden_states [seq_len, dim]
        std::vector<float> hidden_states(seq_len * dim, 0.0f);
        for (int i = 0; i < seq_len; ++i) {
            int token_id = tokens[i];
            if (token_id >= 0 && token_id < vocab_size) {
                std::memcpy(&hidden_states[i * dim],
                            &embed_weight[token_id * dim],
                            dim * sizeof(float));
            }
            // 越界的 token_id 保持为 0（零填充）
        }

        // ====== 第 2 步：逐层运行 Transformer 层 ======

        for (int layer = 0; layer < n_layers; ++layer) {
            std::string prefix = "blk." + std::to_string(layer) + ".";

            // --- 注意力子层 ---

            // 加载注意力 LayerNorm 权重
            std::vector<float> attn_norm_w;
            if (!gguf_gpu_manager::instance().get_tensor_data(prefix + "attn_norm.weight", attn_norm_w)) {
                // 尝试备用名称
                gguf_gpu_manager::instance().get_tensor_data(prefix + "attention_norm.weight", attn_norm_w);
                if (attn_norm_w.empty()) {
                    attn_norm_w.assign(dim, 1.0f);  // 保底
                }
            }

            // RMS Norm
            std::vector<float> normed = hidden_states;  // 拷贝
            gguf_cpu_ops::rms_norm(normed, attn_norm_w, seq_len, dim);

            // Q 投影: Q [seq_len, dim] = normed 经 Wq 线性变换
            std::vector<float> q_weight;
            if (!gguf_gpu_manager::instance().get_tensor_data(prefix + "attn.q.weight", q_weight)) {
                print(MES::_err, "<GGUF_Inference> 层 " + std::to_string(layer) + " 缺少 q.weight");
                return false;
            }
            std::vector<float> q(seq_len * dim, 0.0f);
            for (int i = 0; i < seq_len; ++i) {
                const float* n_row = &normed[i * dim];
                float* q_row = &q[i * dim];
                for (int r = 0; r < dim; ++r) {
                    float sum = 0.0f;
                    const float* w_row = &q_weight[r * dim];
                    for (int c = 0; c < dim; ++c) {
                        sum += w_row[c] * n_row[c];
                    }
                    q_row[r] = sum;
                }
            }

            // K 投影
            std::vector<float> k_weight;
            if (!gguf_gpu_manager::instance().get_tensor_data(prefix + "attn.k.weight", k_weight)) {
                print(MES::_err, "<GGUF_Inference> 层 " + std::to_string(layer) + " 缺少 k.weight");
                return false;
            }
            std::vector<float> k(seq_len * dim, 0.0f);
            for (int i = 0; i < seq_len; ++i) {
                const float* n_row = &normed[i * dim];
                float* k_row = &k[i * dim];
                for (int r = 0; r < dim; ++r) {
                    float sum = 0.0f;
                    const float* w_row = &k_weight[r * dim];
                    for (int c = 0; c < dim; ++c) {
                        sum += w_row[c] * n_row[c];
                    }
                    k_row[r] = sum;
                }
            }

            // V 投影
            std::vector<float> v_weight;
            if (!gguf_gpu_manager::instance().get_tensor_data(prefix + "attn.v.weight", v_weight)) {
                print(MES::_err, "<GGUF_Inference> 层 " + std::to_string(layer) + " 缺少 v.weight");
                return false;
            }
            std::vector<float> v(seq_len * dim, 0.0f);
            for (int i = 0; i < seq_len; ++i) {
                const float* n_row = &normed[i * dim];
                float* v_row = &v[i * dim];
                for (int r = 0; r < dim; ++r) {
                    float sum = 0.0f;
                    const float* w_row = &v_weight[r * dim];
                    for (int c = 0; c < dim; ++c) {
                        sum += w_row[c] * n_row[c];
                    }
                    v_row[r] = sum;
                }
            }

            // 因果多头注意力
            std::vector<float> attn_out;
            gguf_cpu_ops::causal_attention(q, k, v, attn_out, seq_len, dim, n_heads);

            // O 投影（注意力输出投影）
            std::vector<float> o_weight;
            if (!gguf_gpu_manager::instance().get_tensor_data(prefix + "attn.o.weight", o_weight)) {
                print(MES::_err, "<GGUF_Inference> 层 " + std::to_string(layer) + " 缺少 o.weight");
                return false;
            }
            std::vector<float> attn_proj(seq_len * dim, 0.0f);
            for (int i = 0; i < seq_len; ++i) {
                const float* a_row = &attn_out[i * dim];
                float* o_row = &attn_proj[i * dim];
                for (int r = 0; r < dim; ++r) {
                    float sum = 0.0f;
                    const float* w_row = &o_weight[r * dim];
                    for (int c = 0; c < dim; ++c) {
                        sum += w_row[c] * a_row[c];
                    }
                    o_row[r] = sum;
                }
            }

            // 残差连接: hidden_states = hidden_states + attn_proj
            for (int i = 0; i < seq_len * dim; ++i) {
                hidden_states[i] += attn_proj[i];
            }

            // --- FFN 子层 ---

            // 加载 FFN LayerNorm 权重
            std::vector<float> ffn_norm_w;
            if (!gguf_gpu_manager::instance().get_tensor_data(prefix + "ffn_norm.weight", ffn_norm_w)) {
                // 尝试备用名称
                gguf_gpu_manager::instance().get_tensor_data(prefix + "ffn.attention_norm.weight", ffn_norm_w);
                if (ffn_norm_w.empty()) {
                    ffn_norm_w.assign(dim, 1.0f);  // 保底
                }
            }

            // RMS Norm
            normed = hidden_states;
            gguf_cpu_ops::rms_norm(normed, ffn_norm_w, seq_len, dim);

            // Gate 投影 (SiLU)
            std::vector<float> gate_weight;
            if (!gguf_gpu_manager::instance().get_tensor_data(prefix + "ffn.gate.weight", gate_weight)) {
                print(MES::_err, "<GGUF_Inference> 层 " + std::to_string(layer) + " 缺少 gate.weight");
                return false;
            }
            std::vector<float> gate(seq_len * dim, 0.0f);
            for (int i = 0; i < seq_len; ++i) {
                const float* n_row = &normed[i * dim];
                float* g_row = &gate[i * dim];
                for (int r = 0; r < dim; ++r) {
                    float sum = 0.0f;
                    const float* w_row = &gate_weight[r * dim];
                    for (int c = 0; c < dim; ++c) {
                        sum += w_row[c] * n_row[c];
                    }
                    g_row[r] = gguf_cpu_ops::silu(sum);  // 先计算再激活
                }
            }

            // Up 投影
            std::vector<float> up_weight;
            if (!gguf_gpu_manager::instance().get_tensor_data(prefix + "ffn.up.weight", up_weight)) {
                print(MES::_err, "<GGUF_Inference> 层 " + std::to_string(layer) + " 缺少 up.weight");
                return false;
            }
            std::vector<float> up(seq_len * dim, 0.0f);
            for (int i = 0; i < seq_len; ++i) {
                const float* n_row = &normed[i * dim];
                float* u_row = &up[i * dim];
                for (int r = 0; r < dim; ++r) {
                    float sum = 0.0f;
                    const float* w_row = &up_weight[r * dim];
                    for (int c = 0; c < dim; ++c) {
                        sum += w_row[c] * n_row[c];
                    }
                    u_row[r] = sum;
                }
            }

            // 逐元素相乘: gate * up
            for (int i = 0; i < seq_len * dim; ++i) {
                gate[i] *= up[i];
            }

            // Down 投影
            std::vector<float> down_weight;
            if (!gguf_gpu_manager::instance().get_tensor_data(prefix + "ffn.down.weight", down_weight)) {
                print(MES::_err, "<GGUF_Inference> 层 " + std::to_string(layer) + " 缺少 down.weight");
                return false;
            }
            std::vector<float> down(seq_len * dim, 0.0f);
            for (int i = 0; i < seq_len; ++i) {
                const float* g_row = &gate[i * dim];
                float* d_row = &down[i * dim];
                for (int r = 0; r < dim; ++r) {
                    float sum = 0.0f;
                    const float* w_row = &down_weight[r * dim];
                    for (int c = 0; c < dim; ++c) {
                        sum += w_row[c] * g_row[c];
                    }
                    d_row[r] = sum;
                }
            }

            // 残差连接: hidden_states = hidden_states + down
            for (int i = 0; i < seq_len * dim; ++i) {
                hidden_states[i] += down[i];
            }
        }

        // ====== 第 3 步：最终输出归一化和投影 ======

        // 最终 RMS Norm
        int last_pos = seq_len - 1;
        std::vector<float> final_hidden(hidden_states.begin() + last_pos * dim,
                                        hidden_states.begin() + (last_pos + 1) * dim);

        // 加载 output_norm.weight（已在 generate 中预加载）
        std::vector<float> out_norm_weight;
        if (!gguf_gpu_manager::instance().get_tensor_data("output_norm.weight", out_norm_weight)) {
            gguf_gpu_manager::instance().get_tensor_data("norm.weight", out_norm_weight);
            if (out_norm_weight.empty()) {
                out_norm_weight.assign(dim, 1.0f);
            }
        }

        // 对最后位置做 RMS Norm
        std::vector<float> normed_out = final_hidden;
        gguf_cpu_ops::rms_norm(normed_out, out_norm_weight, 1, dim);

        // 输出投影: logits = normed_out @ output_weight^T
        std::vector<float> out_weight;
        if (!gguf_gpu_manager::instance().get_tensor_data("output.weight", out_weight)) {
            if (!gguf_gpu_manager::instance().get_tensor_data("head.weight", out_weight)) {
                // 权重绑定（tied embeddings）模式：output 与 token_embd 共享
                gguf_gpu_manager::instance().get_tensor_data("token_embd.weight", out_weight);
            }
            if (out_weight.empty()) {
                print(MES::_err, "<GGUF_Inference> 缺少 output.weight / head.weight / token_embd.weight");
                return false;
            }
        }

        int out_vocab = static_cast<int>(out_weight.size()) / dim;
        output_logits.assign(out_vocab, 0.0f);
        for (int r = 0; r < out_vocab; ++r) {
            float sum = 0.0f;
            const float* w_row = &out_weight[r * dim];
            for (int c = 0; c < dim; ++c) {
                sum += w_row[c] * normed_out[c];
            }
            output_logits[r] = sum;
        }

        // 保存最后的隐藏状态（供 get_embeddings 使用）
        m_last_hidden_state = std::move(hidden_states);

        return true;
    }

    bool m_loaded = false;
    gguf_inference_config m_config;
    gguf_model_info m_model_info;
    std::string m_last_error;

    // 上下文管理
    std::vector<int> m_context;              // 当前上下文 token 序列
    std::vector<float> m_last_hidden_state;  // 最近一次前向传播的隐藏状态（供 get_embeddings 使用）
};

// ========== 便捷函数 ==========

// 创建 GGUF 推理引擎
inline std::unique_ptr<gguf_inference_engine> create_gguf_engine(
    const std::string& model_path,
    gpu_backend_type device = gpu_backend_type::none
) {
    auto engine = std::make_unique<gguf_inference_engine>();

    gguf_inference_config config;
    config.model_path = model_path;
    config.device = device;

    if (!engine->load(config)) {
        return nullptr;
    }

    return engine;
}

} // namespace gguf
} // namespace compatible
} // namespace network
} // namespace AI