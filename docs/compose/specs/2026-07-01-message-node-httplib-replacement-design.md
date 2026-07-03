# message::node 第三方库剥离设计文档

## [S1] 问题背景

当前 `message::node` 子模块的跨进程通信依赖第三方库 `cpp-httplib`（vcpkg: httplib）。项目已有自实现的网络模块 `include/network/`，提供完整的 HTTP 客户端/服务器、TCP/UDP 通信功能。

### 目标

1. **替换第三方依赖**：用自实现网络模块替换 `cpp-httplib`
2. **保持 API 兼容**：现有 `transport` 接口不变，调用者无需修改
3. **增强发现机制**：支持跨进程/跨机器通信，完全隐藏端口号
4. **兜底机制**：当网络模块失败时回退到 httplib

### 当前依赖分析

| 文件 | httplib 使用 |
|------|-------------|
| `http_transport.cpp` | `httplib::Server`, `httplib::Client` |
| `node_master.cpp` | `httplib::Server` |
| `node_handle.cpp` | 条件编译引用 |
| `CMakeLists.txt` | `find_package(httplib)` |

---

## [S2] 解决方案概览

### 分层架构

```
┌─────────────────────────────────────────────────────┐
│  应用层 (message::node)                              │
│  node_handle / publisher / subscriber / service      │
├─────────────────────────────────────────────────────┤
│  发现阶段                                            │
│  ├── 组播发现 (局域网自动发现)                         │
│  └── Master 注册中心 (跨网络发现)                      │
├─────────────────────────────────────────────────────┤
│  协议层                                              │
│  ├── 自实现 HTTP (network::api::http_server/client)  │
│  └── 兜底层: httplib (网络模块失败时回退)              │
├─────────────────────────────────────────────────────┤
│  传输层                                              │
│  ├── intra_process_transport (同进程直连)             │
│  ├── http_transport (跨进程, 使用自实现网络库)         │
│  └── multicast_transport (组播发现)                   │
└─────────────────────────────────────────────────────┘
```

### 核心设计决策

| 项 | 决策 |
|---|---|
| HTTP 实现 | 复用 `network::api::http_server/client` |
| 兜底策略 | 编译时可选，运行时自动回退 |
| 发现机制 | 组播(局域网) + Master(跨网络) 混合模式 |
| 端口隐藏 | 节点启动时自动分配端口，通过 Master 注册发现 |
| API 兼容 | 保持 `transport` 接口不变 |

---

## [S3] 实施阶段

### Phase 1: 核心替换

**目标**：将 `http_transport` 从 httplib 迁移到自实现网络库

**修改文件**：
- `include/message/node/http_transport.h` - 移除 httplib 前向声明，使用 network API
- `src/message/node/http_transport.cpp` - 替换 httplib 调用为 network::api

**关键变更**：
```cpp
// 旧: std::unique_ptr<httplib::Server> server_;
// 新: std::unique_ptr<network::api::http_server> server_;

// 旧: httplib::Client client(host, port);
// 新: network::api::http_client client(config);
```

**验证**：运行 `test_message_node.cpp` 跨进程测试

---

### Phase 2: Master 替换

**目标**：将 `node_master` 从 httplib 迁移到自实现网络库

**修改文件**：
- `include/message/node/node_master.h` - 移除 httplib 引用
- `src/message/node/node_master.cpp` - 使用 network::api::http_server

**关键变更**：
```cpp
// 旧: httplib::Server server;
// 新: network::api::http_server server;

// 旧: server.Post("/node/register", handler);
// 新: server.post("/node/register", handler);
```

**验证**：运行 Master 注册发现测试

---

### Phase 3: 发现层

**目标**：添加组播发现功能，支持局域网自动发现

**新增文件**：
- `include/network/discovery/multicast_discovery.hpp`
- `src/network/discovery/multicast_discovery.cpp`

**功能**：
- UDP 组播公告节点存在
- 监听组播消息发现其他节点
- 自动获取节点地址（无需手动配置端口）

**集成**：
- `node_handle` 启动时自动参与组播发现
- 发现的节点信息缓存到本地

