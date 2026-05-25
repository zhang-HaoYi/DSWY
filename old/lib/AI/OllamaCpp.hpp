#ifndef OLLAMACPP_HPP
#define OLLAMACPP_HPP

#include <string>
#include <vector>
#include <map>
#include <functional>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <cstdint>

// Include 第三方库
#include <httplib.h>
#include <nlohmann/json.hpp>

namespace AI {
    namespace ollama {

        using json = nlohmann::json;

        // 定义模型信息结构体
        struct ModelInfo {
            std::string name;
            std::string modified_at;
            uint64_t size;
            std::string digest;
            json details;

            // 从 JSON 对象创建 ModelInfo 实例
            static ModelInfo from_json(const json& j) {
                ModelInfo info;
                info.name = j.value("name", "");
                info.modified_at = j.value("modified_at", "");
                info.size = j.value("size", 0);
                info.digest = j.value("digest", "");
                info.details = j.value("details", json{});
                return info;
            }
        };

        // 定义生成选项结构体
        struct GenerateOptions {
            int num_predict = -1;
            double temperature = 0.8;
            int top_k = 40;
            double top_p = 0.9;
            double min_p = 0.0;
            double repeat_penalty = 1.1;
            int presence_penalty = 0;
            int frequency_penalty = 0;
            std::string stop = "";
            int num_ctx = 2048;

            // 将生成选项转换为 JSON 对象
            json to_json() const {
                json j;
                if (num_predict >= 0) j["num_predict"] = num_predict;
                j["temperature"] = temperature;
                j["top_k"] = top_k;
                j["top_p"] = top_p;
                if (min_p > 0.0) j["min_p"] = min_p;
                j["repeat_penalty"] = repeat_penalty;
                if (presence_penalty != 0) j["presence_penalty"] = presence_penalty;
                if (frequency_penalty != 0) j["frequency_penalty"] = frequency_penalty;
                if (!stop.empty()) j["stop"] = stop;
                j["num_ctx"] = num_ctx;
                return j;
            }
        };

        // 定义聊天消息结构体
        struct ChatMessage {
            std::string role;
            std::string content;

            // 将聊天消息转换为 JSON 对象
            json to_json() const {
                return json{ {"role", role}, {"content", content} };
            }

            // 从 JSON 对象创建 ChatMessage 实例
            static ChatMessage from_json(const json& j) {
                return ChatMessage{
                    j.value("role", ""),
                    j.value("content", "")
                };
            }
        };

        // 定义生成响应结构体
        struct GenerateResponse {
            std::string model;
            std::string response;
            bool done;
            std::string context;
            int64_t total_duration = 0;
            int64_t load_duration = 0;
            int64_t prompt_eval_count = 0;
            int64_t prompt_eval_duration = 0;
            int64_t eval_count = 0;
            int64_t eval_duration = 0;

            // 从 JSON 对象创建 GenerateResponse 实例
            static GenerateResponse from_json(const json& j) {
                GenerateResponse resp;
                resp.model = j.value("model", "");

                // 处理生成和聊天 API 的响应格式
                if (j.contains("response")) {
                    resp.response = j["response"];
                } else if (j.contains("message") && j["message"].contains("content")) {
                    resp.response = j["message"]["content"];
                }

                resp.done = j.value("done", false);
                if (j.contains("context")) {
                    std::vector<int> ctx = j["context"];
                    std::stringstream ss;
                    for (size_t i = 0; i < ctx.size(); ++i) {
                        if (i > 0) ss << ",";
                        ss << ctx[i];
                    }
                    resp.context = ss.str();
                }
                resp.total_duration = j.value("total_duration", 0);
                resp.load_duration = j.value("load_duration", 0);
                resp.prompt_eval_count = j.value("prompt_eval_count", 0);
                resp.prompt_eval_duration = j.value("prompt_eval_duration", 0);
                resp.eval_count = j.value("eval_count", 0);
                resp.eval_duration = j.value("eval_duration", 0);
                return resp;
            }
        };

        // 定义流回调函数类型
        using StreamCallback = std::function<bool(const GenerateResponse&)>;

        // 定义 HTTP 配置结构体
        struct HttpConfig {
            std::map<std::string, std::string> headers;
            int timeout = 30;
            std::string proxy;

            // 将 HTTP 配置转换为 httplib::Headers 对象
            httplib::Headers to_httplib_headers() const {
                httplib::Headers h;
                for (const auto& [key, value] : headers) {
                    h.insert({ key, value });
                }
                return h;
            }
        };

