# 灵枢 Chat 后端服务 + 前端动画 + 模型选择器 + Bug 修复

## [S1] 问题

灵枢 Chat 视图当前存在：
- 聊天后端全部由 stub 占位，发送消息返回空值
- 无模型选择能力，无法切换/配置后端模型
- 消息气泡无入场动画，无思考状态反馈
- 中文输入不工作（`SDL_StartTextInput()` 未调用）
- 气泡文字显示异常（白条）

## [S2] 范围

仅聚焦 **Chat 视图**。任务/Claw/技能/知识库视图暂不动。

## [S3] 后端服务

### 实现类 `llm_chat_service`

实现 `ling_shu::chat_service` 接口，内部持有 `AI::llm::llm_client`。

**支持的后端预设**：
- OpenAI（GPT-4o / GPT-4 等）
- Anthropic（Claude 系列）
- MiMo（MiMo 模型）
- LMStudio（本地模型）
- 自定义 OpenAI 兼容 API（用户可配置 base_url）

**会话管理**（内存态）：
- `std::vector<chat_session_info>` 会话列表
- `std::unordered_map<uint64_t, std::vector<AI::llm::llm_message>>` 消息历史
- 会话 ID 递增分配

**核心流程** `send_message(session_id, content)`：
1. 查找/创建会话的消息历史
2. 追加 `llm_message::user(content)`
3. 调用 `client->chat(messages, options)`（同步，非流式）
4. 解析 `llm_response.content` → 构建 `chat_message_info`
5. 追加 `llm_message::assistant(content)` 到历史
6. 返回给 UI

**模型列表**：新增 `list_models()` 方法，调用 `client->extended_call("list_models", {})` 或 `client->list_models()` 获取可用模型。

### 配置

`res/llm_config.json`（复用项目已有机制）：
```json
{
  "default_backend": "openai",
  "default_model": "gpt-4o",
  "backends": {
    "openai": { "api_key": "...", "base_url": "", "default_model": "gpt-4o" },
    "anthropic": { "api_key": "...", "default_model": "claude-sonnet-4-20250514" },
    "mimo": { "api_key": "...", "base_url": "...", "default_model": "..." },
    "lmstudio": { "base_url": "http://localhost:1234/v1", "default_model": "..." }
  }
}
```

### 接口变更

`api.h` 新增：
```cpp
class chat_service {
public:
    // ... 现有接口不变 ...
    
    // 新增：获取可用模型列表
    virtual std::vector<std::string> list_models() = 0;
    
    // 新增：获取当前后端名称（用于模型选择器显示）
    virtual std::string current_backend() = 0;
};
```

## [S4] 模型选择器下拉菜单

### 交互

输入框右下角模型按钮 → 点击弹出下拉列表：
1. 顶部显示当前模型名（来自 `default_model`）
2. 列表项：从 API `/v1/models` 接口获取的模型
3. 底部分隔线 + "添加模型" 选项
4. 选择模型后更新 `llm_options.model`，按钮文案刷新

### 实现

- 使用 `popup` 控件（WindowUI 已有 `popup`）实现下拉
- 模型列表数据来自 `chat_service::list_models()`
- 选择后调用新的 `chat_service::set_model(model_name)` 更新当前模型

## [S5] 添加模型弹窗

### 交互

点击"添加模型" → 弹出居中 popup 窗口：

| 字段 | 类型 | 说明 |
|------|------|------|
| 后端选择 | 下拉 | OpenAI / Anthropic / MiMo / LMStudio / 自定义 |
| API 地址 | 文本输入 | base_url（自定义后端必填，预设后端有默认值） |
| API Key | 密码输入 | api_key |
| 模型名称 | 文本输入 | default_model |
| Temperature | 滑块 | 0.0 ~ 2.0，默认 0.7 |
| Max Tokens | 数字输入 | 默认 4096 |
| 确认/取消 | 按钮 | 保存到 llm_config.json |