---

### Phase 4: 兜底机制

**目标**：当网络模块失败时自动回退到 httplib

**实现方式**：
```cpp
#ifdef MYLIB_NETWORK_FALLBACK
    // 尝试使用自实现网络库
    try {
        server_ = std::make_unique<network::api::http_server>(config);
        return true;
    } catch (...) {
        // 回退到 httplib
        server_ = std::make_unique<httplib::Server>();
    }
#endif
```

**编译选项**：
- `MYLIB_NODE_ENABLED` - 启用 node 子模块
- `MYLIB_NETWORK_FALLBACK` - 启用 httplib 兜底

---

## [S4] API 兼容性

### 保持不变的接口

```cpp
// transport 抽象接口 - 完全不变
class transport {
    virtual void publish(const std::string& topic, const std::string& data) = 0;
    virtual void subscribe(const std::string& topic, callback) = 0;
    virtual void advertise_service(const std::string& name, handler) = 0;
    virtual std::string call_service(host, port, service_name, request) = 0;
};

// node_handle 工厂方法 - 完全不变
static std::shared_ptr<node_handle> create(const std::string& name);
static std::shared_ptr<node_handle> create(name, host, port);
```

### 新增接口（可选）

```cpp
// 发现相关（新增）
void node_handle::enable_multicast_discovery(const std::string& group = "239.255.0.1");
std::vector<discovered_node> node_handle::discover_peers(int timeout_ms = 3000);

// 端口自动分配（已有，但增强）
// port=0 时自动分配端口，通过 Master 注册
```

---

## [S5] 文件结构变更

```
include/message/node/
├── http_transport.h          # 修改: 移除 httplib 前向声明
├── node_master.h             # 修改: 移除 httplib 引用
├── multicast_discovery.h     # 新增: 组播发现接口
└── ... (其他文件不变)

src/message/node/
├── http_transport.cpp        # 修改: 使用 network::api
├── node_master.cpp           # 修改: 使用 network::api
├── multicast_discovery.cpp   # 新增: 组播发现实现
├── CMakeLists.txt            # 修改: 添加 network 依赖
└── ... (其他文件不变)

include/network/discovery/    # 新增目录
├── multicast_discovery.hpp
└── service_registry.hpp
```

---

## [S6] 测试计划

| 测试项 | 描述 | 阶段 |
|--------|------|------|
| intra_process 基本流程 | 同进程 pub/sub 直连 | Phase 1 |
| http_transport 替换验证 | 跨进程 pub/sub 使用新网络库 | Phase 1 |
| Master 替换验证 | 节点注册发现使用新网络库 | Phase 2 |
| 组播发现测试 | 局域网自动发现节点 | Phase 3 |
| 端口自动分配 | port=0 时自动分配并注册 | Phase 3 |
| 兜底机制测试 | 网络模块失败时回退 httplib | Phase 4 |
| 混合模式测试 | 同进程 + 跨进程同时工作 | Phase 1-4 |
| 生命周期测试 | spin/shutdown 无资源泄漏 | Phase 1-4 |

---

## [S7] 风险与缓解

| 风险 | 影响 | 缓解措施 |
|------|------|----------|
| 网络模块并发稳定性 | 高 | Phase 1 前修复已知并发问题 |
| httplib API 差异 | 中 | 详细对比两套 API，逐个替换 |
| 组播发现可靠性 | 低 | 兜底到 Master 注册中心 |
| 端口冲突 | 低 | 自动端口分配 + 重试机制 |

---

## [S8] 依赖关系

```
message::node
├── message (基础 message 模块)
├── network (自实现网络模块)
│   ├── api/http_server.hpp
│   ├── api/http_client.hpp
│   └── discovery/multicast_discovery.hpp
├── nlohmann_json (JSON 序列化)
└── httplib (可选, 兜底)
```

**CMake 依赖变更**：
```cmake
# 旧
find_package(httplib QUIET)
find_package(nlohmann_json QUIET)

# 新
find_package(nlohmann_json QUIET)
# httplib 变为可选兜底
find_package(httplib QUIET)  # 可选
```