        // 定义客户端类
        class Client {
        public:
            // 构造函数，初始化服务器地址和端口
            explicit Client(const std::string& host = "localhost", int port = 11434);
            // 析构函数
            ~Client();

            // 删除复制构造函数和赋值操作符
            Client(const Client&) = delete;
            Client& operator=(const Client&) = delete;
            // 允许移动构造函数和赋值操作符
            Client(Client&&) noexcept = default;
            Client& operator=(Client&&) noexcept = default;

            // 设置 HTTP 配置
            void set_http_config(const HttpConfig& config);

            // 列出所有模型
            std::vector<ModelInfo> list();
            // 拉取指定模型，并可选地使用流回调
            bool pull(const std::string& model_name, StreamCallback stream_callback = nullptr);

            // 生成文本
            GenerateResponse generate(
                const std::string& model,
                const std::string& prompt,
                const GenerateOptions& options = GenerateOptions{}
            );

            // 流式生成文本
            void generate_stream(
                const std::string& model,
                const std::string& prompt,
                StreamCallback callback,
                const GenerateOptions& options = GenerateOptions{}
            );

            // 进行聊天
            GenerateResponse chat(
                const std::string& model,
                const std::vector<ChatMessage>& messages,
                const GenerateOptions& options = GenerateOptions{}
            );

            // 流式聊天
            void chat_stream(
                const std::string& model,
                const std::vector<ChatMessage>& messages,
                StreamCallback callback,
                const GenerateOptions& options = GenerateOptions{}
            );

            // 检查服务器是否可用
            bool is_available();

        private:
            std::string host_;
            int port_;
            std::string base_url_;
            HttpConfig http_config_;
            std::mutex mutex_;

            // 获取 httplib 客户端实例
            std::unique_ptr<httplib::Client> get_client();
            // 发送 POST 请求
            json post(const std::string& endpoint, const json& body);
            // 发送 GET 请求
            json get(const std::string& endpoint);
            // 处理流式响应
            void handle_stream_response(const httplib::Response& response, StreamCallback callback);
        };

        inline Client::Client(const std::string& host, int port)
            : host_(host), port_(port) {
            std::stringstream ss;
            ss << "http://" << host << ":" << port;
            base_url_ = ss.str();
        }

        inline Client::~Client() = default;

        inline void Client::set_http_config(const HttpConfig& config) {
            http_config_ = config;
        }

        inline std::unique_ptr<httplib::Client> Client::get_client() {
            std::lock_guard<std::mutex> lock(mutex_);

            auto client = std::make_unique<httplib::Client>(host_.c_str(), port_);
            client->set_connection_timeout(http_config_.timeout);
            client->set_read_timeout(http_config_.timeout);
            client->set_write_timeout(http_config_.timeout);

            return client;
        }

        inline json Client::post(const std::string& endpoint, const json& body) {
            auto client = get_client();
            auto headers = http_config_.to_httplib_headers();
            headers.insert({ "Content-Type", "application/json" });

            std::string body_str = body.dump();
            auto res = client->Post(endpoint.c_str(), headers, body_str, "application/json");

            if (!res) {
                throw std::runtime_error("Cannot connect to Ollama server: " + base_url_);
            }

            if (res->status != 200) {
                throw std::runtime_error("HTTP error: " + std::to_string(res->status) + " - " + res->body);
            }

            try {
                return json::parse(res->body);
            } catch (const json::parse_error& e) {
                throw std::runtime_error("JSON parse error: " + std::string(e.what()));
            }
        }

        inline json Client::get(const std::string& endpoint) {
            auto client = get_client();
            auto headers = http_config_.to_httplib_headers();

            auto res = client->Get(endpoint.c_str(), headers);

            if (!res) {
                throw std::runtime_error("Cannot connect to Ollama server: " + base_url_);
            }

            if (res->status != 200) {
                throw std::runtime_error("HTTP error: " + std::to_string(res->status) + " - " + res->body);
            }

            try {
                return json::parse(res->body);
            } catch (const json::parse_error& e) {
                throw std::runtime_error("JSON parse error: " + std::string(e.what()));
            }
        }

        inline void Client::handle_stream_response(const httplib::Response& response, StreamCallback callback) {
            std::istringstream stream(response.body);
            std::string line;

            while (std::getline(stream, line)) {
                if (line.empty()) continue;

                try {
                    json j = json::parse(line);
                    GenerateResponse resp = GenerateResponse::from_json(j);

                    if (callback && !callback(resp)) {
                        break;
                    }

                    if (resp.done) {
                        break;
                    }
                } catch (const json::parse_error&) {
                    continue;
                }
            }
        }

