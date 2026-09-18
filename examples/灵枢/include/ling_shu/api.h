#pragma once
// ============================================================================
// @file api.h
// @brief 灵枢 · API 接口层
// ----------------------------------------------------------------------------
// UI 层与业务/推理层之间的唯一边界：所有数据入口集中于此。
// 规则：
//   1. UI 层只允许通过本头文件声明的服务接口取数与提交动作，禁止直接造数据；
//   2. 标注【AI 接入点】的方法为后续接入 AI 推理 / 网络回制的位置，
//      当前由 stub 占位实现返回空值，接入时整体替换 stub 即可，UI 层无需改动；
//   3. 接口命名遵循 snake_case，数据结构字段与设计稿（code.html）语义一一对应。
// ============================================================================

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ling_shu {

// ============================================================================
// 一、数据结构
// ============================================================================

// 对话侧栏会话条目
struct chat_session_info {
    std::uint64_t id = 0;        // 会话唯一标识
    std::string   title;         // 标题
    std::string   subtitle;      // 副标题（最近一句摘要）
    std::string   time_label;    // 展示用时间（"14:32" / "昨天" / "3天前"）
    std::string   group_label;   // 分组（"今天" / "昨天" / "更早"）
};

// 聊天消息（对话 / 任务 / Claw 共用）
struct chat_message_info {
    bool        from_user = false; // true=用户消息，false=助手消息
    std::string sender;            // 发送者名（"你" / "灵枢" / "Claw"）
    std::string content;           // 正文
    std::string time_label;        // 展示用时间
};

// 流式回调集合：各回调在后台流式线程被调用（非 UI 线程），
// UI 侧需自行回投 UI 线程后再更新控件
struct stream_callbacks {
    // 思考过程增量（delta_reasoning_content 累积）
    std::function<void(const std::string&)> on_reasoning;
    // 真实回复正文增量（delta_content 累积）
    std::function<void(const std::string&)> on_content;
};

// 任务文件变更条目（工作区·变更页）
struct task_file_change_info {
    char        type = 'M';   // 'M'=修改 'A'=新增 'D'=删除
    std::string file;         // 文件名
    std::string time_label;   // "刚刚" / "2分钟前"
};

// 上下文用量条目（工作区·上下文页）
struct context_stat_info {
    std::string label;        // "输入 Tokens" 等
    std::string value;        // "12,480 / 32,768"
    float       ratio = 0.f;  // 进度条占比 0~1
};

// 任务清单条目（工作区·任务页）
struct task_check_item_info {
    std::string title;        // 条目标题
    std::string desc;         // 描述
    std::string priority;     // "高" / "中" / "低"
    bool        done = false; // 是否完成
};

// 任务树节点
struct task_tree_node_info {
    std::string text;             // 显示文本（文件夹路径 / 任务名）
    int         id = 0;           // 节点 id
    int         parent_id = -1;   // 父节点 id（-1 为根/文件夹）
    bool        is_task = false;  // true=任务节点，false=文件夹节点
};

// 技能市场卡片
struct skill_info {
    std::string  icon;        // 图标字符（占位，接入图标资源后替换）
    std::string  title;       // 技能名
    std::string  desc;        // 一句话描述
    std::string  meta;        // "v2.4 · 已使用 1.2k 次"
    std::string  tag;         // 分类标签
    std::uint32_t icon_bg = 0; // 图标底色（ARGB hex）
    std::uint32_t icon_fg = 0; // 图标前景色
};

// 知识库分类
struct kb_category_info {
    std::string name;   // "全部" / "项目" / ...
    int         count = 0; // 条目数
};

// 知识库条目
struct kb_entry_info {
    std::string title;       // 标题
    std::string summary;     // 摘要
    std::string time_label;  // 展示用时间
};

// ============================================================================
// 二、服务接口（UI 层依赖的唯一抽象）
// ============================================================================

// ---- 对话服务 ----
class chat_service {
public:
    virtual ~chat_service() = default;

    // 会话列表（UI 按 group_label 分组渲染；空列表 → 空态展示）
    virtual std::vector<chat_session_info> list_sessions() = 0;

    // 当前默认模型名（输入区模型选择器展示）
    virtual std::string default_model() = 0;

    // 【AI 接入点】发送用户消息并取得助手回复；
    // stub 阶段返回 nullopt（UI 回显用户消息并提示未接入推理服务）
    virtual std::optional<chat_message_info> send_message(std::uint64_t session_id,
                                                          const std::string& content) = 0;

    // 流式发送：思考/正文增量经 cbs 分发（后台线程调用），返回值语义同
    // send_message。默认实现返回 nullopt（stub 未接入）
    virtual std::optional<chat_message_info> send_message_stream(
        std::uint64_t session_id, const std::string& content, bool enable_thinking,
        const stream_callbacks& cbs)
    {
        (void)session_id; (void)content; (void)enable_thinking; (void)cbs;
        return std::nullopt;
    }

    // 【AI 接入点】新建会话（当前 stub 仅生成空会话骨架）
    virtual chat_session_info create_session() = 0;

    // 【AI 接入点】获取当前后端可用模型列表
    virtual std::vector<std::string> list_models() = 0;

    // 【AI 接入点】切换当前使用的模型
    virtual void set_model(const std::string& model_name) = 0;

    // 【AI 接入点】获取当前后端名称（如 "openai" / "anthropic" / "stub"）
    virtual std::string current_backend() = 0;

    // 【AI 接入点】动态切换 API 配置（用户在弹窗配置后调用）
    // 返回 true 表示新配置已生效
    virtual bool set_api_config(const std::string& base_url, const std::string& api_key) {
        (void)base_url; (void)api_key; return false;
    }
};

// ---- 任务服务 ----
class task_service {
public:
    virtual ~task_service() = default;

    // 任务树（文件夹 + 任务两级，可扩展）
    virtual std::vector<task_tree_node_info> list_task_tree() = 0;

    // 任务消息流（右侧聊天区渲染；空 → 空态）
    virtual std::vector<chat_message_info> list_messages(std::uint64_t task_id) = 0;

    // 工作区·变更页数据
    virtual std::vector<task_file_change_info> list_file_changes(std::uint64_t task_id) = 0;

    // 工作区·上下文页：用量统计
    virtual std::vector<context_stat_info> context_stats(std::uint64_t task_id) = 0;

    // 工作区·上下文页：已加载 / 已引用文件名
    virtual std::vector<std::string> loaded_context_files(std::uint64_t task_id) = 0;
    virtual std::vector<std::string> referenced_files(std::uint64_t task_id) = 0;

    // 工作区·任务页：任务清单
    virtual std::vector<task_check_item_info> list_checklist(std::uint64_t task_id) = 0;

    // 【AI 接入点】任务需求描述提交；stub 返回 nullopt
    virtual std::optional<chat_message_info> send_message(std::uint64_t task_id,
                                                          const std::string& content) = 0;
};

// ---- Claw 自主智能体服务 ----
class claw_service {
public:
    virtual ~claw_service() = default;

    // 状态栏文本（"就绪 · 自主模式"）
    virtual std::string status_text() = 0;

    // 【AI 接入点】提交自主任务（多步执行），stub 返回 nullopt
    virtual std::optional<chat_message_info> submit(const std::string& content) = 0;
};

// ---- 技能服务 ----
class skill_service {
public:
    virtual ~skill_service() = default;

    // 筛选分类（首个约定为"全部"）
    virtual std::vector<std::string> categories() = 0;

    // 技能卡片列表（category 传空或"全部"返回全部）
    virtual std::vector<skill_info> list_skills(const std::string& category) = 0;
};

// ---- 知识库服务 ----
class kb_service {
public:
    virtual ~kb_service() = default;

    // 分类导航（含条目数）
    virtual std::vector<kb_category_info> categories() = 0;

    // 知识条目列表
    virtual std::vector<kb_entry_info> list_entries(const std::string& category) = 0;

    // 【AI 接入点】知识入库（分块 / 向量化 / 索引），stub 返回 false
    virtual bool add_entry(const std::string& title, const std::string& content) = 0;
};

// ============================================================================
// 三、服务集合（一次注入 UI）
// ============================================================================

struct services {
    std::shared_ptr<chat_service> chat;
    std::shared_ptr<task_service> task;
    std::shared_ptr<claw_service> claw;
    std::shared_ptr<skill_service> skill;
    std::shared_ptr<kb_service>   kb;
};

// ============================================================================
// 四、stub 占位实现（全部返回空 / 否定值）
// 接入 AI 或真实后端时：实现上述接口的新类，替换 assemble_services 即可。
// ============================================================================

namespace stub {

class chat_service_stub final : public chat_service {
public:
    std::vector<chat_session_info> list_sessions() override { return {}; } // 空列表占位
    std::string default_model() override { return "灵枢-7B"; }
    // 【AI 接入点】待接入推理服务
    std::optional<chat_message_info> send_message(std::uint64_t, const std::string&) override {
        return std::nullopt;
    }
    chat_session_info create_session() override {
        chat_session_info s;
        s.id = next_id_++;
        s.title = "新对话";
        return s;
    }
    std::vector<std::string> list_models() override { return {}; } // stub 无可用模型
    void set_model(const std::string&) override {}                 // stub 不切换模型
    std::string current_backend() override { return "stub"; }      // 返回后端名
private:
    std::uint64_t next_id_ = 1;
};

class task_service_stub final : public task_service {
public:
    std::vector<task_tree_node_info> list_task_tree() override { return {}; }
    std::vector<chat_message_info> list_messages(std::uint64_t) override { return {}; }
    std::vector<task_file_change_info> list_file_changes(std::uint64_t) override { return {}; }
    std::vector<context_stat_info> context_stats(std::uint64_t) override { return {}; }
    std::vector<std::string> loaded_context_files(std::uint64_t) override { return {}; }
    std::vector<std::string> referenced_files(std::uint64_t) override { return {}; }
    std::vector<task_check_item_info> list_checklist(std::uint64_t) override { return {}; }
    // 【AI 接入点】待接入任务执行引擎
    std::optional<chat_message_info> send_message(std::uint64_t, const std::string&) override {
        return std::nullopt;
    }
};

class claw_service_stub final : public claw_service {
public:
    std::string status_text() override { return "就绪 · 自主模式"; }
    // 【AI 接入点】待接入自主智能体运行时
    std::optional<chat_message_info> submit(const std::string&) override { return std::nullopt; }
};

class skill_service_stub final : public skill_service {
public:
    std::vector<std::string> categories() override {
        // 分类骨架固定（UI 筛选按钮），卡片列表为空 → 空态
        return {"全部", "编程开发", "文档写作", "数据分析", "设计创意", "效率工具"};
    }
    std::vector<skill_info> list_skills(const std::string&) override { return {}; }
};

class kb_service_stub final : public kb_service {
public:
    std::vector<kb_category_info> categories() override {
        // 分类骨架固定（侧栏导航），条目数全部为 0 → 空态
        return {{"全部", 0}, {"项目", 0}, {"概念", 0},
                {"经验", 0}, {"用户画像", 0}, {"持久记忆", 0}};
    }
    std::vector<kb_entry_info> list_entries(const std::string&) override { return {}; }
    // 【AI 接入点】待接入向量化 / 索引管线
    bool add_entry(const std::string&, const std::string&) override { return false; }
};

// 组装全套 stub 服务；接入真实后端时替换本函数实现
inline services assemble_services() {
    services s;
    s.chat  = std::make_shared<chat_service_stub>();
    s.task  = std::make_shared<task_service_stub>();
    s.claw  = std::make_shared<claw_service_stub>();
    s.skill = std::make_shared<skill_service_stub>();
    s.kb    = std::make_shared<kb_service_stub>();
    return s;
}

} // namespace stub

} // namespace ling_shu