### 实现

- `popup` 控件承载表单
- 保存时更新 `llm_config.json` + 重建 `llm_client`
- 后端选择切换时，自动填充对应预设的默认 base_url

## [S6] 前端动画

### 消息气泡入场

- 新消息从下方滑入 + 透明度渐变（`ease_out`，0.25s）
- 利用 `ui::animation::tween` 的 `create_point` + `create_float`（alpha）

### 思考中指示器

- 发送后在消息区底部显示"灵枢正在思考..."标签
- 标签 alpha 在 0.3~1.0 之间 ping-pong 循环（`tween::set_ping_pong(true)`）
- 收到回复后停止动画、隐藏标签

### 发送按钮反馈

- 点击后短暂缩放 1.0 → 0.9 → 1.0（`ease_out`，0.15s）

## [S7] Bug 修复

### 中文输入

- 在 `app::initialize()` 窗口创建后调用 `SDL_StartTextInput()`
- 验证：输入法候选窗口正常弹出，中文字符可输入

### 气泡白条

- `append_message()` 中所有 label 创建后显式调用 `set_background_color(color::transparent())`
- 确保 `label_style::bg_color` 不被主题默认值覆盖

## [S10] 对话持久化

### 存储格式

JSON 文件 `res/chat_history.json`：

```json
{
  "sessions": [
    {
      "id": 1,
      "title": "新对话",
      "subtitle": "",
      "time_label": "刚刚",
      "group_label": "今天",
      "messages": [
        { "from_user": true, "sender": "你", "content": "你好", "time_label": "刚刚" },
        { "from_user": false, "sender": "灵枢", "content": "你好！有什么可以帮你的？", "time_label": "刚刚" }
      ]
    }
  ]
}
```

### 行为

- 启动时 `chat_storage::load()` 加载全部会话和消息到内存
- `send_message()` 每次调用后自动 `save()`（全量写入）
- `create_session()` 后自动 `save()`
- 会话列表按时间倒序排列（最新在前）
- 消息从 `llm_message` 格式 ↔ `chat_message_info` 格式双向转换

## [S11] 文件变更清单

| 文件 | 变更类型 | 说明 |
|------|----------|------|
| `include/ling_shu/api.h` | 修改 | chat_service 新增 `list_models()` / `set_model()` / `current_backend()` |
| `src/llm_chat_service.h` | 新增 | `llm_chat_service` 类声明 |
| `src/llm_chat_service.cpp` | 新增 | 实现 chat_service 接口 |
| `src/chat_storage.h` | 新增 | 对话持久化层声明 |
| `src/chat_storage.cpp` | 新增 | JSON 读写实现 |
| `src/model_selector.h` | 新增 | 模型选择器下拉菜单控件 |
| `src/model_selector.cpp` | 新增 | 下拉菜单 + 添加模型弹窗 |
| `src/views.h` | 修改 | chat_area 增加模型选择器、思考指示器 |
| `src/views.cpp` | 修改 | 气泡动画、模型选择器集成、思考指示器 |
| `src/app.cpp` | 修改 | 替换 stub、调用 SDL_StartTextInput |
| `CMakeLists.txt` | 修改 | 链接 AI client 库 |
| `res/llm_config.json` | 新增 | 默认配置模板 |
| `res/chat_history.json` | 运行时生成 | 对话历史数据 |

## [S12] 验收标准

1. `cmake --build build --target example_ling_shu --config Release` 编译通过
2. 运行后：中文可输入、气泡正常显示文字
3. 发送消息 → AI 返回回复（需配置有效 API key）
4. 模型选择器下拉可切换模型
5. 添加模型弹窗可保存配置
6. 消息气泡有入场动画
7. 发送后有思考中指示器
8. 关闭重启后，历史对话列表和消息内容完整恢复
9. 新建会话后，会话出现在左侧列表顶部