        inline bool Client::is_available() {
            try {
                auto client = get_client();
                auto res = client->Get("/api/tags");
                return res && res->status == 200;
            } catch (...) {
                return false;
            }
        }

        inline std::vector<ModelInfo> Client::list() {
            json response = get("/api/tags");

            std::vector<ModelInfo> models;
            if (response.contains("models")) {
                for (const auto& model_json : response["models"]) {
                    models.push_back(ModelInfo::from_json(model_json));
                }
            }

            return models;
        }

        inline bool Client::pull(const std::string& model_name, StreamCallback stream_callback) {
            json body;
            body["name"] = model_name;
            body["stream"] = (stream_callback != nullptr);

            auto client = get_client();
            auto headers = http_config_.to_httplib_headers();
            headers.insert({ "Content-Type", "application/json" });

            std::string body_str = body.dump();

            if (stream_callback) {
                auto res = client->Post("/api/pull", headers, body_str, "application/json");

                if (!res) {
                    throw std::runtime_error("Cannot connect to Ollama server: " + base_url_);
                }

                if (res->status != 200) {
                    throw std::runtime_error("HTTP error: " + std::to_string(res->status) + " - " + res->body);
                }

                handle_stream_response(*res, stream_callback);
            } else {
                auto res = client->Post("/api/pull", headers, body_str, "application/json");

                if (!res) {
                    throw std::runtime_error("Cannot connect to Ollama server: " + base_url_);
                }

                if (res->status != 200) {
                    throw std::runtime_error("HTTP error: " + std::to_string(res->status) + " - " + res->body);
                }
            }

            return true;
        }

        inline GenerateResponse Client::generate(
            const std::string& model,
            const std::string& prompt,
            const GenerateOptions& options) {

            json body;
            body["model"] = model;
            body["prompt"] = prompt;
            body["stream"] = false;
            body["options"] = options.to_json();

            json response = post("/api/generate", body);
            return GenerateResponse::from_json(response);
        }

        inline void Client::generate_stream(
            const std::string& model,
            const std::string& prompt,
            StreamCallback callback,
            const GenerateOptions& options) {

            json body;
            body["model"] = model;
            body["prompt"] = prompt;
            body["stream"] = true;
            body["options"] = options.to_json();

            auto client = get_client();
            auto headers = http_config_.to_httplib_headers();
            headers.insert({ "Content-Type", "application/json" });

            std::string body_str = body.dump();
            auto res = client->Post("/api/generate", headers, body_str, "application/json");

            if (!res) {
                throw std::runtime_error("Cannot connect to Ollama server: " + base_url_);
            }

            if (res->status != 200) {
                throw std::runtime_error("HTTP error: " + std::to_string(res->status) + " - " + res->body);
            }

            handle_stream_response(*res, callback);
        }

        inline GenerateResponse Client::chat(
            const std::string& model,
            const std::vector<ChatMessage>& messages,
            const GenerateOptions& options) {

            json body;
            body["model"] = model;
            body["stream"] = false;

            json messages_json = json::array();
            for (const auto& msg : messages) {
                messages_json.push_back(msg.to_json());
            }
            body["messages"] = messages_json;
            body["options"] = options.to_json();

            json response = post("/api/chat", body);
            return GenerateResponse::from_json(response);
        }

        inline void Client::chat_stream(
            const std::string& model,
            const std::vector<ChatMessage>& messages,
            StreamCallback callback,
            const GenerateOptions& options) {

            json body;
            body["model"] = model;
            body["stream"] = true;

            json messages_json = json::array();
            for (const auto& msg : messages) {
                messages_json.push_back(msg.to_json());
            }
            body["messages"] = messages_json;
            body["options"] = options.to_json();

            auto client = get_client();
            auto headers = http_config_.to_httplib_headers();
            headers.insert({ "Content-Type", "application/json" });

            std::string body_str = body.dump();
            auto res = client->Post("/api/chat", headers, body_str, "application/json");

            if (!res) {
                throw std::runtime_error("Cannot connect to Ollama server: " + base_url_);
            }

            if (res->status != 200) {
                throw std::runtime_error("HTTP error: " + std::to_string(res->status) + " - " + res->body);
            }

            handle_stream_response(*res, callback);
        }

    } // namespace ollama
}
#endif // OLLAMACPP_HPP
