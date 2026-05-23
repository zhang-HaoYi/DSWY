#pragma once

typedef enum {
    STOPPED = 0,
    STARTING = 1,
    RUNNING = 2,
    STOPPING = 3,
    SERVICE_ERROR = 4
} ServiceStatus;

typedef enum {
    SCRIPT_STOPPED = 0,
    SCRIPT_STARTING = 1,
    SCRIPT_RUNNING = 2,
    SCRIPT_STOPPING = 3,
    SCRIPT_ERROR = 4
} ScriptStatus;

typedef enum {
    COMMAND = 0,
    RESPONSE = 1,
    ERROR_MSG = 2
} MessageType;

// 资源使用情况结构体
typedef struct {
    float cpu_usage;      // CPU使用率（0-100）
    float memory_usage;   // 内存使用率（0-100）
    float disk_usage;     // 磁盘使用率（0-100）
    float network_usage;  // 网络使用率（0-100）
} ResourceUsage;