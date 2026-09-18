# 灵枢 · AI 桌面助手示例

使用 My_lib WindowUI 控件层 + AI::llm 多后端框架的可运行 AI 聊天客户端。

## 构建 / 运行

```bash
cmake --preset x64-release
cmake --build build --config Release --target ling_shu
# 输出：build/bin/<配置>/灵枢/ling_shu.exe
```

## 目录结构

```
examples/灵枢/
├── CMakeLists.txt
├── include/ling_shu/api.h      # 服务接口层（chat/task/claw/skill/kb）
├── src/
│   ├── main.cpp                # 入口
│   ├── app.h/.cpp              # 窗口、导航、视图路由、布局
│   ├── views.h/.cpp            # 五视图 + 通用聊天区（chat_area）
│   ├── theme.h                 # 「灵枢 Light」米色主题
│   ├── llm_chat_service.h/.cpp # AI 后端服务（接入 AI::llm）
│   ├── chat_storage.h/.cpp     # 对话持久化（JSON）
│   └── model_selector.h/.cpp   # 模型选择器（下拉列表 + API 配置弹窗）
└── res/
    └── llm_config.json         # 默认 API 配置模板
```

## 功能

### AI 后端

- 接入 `AI::llm` 多后端框架：OpenAI / Anthropic / MiMo / LMStudio
- **惰性构建后端**：启动时仅加载 `api.config`（URL + Key），不创建 client；首次发送消息（或拉取模型列表）时才构建
- 动态切换模型不立即重建：仅当发送消息且当前模型与上次构建模型不一致时才重建后端（`ensure_client()`）
- 运行时通过弹窗切换 API 配置仅更新配置，下次发送消息时按新配置重建
- 对话服务始终使用真实 `llm_chat_service`（不再回退 stub），无 API 配置时服务仍正常启动

### 模型选择器

- 输入框右侧模型按钮 → 向上弹出滚动列表（最多 8 条）
- 列表使用 UI 库 `scroll_list` 控件：滚动条 + 点击选择 + scissor 裁剪超长模型名
- 滚轮经 `window_manager` 全局事件监听接管（下拉展开 + 鼠标在列表区域 → 手动滚动并拦截），不依赖 scene 控件遍历命中
- "连接新 API" 按钮固定在面板底部独立区域，不随列表滚动
- 模型列表缓存（`models_cached`）：展开时仅首次拉取；`refresh_models` / 连接新 API 成功写入缓存，配置变更后 `invalidate_models()` 失效，避免每次展开卡顿
- 列表项注册进 scene（`add_control_model<button>`），正常渲染并响应事件
- 点击 "连接新 API" → 弹窗填写 API 地址 + Key → 自动调用 `/v1/models` 拉取模型列表
- API 配置保存到 `api.config`，重启后自动加载

### 异步发送

- `app::initialize` 显式初始化 `runtime::get_pool()`（线程池）与 `network::init()`（网络子系统）——线程池未初始化时 `declarative::async::post` 会同步降级阻塞 UI
- 点击发送后消息经 `ui::declarative::async::post` 提交到后台线程池执行 `send_message`，不阻塞 UI 主循环
- 完成后经 `post_to_ui` 回投 UI 线程：有回复 → 追加气泡；无回复 → 显示提示条；两种情况都结束"思考中"状态
- `send_message` / `list_models` 内部捕获网络异常转为错误回复（防止异常穿透 UI 回调导致闪退）；`send_mutex_` 串行化并发发送；推理失败以 `print(MES::_err)` 打印具体错误

### 思考开关与流式输出

- 对话视图输入框上方工具栏新增「思考」切换按钮（高亮 = 启用；任务 / Claw 视图不显示该开关）
- 启用后 `send_message_stream` 按 `reasoning_budget > 0` 开启思考链（OpenAI → `reasoning_effort` 等按后端映射），经 AI 库 `chat_stream`（SSE）流式返回
- 按 `delta.reasoning_content` / `delta.content` 区分思考过程与真实回复：思考行灰色小字、正文行正常样式
- 气泡流式更新机制（`begin/update/end/cancel_stream_bubble`）：对话视图发送路径改为流式 + 约 10fps 限频回投 UI 刷新，发送失败/中断走 `cancel_stream_bubble`
- **思考折叠（2026-09-18）**：流式气泡思考区新增可点击折叠头按钮（"思考过程 · 点击折叠" / "已折叠（点击展开）"）；新气泡折叠态跟随上一气泡；折叠时仅显示思考内容最后 4 行（流式期间动态摘取最新 4 条），展开恢复全文
- **仅真实回复落盘 / 进历史**：`chat_history.json` 与对话记录文件不包含思考过程内容

