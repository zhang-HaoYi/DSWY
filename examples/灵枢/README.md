# 灵枢 · AI 桌面助手示例

使用 My_lib WindowUI 控件层复刻 `code.html` 设计稿的聊天类桌面应用骨架。
软件名称以「灵枢」为准（设计稿中 MiMo Studio 为误写）。

## 构建 / 运行

```bash
cmake --build build --target example_ling_shu --config Release
# 输出：build/bin/<配置>/灵枢/example_ling_shu.exe（res/ 与 MSVC 运行时自动复制）
```

## 目录结构

```
examples/灵枢/
├── CMakeLists.txt          # 输出目录 bin/<配置>/灵枢/，POST_BUILD 复制 res/ 与运行时
├── copy_msvc_runtime.cmake # MSVC 运行时 DLL 复制（同 大庚剑阵）
├── include/ling_shu/api.h  # ★ API 接口层（UI 与业务/推理的唯一边界）
├── src/
│   ├── main.cpp            # 入口
│   ├── app.h/.cpp          # 窗口（自绘标题栏）、导航、视图路由、布局
│   ├── views.h/.cpp        # 五视图组装 + 通用聊天区（chat_area）
│   └── theme.h             # 「灵枢 Light」米色主题（注册为全局主题）
├── res/                    # 示例资源（复制到输出目录）
└── tools/screenshot.ps1    # 窗口截屏诊断脚本
```

## 五视图

| 视图 | 内容 | 交互 |
|---|---|---|
| 对话 | 会话侧栏（搜索/新建/列表）+ 聊天区 | Tab 切换、hover、发送回显 |
| 任务 | 任务树 + 任务聊天区 + 工作区（变更/上下文/任务三页） | 树选中/展开、工作区 Tab |
| Claw | 状态栏 + 全宽聊天区 | 提交反馈 |
| 技能 | 筛选行 + 卡片网格（空态） | 筛选高亮 |
| 知识库 | 分类导航 + 条目列表（空态） | 分类切换、添加入口 |

## API 接口层与 AI 接入点

UI 层**只**通过 `ling_shu::services`（chat/task/claw/skill/kb 五个纯虚接口）取数，
当前由 `stub` 占位实现返回空值（空列表 → 空态展示）。

- 标注 `// 【AI 接入点】` 的方法为后续接入 AI 推理的位置：
  `chat_service::send_message / create_session`、`task_service::send_message`、
  `claw_service::submit`、`kb_service::add_entry`
- **接入方式**：实现接口的新类，替换 `stub::assemble_services()` 返回值即可，UI 层零改动

## 已知库级修复

- `include/UI/Window/scene.h`：鼠标按下时释放非命中控件焦点
  （此前仅 TAB 导航会失焦，text_input 点击后高亮不退出）
- 经验教训：`color::transparent()` 作按钮底色会被库回退为主题强调色（空闲"黄色高亮"），
  应使用具体米色；`scene::on_enter()` 必须调用，否则 render/handle_event 不工作（窗口空白）

## 里程碑（规划）

- [ ] **完善 declarative 层**（与本项目解耦的前提任务）：`ui_node` 当前仅
  label/button/container/panel/text_input 五种节点且未经验证，需补齐控件覆盖与测试后
  才可作为灵枢的重构迁移路径
- [ ] 消息气泡滚动（scroll_view 接入）
- [ ] 接入 AI 推理服务（替换 stub）
- [ ] 技能卡片 / 知识条目数据接入
