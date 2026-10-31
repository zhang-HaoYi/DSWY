# 示例程序构建配置
# 仅保留真正的示例程序，测试程序已统一迁移到 tests/ 目录

# docker-helper — Docker 容器管理平台（前端+后端架构）
add_subdirectory(docker-helper)

# ai_cli — 统一 AI 命令行工具（前端+后端架构，Phase 1 模拟数据）
add_subdirectory(ai_cli)

# my-cloud 私有云系统（客户端/服务器示例，测试已迁出）
add_subdirectory(my-cloud)

# 大庚剑阵 —— WindowUI(SDL2) 复刻 three.js 飞剑粒子群动画
add_subdirectory(大庚剑阵)

# 灵枢 —— AI 桌面助手示例（WindowUI 控件层复刻 code.html，stub API 留 AI 接入点）
add_subdirectory(灵枢)

# yolov8_train —— YOLOv8 交互式训练配置和启动程序
add_subdirectory(yolov8_demo)

# 脚本管理器 —— AI::tool 多格式工具统一前端（三区终端客户端 / --server MCP stdio 服务）
add_subdirectory(脚本管理器)
add_subdirectory(云杼)

# 智能体陪伴 —— AI::agent 自流转轮转引擎控制台 demo（llm_config + config 预设 → agent_loop → stdin 插话）
add_subdirectory(智能体陪伴)