### 消息气泡

- 长消息自动换行：UI 库 label 的 `word_wrap` 尚无渲染实现，灵枢层按 UTF-8 字形宽度（ASCII≈7px、CJK≈font_size+2px）预折行为多行 label
- 气泡高度随正文行数自动扩大，不截断内容

### 消息区滚动（2026-09-18）

- 气泡布局支持 `msg_scroll_` 偏移滚动：内容超出消息区后可整体上下滚动
- 气泡控件经 UI 库 `control::model` 的裁剪矩形（`set_clip_rect`）限制在消息区内，不再越界覆盖输入框
- 滚轮经 `scene.on_wheel` 兜底回调路由到当前视图 `chat_area`（对话/任务/Claw 通用）——控件层无人消费滚轮事件时由宿主接管
- 新消息 / 流式更新自动钉底（保持最新内容可见）

### 对话持久化

- 文件路径以 `file::get_executable_path()`（`include/file/path.hpp`）定位 exe 所在目录，与启动时的工作目录无关
- 会话列表和消息历史保存到 `<exe 目录>/res/chat_history.json`
- 每条消息追加写入 `<exe 目录>/res/message/chat/YYYYMMDD_HHMMSS.txt`（按会话分文件）
- 启动时自动加载历史，LLM 消息上下文同步重建

### 快捷键

- **Ctrl+V**：粘贴剪贴板内容（所有 text_input 控件）
- **Enter**：输入框提交消息
- **Tab**：控件焦点切换

### 输入法

- 中文输入法支持（IME 候选窗跟随输入框位置）
- `SDL_StartTextInput()` + `SDL_SetTextInputRect()` 启用

## API 接口层

UI 层**只**通过 `ling_shu::services`（chat/task/claw/skill/kb 五个纯虚接口）取数。
Chat 接口由 `llm_chat_service` 实现，其余视图仍为 stub。

### chat_service 接口

| 方法 | 说明 |
|------|------|
| `list_sessions()` | 会话列表（从持久化加载） |
| `send_message()` | 发送消息 → 调用 AI 后端 → 保存到持久化 + 文件 |
| `send_message_stream()` | 流式发送消息（SSE）→ 经 `stream_callbacks`（`on_reasoning`/`on_content` 增量回调）区分思考过程与真实回复；默认返回 `nullopt`，由实现按需覆写 |
| `create_session()` | 新建会话 |
| `list_models()` | 获取可用模型列表 |
| `set_model()` | 切换当前模型 |
| `set_api_config()` | 运行时切换 API 配置 |
| `current_backend()` | 当前后端名称 |

## 配置

### llm_config.json（库级配置）

```json
{
    "default_backend": "openai",
    "default_model": "gpt-4o",
    "backends": {
        "openai": { "api_key": "", "base_url": "https://api.openai.com/v1" },
        "anthropic": { "api_key": "", "default_model": "claude-sonnet-4-20250514" },
        "mimo": { "api_key": "", "base_url": "", "default_model": "" },
        "lmstudio": { "base_url": "http://localhost:1234/v1", "default_model": "" }
    }
}
```

### api.config（运行时配置，自动生成）

```
http://localhost:1234/v1
your-api-key-here
```

## 已知库级修复

- `llm_http_client` 新增 `set_default_header()` 方法（修复所有后端缺失 Authorization 头）
- `sdl2_event_converter` 补上 `convert_sdl_modifiers()`（修复 Ctrl/Shift/Alt 修饰键丢失）
- `text_input` 新增 Ctrl+V 粘贴支持
- `label` 背景色使用 `alpha=1` 避免 `apply_theme_defaults()` 覆盖透明色
- `scene` 鼠标按下时释放非命中控件焦点（修复 text_input 失焦高亮不退出）
- `window_manager::create_window` 创建窗口前设置 `SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1")`（修复 Windows 下 SDL2 窗口中文输入法候选窗不显示）

## 里程碑

- [x] AI 后端服务接入（OpenAI/Anthropic/MiMo/LMStudio）
- [x] 模型选择器 + API 配置弹窗
- [x] 对话持久化（JSON + 文件）
- [x] 中文输入 + Ctrl+V 粘贴
- [x] 思考开关 + 流式输出（SSE，区分思考过程与真实回复，仅回复落盘）
- [x] 思考折叠（折叠头按钮，折叠态跟随上一气泡，折叠仅显示最后 4 行）
- [x] 消息区滚动（气泡布局偏移 + model 裁剪矩形 + scene.on_wheel 兜底，新消息自动钉底）
- [ ] 完善 declarative 层（重构迁移路径）
- [ ] 技能卡片 / 知识条目数据接入
