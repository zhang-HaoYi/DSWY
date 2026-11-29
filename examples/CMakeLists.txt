# 示例程序构建配置
# 仅保留真正的示例程序，测试程序已统一迁移到 tests/ 目录

# ------------------------------------------------------------------------------
# T3 Vulkan 符号面补链（目录级，覆盖 examples/ 全部子目录目标）
# ------------------------------------------------------------------------------
# 全局存在性宏 MYLIB_RHI_HAS_VULKAN 下，凡触达 force_register_all() /
# backend_registry::instance() / context_factory::create 的 TU 都会引用
# rhi::vulkan::register_backend（实现随 mylib_rhi_vulkan、最终 exe 解析）
# ⇒ 该 exe 须链接本构建全部已构建后端，否则 LNK2001。
# 此处目录级 link_libraries 一次性覆盖全部示例目标（等价于逐目标补链，
# 静态库未触达符号不拉入 obj；各示例既有的 WHOLE_ARCHIVE dx12/opengl 行不动）。
if(TARGET mylib_rhi_vulkan)
    link_libraries(mylib_rhi_vulkan)
endif()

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

# 数据集标注 —— WindowUI(SDL2) 图像目标检测标注软件
add_subdirectory(数据集标注)
add_subdirectory(网关)
add_subdirectory("Robot Control")
