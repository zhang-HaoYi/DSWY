# ==============================================================================
# AI 配置驱动 agent 基础模块
# 纯 JSON 组装/校验/注册表过滤/上下文与意图数据流转，零后端依赖
#
# DEPENDS: parser runtime message file
# ==============================================================================

set(AI_AGENT_SOURCES
    agent_config.cpp
    builtin_config.cpp
    agent_capability.cpp
    agent_registry.cpp
    agent_context.cpp
    agent_intent.cpp
    agent_log.cpp
)

mylib_add_library(
    NAME ai_agent
    TYPE STATIC
    DEPENDS parser runtime message file
    SOURCES ${AI_AGENT_SOURCES}
)
