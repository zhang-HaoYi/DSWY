// ============================================================================
// @file llm_chat_service.cpp
// @brief 灵枢 · LLM 对话服务 —— 实现
// ============================================================================

#include "llm_chat_service.h"
#include "file/path.hpp"
#include "message/print.hpp"
#include <chrono>
#include <iomanip>
#include <sstream>
#include <fstream>
#include <filesystem>

namespace ling_shu {

using namespace AI::llm;

// ============================================================================
// 工厂
// ============================================================================

std::shared_ptr<llm_chat_service> llm_chat_service::create() {
    return create("");
}

std::shared_ptr<llm_chat_service> llm_chat_service::create(const std::string& backend) {
    try {
        auto svc = std::shared_ptr<llm_chat_service>(new llm_chat_service());
        if (!svc->init(backend)) {
            return nullptr;
        }
        return svc;
    } catch (...) {
        return nullptr;
    }
}

// ============================================================================
// 初始化
// ============================================================================

namespace {

// exe 所在目录（file 模块提供；api.config 与 res/ 均以 exe 目录为基准，
// 避免工作目录不同导致配置读写漂移）
std::filesystem::path exe_dir() {
    return file::get_executable_path().parent_path();
}

} // namespace

bool llm_chat_service::init(const std::string& backend) {
    try {
        config_ = llm_config::load(backend);

        // 如果有持久化的 API 配置，优先使用
        std::string saved_url, saved_key;
        if (load_api_config(saved_url, saved_key)) {
            config_.base_url = saved_url;
            config_.api_key  = saved_key;
        }
        current_model_ = config_.default_model;

        // 惰性构建：此处不创建 client，首次 send_message / list_models 时
        // 由 ensure_client() 按需构建（无 API 配置时也允许服务正常启动）
        // 对话历史同样持久化到 exe 目录 / res
        storage_ = chat_storage((exe_dir() / "res" / "chat_history.json").string());
        storage_.load();

        for (const auto& s : storage_.sessions()) {
            rebuild_llm_history(s.id);
        }
        return true;
    } catch (...) {
        return false;
    }
}

// ============================================================================
// 惰性构建后端（设计约定：仅在发送消息时，且模型与上次构建不一致才重建）
// ============================================================================

bool llm_chat_service::ensure_client() {
    if (client_ && built_model_ == current_model_) {
        return true; // 已构建且模型未变，直接复用
    }
    try {
        config_.default_model = current_model_;
        client_ = create_llm_client(config_);
        built_model_ = current_model_;
        return client_ != nullptr;
    } catch (...) {
        client_ = nullptr;
        built_model_.clear();
        return false;
    }
}

// ============================================================================
// 动态切换 API
// ============================================================================

bool llm_chat_service::reconfigure(const std::string& base_url, const std::string& api_key) {
    try {
        config_.base_url = base_url;
        config_.api_key  = api_key;
        // 不立即重建：置空 built_model_ 强制下次发送消息时按新配置重建
        built_model_.clear();
        save_api_config(base_url, api_key);
        return true;
    } catch (...) {
        return false;
    }
}

// ============================================================================
// API 配置持久化
// ============================================================================

void llm_chat_service::save_api_config(const std::string& url, const std::string& key) {
    try {
        // 保存到 exe 所在目录 / api.config（file 模块提供可执行文件定位）
        auto config_path = exe_dir() / "api.config";

        std::ofstream f(config_path);
        if (f.is_open()) {
            f << url << "\n";
            f << key << "\n";
        }
    } catch (...) {}
}

bool llm_chat_service::load_api_config(std::string& url, std::string& key) {
    try {
        auto config_path = exe_dir() / "api.config";

        if (!std::filesystem::exists(config_path)) return false;

        std::ifstream f(config_path);
        if (!f.is_open()) return false;

        std::getline(f, url);
        std::getline(f, key);
        return !url.empty();
    } catch (...) {
        return false;
    }
}

// ============================================================================
// 对话文件保存
// ============================================================================

void llm_chat_service::save_chat_file(std::uint64_t session_id, const chat_message_info& msg) {
    try {
        // 对话文件按项目约定存放于 exe 目录 / res / message / chat
        auto chat_dir = exe_dir() / "res" / "message" / "chat";
        std::filesystem::create_directories(chat_dir);

        // 首次为该会话创建文件（用时间戳命名）
        auto it = chat_file_paths_.find(session_id);
        if (it == chat_file_paths_.end()) {
            auto now = std::chrono::system_clock::now();
            auto t = std::chrono::system_clock::to_time_t(now);
            std::tm tm_buf{};
#ifdef _WIN32
            localtime_s(&tm_buf, &t);
#else
            localtime_r(&t, &tm_buf);
#endif
            std::ostringstream oss;
            oss << std::put_time(&tm_buf, "%Y%m%d_%H%M%S");
            auto file_path = chat_dir / (oss.str() + ".txt");
            chat_file_paths_[session_id] = file_path.string();
            it = chat_file_paths_.find(session_id);
        }

        // 追加写入
        std::ofstream f(it->second, std::ios::app);
        if (f.is_open()) {
            std::string role = msg.from_user ? "用户" : "灵枢";
            f << "[" << msg.time_label << "] " << role << ": " << msg.content << "\n";
        }
    } catch (...) {}
}

// ============================================================================
// chat_service 接口实现
// ============================================================================

std::vector<chat_session_info> llm_chat_service::list_sessions() {
    return storage_.sessions();
}

std::string llm_chat_service::default_model() {
    return current_model_;
}

std::optional<chat_message_info> llm_chat_service::send_message(
    std::uint64_t session_id, const std::string& content)
{
    // 发送已异步化：后台线程可能并发调用，加锁保护 storage_ / llm_histories_
    std::lock_guard<std::mutex> lock(send_mutex_);

    // 发送时惰性构建后端：client 未构建或模型已切换 → 此处重建
    if (!ensure_client()) {
        return std::nullopt;
    }

    chat_message_info user_msg;
    user_msg.from_user  = true;
    user_msg.sender     = "你";
    user_msg.content    = content;
    user_msg.time_label = make_time_label();
    storage_.save_message(session_id, user_msg);
    save_chat_file(session_id, user_msg);

    auto& history = llm_histories_[session_id];
    history.push_back(llm_message::user(content));

    llm_options opts;
    opts.model = current_model_;

    // 网络请求必须整体捕获异常：llm_http_client 在连接失败/JSON 解析失败时
    // 会抛出 std::runtime_error，若任其穿透 UI 点击回调会导致程序闪退
    llm_response response;
    try {
        response = client_->chat(history, opts);
    } catch (const std::exception& e) {
        response.error = e.what();
    } catch (...) {
        response.error = "未知网络异常";
    }

    if (!response.error.empty()) {
        // 推理失败：打印具体错误信息（_err 级别输出，不写盘）
        print(MES::_err, "LLM 请求失败: {}", response.error);
        chat_message_info err_msg;
        err_msg.from_user  = false;
        err_msg.sender     = "灵枢";
        err_msg.content    = "抱歉，推理服务出错：" + response.error;
        err_msg.time_label = make_time_label();
        storage_.save_message(session_id, err_msg);
        save_chat_file(session_id, err_msg);
        return err_msg;
    }

    chat_message_info reply;
    reply.from_user  = false;
    reply.sender     = "灵枢";
    reply.content    = response.content;
    reply.time_label = make_time_label();
    storage_.save_message(session_id, reply);
    save_chat_file(session_id, reply);

    history.push_back(llm_message::assistant(response.content));

    for (auto& s : storage_.sessions_mutable()) {
        if (s.id == session_id) {
            std::string preview = content;
            if (preview.size() > 30) preview = preview.substr(0, 30) + "...";
            s.subtitle   = preview;
            s.time_label = make_time_label();
            s.group_label = "今天";
            break;
        }
    }
    storage_.save();

    return reply;
}

std::optional<chat_message_info> llm_chat_service::send_message_stream(
    std::uint64_t session_id, const std::string& content,
    bool enable_thinking, const stream_callbacks& cbs)
{
    // 与 send_message 相同：后台线程可能并发，加锁保护共享状态。
    // 锁覆盖整个流式过程 —— 单用户串行发送，无死锁风险
    std::lock_guard<std::mutex> lock(send_mutex_);

    if (!ensure_client()) {
        return std::nullopt;
    }

    // 保存用户消息 + 追加 LLM 历史（与非流式路径一致）
    chat_message_info user_msg;
    user_msg.from_user  = true;
    user_msg.sender     = "你";
    user_msg.content    = content;
    user_msg.time_label = make_time_label();
    storage_.save_message(session_id, user_msg);
    save_chat_file(session_id, user_msg);

    auto& history = llm_histories_[session_id];
    history.push_back(llm_message::user(content));

    llm_options opts;
    opts.model  = current_model_;
    opts.stream = true;
    if (enable_thinking) {
        // 思考开关打开：reasoning_budget>0 是各后端统一的"开启思考"信号
        //（OpenAI→reasoning_effort、Anthropic→budget_tokens、MiMo→reasoning.budget）
        opts.reasoning_budget  = 4096;
        opts.include_reasoning = true;
    }

    // 流式累积：reasoning 为思考过程，answer 为真实回复，二者由
    // llm_sse_parser 按 delta.reasoning_content / delta.content 区分
    std::string reasoning, answer;
    try {
        client_->chat_stream(history,
            [&](const llm_stream_chunk& chunk) -> bool {
                if (!chunk.error.empty()) return false; // 流中途出错 → 中断
                if (!chunk.delta_reasoning_content.empty()) {
                    reasoning += chunk.delta_reasoning_content;
                    if (cbs.on_reasoning) cbs.on_reasoning(chunk.delta_reasoning_content);
                }
                if (!chunk.delta_content.empty()) {
                    answer += chunk.delta_content;
                    if (cbs.on_content) cbs.on_content(chunk.delta_content);
                }
                return !chunk.done;
            }, opts);
    } catch (const std::exception& e) {
        reasoning.clear();
        answer.clear();
        // 错误分支：返回错误消息气泡（同非流式路径）
        print(MES::_err, "LLM 流式请求失败: {}", e.what());
        chat_message_info err_msg;
        err_msg.from_user  = false;
        err_msg.sender     = "灵枢";
        err_msg.content    = "抱歉，推理服务出错：" + std::string(e.what());
        err_msg.time_label = make_time_label();
        storage_.save_message(session_id, err_msg);
        save_chat_file(session_id, err_msg);
        return err_msg;
    } catch (...) {
        print(MES::_err, "LLM 流式请求失败: 未知网络异常");
        chat_message_info err_msg;
        err_msg.from_user  = false;
        err_msg.sender     = "灵枢";
        err_msg.content    = "抱歉，推理服务出错：未知网络异常";
        err_msg.time_label = make_time_label();
        storage_.save_message(session_id, err_msg);
        save_chat_file(session_id, err_msg);
        return err_msg;
    }

    if (answer.empty() && reasoning.empty()) {
        // 服务端未返回任何内容（如流被中断）→ 视为失败
        chat_message_info err_msg;
        err_msg.from_user  = false;
        err_msg.sender     = "灵枢";
        err_msg.content    = "抱歉，推理服务未返回内容";
        err_msg.time_label = make_time_label();
        storage_.save_message(session_id, err_msg);
        save_chat_file(session_id, err_msg);
        return err_msg;
    }

    // 只把真实回复作为助手消息落盘（思考过程不进历史/存档）
    chat_message_info reply;
    reply.from_user  = false;
    reply.sender     = "灵枢";
    reply.content    = answer;
    reply.time_label = make_time_label();
    storage_.save_message(session_id, reply);
    save_chat_file(session_id, reply);

    history.push_back(llm_message::assistant(answer));

    for (auto& s : storage_.sessions_mutable()) {
        if (s.id == session_id) {
            std::string preview = content;
            if (preview.size() > 30) preview = preview.substr(0, 30) + "...";
            s.subtitle   = preview;
            s.time_label = make_time_label();
            s.group_label = "今天";
            break;
        }
    }
    storage_.save();

    return reply;
}

chat_session_info llm_chat_service::create_session() {
    chat_session_info session;
    session.id          = storage_.next_session_id();
    session.title       = "新对话";
    session.subtitle    = "";
    session.time_label  = make_time_label();
    session.group_label = "今天";

    storage_.save_session(session);

    auto& history = llm_histories_[session.id];
    history.push_back(llm_message::system(
        "你是灵枢，一个智能 AI 桌面助手。请用中文回答用户问题，语气亲切自然。"));

    return session;
}

std::vector<std::string> llm_chat_service::list_models() {
    // 同样捕获异常：模型列表在 UI 点击下拉时拉取，异常会导致闪退
    try {
        if (!ensure_client()) return {};
        auto model_infos = client_->list_models();
        std::vector<std::string> result;
        for (const auto& m : model_infos) {
            result.push_back(m.id);
        }
        return result;
    } catch (...) {
        return {};
    }
}

void llm_chat_service::set_model(const std::string& model_name) {
    // 仅记录期望模型；实际重建发生在下次 send_message（ensure_client）
    current_model_ = model_name;
}

std::string llm_chat_service::current_backend() {
    if (!client_) return "未配置";
    return client_->name();
}

bool llm_chat_service::set_api_config(const std::string& base_url, const std::string& api_key) {
    return reconfigure(base_url, api_key);
}

// ============================================================================
// 私有辅助
// ============================================================================

void llm_chat_service::rebuild_llm_history(std::uint64_t session_id) {
    auto& history = llm_histories_[session_id];
    history.clear();
    history.push_back(llm_message::system(
        "你是灵枢，一个智能 AI 桌面助手。请用中文回答用户问题，语气亲切自然。"));

    const auto& msgs = storage_.messages(session_id);
    for (const auto& m : msgs) {
        if (m.from_user) {
            history.push_back(llm_message::user(m.content));
        } else if (m.content.find("推理服务出错") == std::string::npos) {
            history.push_back(llm_message::assistant(m.content));
        }
    }
}

std::string llm_chat_service::make_time_label() {
    auto now  = std::chrono::system_clock::now();
    auto t    = std::chrono::system_clock::to_time_t(now);
    std::tm tm_buf{};
#ifdef _WIN32
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif
    std::ostringstream oss;
    oss << std::put_time(&tm_buf, "%H:%M");
    return oss.str();
}

} // namespace ling_shu
