# 生命周期与状态管理

## Core 子系统生命周期

Core 子系统的组件大多是无状态函数或只有简单生命周期的对象，不需要复杂的初始化/销毁。

### print — 基础输出函数

```cpp
// 自由函数，内部使用互斥锁保护
unsigned int print(MES::print_type type, std::string str, bool is_internal = false);
unsigned int print_at(unsigned int row, MES::print_type type, std::string str, bool is_internal = false);
```

- 无构造函数/析构函数
- 无初始化要求
- 线程安全（输出互斥由 console_manager 内部锁保护）
- 自动替换内置占位符（{EXE_PATH}、{SYSTEM_TYPE} 等）

### print 模板重载 — {} 格式化

```cpp
// 模板函数，支持 {} 占位符和内置占位符
template<typename... Args>
unsigned int print(MES::print_type type, const std::string& fmt_str, const Args&... args);
```

- 头文件定义（api/message_api.h）
- 两阶段格式化：先内置占位符，再 {} 参数
- 安全降级：数量不匹配时输出错误提示

### console — 控制台生命周期

```
console  ── attach() ── 绑定到 Win32/Linux 控制台句柄
  │
  ├── set_title()       ── 设置窗口标题
  ├── set_color()       ── 设置前景/背景色
  ├── clear()           ── 清屏
  ├── get_size()        ── 获取宽/高
  │
  └── detach()          ── 释放句柄（析构自动调用）
```

**状态**
- `attached: bool` — 是否绑定到有效控制台
- `handle: native_handle_type` — 平台句柄（Windows `HANDLE` / Unix `int fd`）

### progress_bar — 有状态对象

```
progress_bar
  │
  ├── [构造] 设置初始状态
  ├── set_total(n)       ── 设置总值
  ├── update(current)    ── 更新进度
  ├── set_message(str)   ── 附加消息
  ├── finish()           ── 完成（可选中终止动画）
  └── [析构] 若未 finish，自动结束
```

**状态**
- `current: int64_t` — 当前值
- `total: int64_t` — 目标值
- `message: std::string` — 后缀消息
- `finished: bool` — 是否已结束

### log_archive_config — 生命周期绑定文件

```
log_archive_config
  │
  ├── [构造] 打开日志文件（追加模式）
  ├── configure()        ── 设置归档策略
  ├── write(msg)         ── 写入日志
  ├── rotate()           ── 滚动（按大小/时间）
  └── [析构] 关闭文件
```

### tensorboard_logger — 生命周期绑定目录

```
tensorboard_logger
  │
  ├── [构造] 创建事件文件
  ├── add_scalar(tag, step, value)    ── 标量
  ├── add_histogram(tag, step, data)  ── 直方图
  ├── flush()                         ── 刷新到磁盘
  ├── close()                         ── 关闭文件（可选，析构自动）
  └── [析构] flush + close
```

## Node 子系统生命周期

### node_master — 全局单例生命周期

```
程序启动
   │
   ├── node_master::instance()     ← 首次调用自动创建
   │     ├── init()                ← 可选显式初始化
   │     │     ├── 启动事件循环线程
   │     │     └── 初始化传输层
   │     │
   │     └── 节点注册/注销
   │           ├── register_node(node_name)
   │           ├── unregister_node(node_name)
   │           ├── register_topic(topic, pub/sub)
   │           └── unregister_topic(topic)
   │
   └── node_master::shutdown()    ← 显式关闭
         ├── 停止事件循环
         ├── 断开所有连接
         └── 释放资源

程序结束 → 全局析构（若忘记 shutdown）
```

**状态机**

```
         ┌─────────────────────────┐
         │     Uninitialized       │
         └──────────┬──────────────┘
                    │ instance() / init()
                    ▼
         ┌─────────────────────────┐
         │     Running             │ ◄──── 正常操作
         └──────────┬──────────────┘
                    │ shutdown()
                    ▼
         ┌─────────────────────────┐
         │     Shutdown            │
         └──────────┬──────────────┘
                    │ 无更多操作
                    ▼
         ┌─────────────────────────┐
         │     Destroyed           │
         └─────────────────────────┘
```

### node_handle — 节点句柄生命周期

```
┌─────────────────────────────────────────────────────────┐
│  node_handle 生命周期                                     │
│                                                          │
│  [构造] ── node_handle("name")                           │
│    ├── 向 node_master 注册节点                             │
│    └── 设置节点名称                                       │
│                                                          │
│  [使用] ── advertise / subscribe / service...             │
│    ├── 返回 publisher_handle / subscriber_handle 等       │
│    └── 这些句柄也受 RAII 管理                              │
│                                                          │
│  [析构] ── ~node_handle()                                │
│    ├── 取消注册所有句柄                                    │
│    └── 向 master 注销节点                                 │
│                                                          │
│  [移动] ── node_handle(std::move(other))                  │
│    ├── 转移所有权，原对象变为空                              │
│    └── 空对象析构时 no-op                                 │
└─────────────────────────────────────────────────────────┘
```

**状态**
- `name: std::string` — 节点名（空表示已移出）
- `master: node_master&` — 引用全局单例

### publisher_handle / subscriber_handle — RAII 句柄

```cpp
publisher_handle {
    std::string topic;
    std::shared_ptr<publisher_base> impl;  // 传输层实现
    ~publisher_handle() {
        node_master::instance().unregister_publisher(topic);
        // impl 自动释放
    }
}
```

### transport — 连接生命周期

```
intra_process_transport
  │
  ├── [构造] 分配共享内存 / 创建管道
  ├── connect()  ── 建立连接
  ├── send()     ── 写入
  ├── receive()  ── 读取（阻塞/非阻塞）
  ├── disconnect() ── 断开
  └── [析构] disconnect + 释放资源

http_transport
  │
  ├── [构造] 创建 HTTP client/server 上下文
  ├── connect()  ── 建立连接（对 HTTP 即设置 base_url）
  ├── send()     ── POST /topic
  ├── receive()  ── WebSocket / SSE 回调
  ├── disconnect() ── 关闭连接
  └── [析构] disconnect
```

## 线程安全模型

### Core 子系统

| 组件 | 线程安全 | 策略 |
|------|----------|------|
| `print` | 是 | `std::mutex` 保护 stdout 输出 |
| `console` | 否 | 同一控制台应在同一线程操作 |
| `progress_bar` | 否 | 单线程更新，多线程由调用者同步 |
| `log_archive_config` | 是 | 内部 `std::mutex` 保护文件写入 |
| `tensorboard_logger` | 是 | 内部锁保护事件文件写入 |

### Node 子系统

| 组件 | 线程安全 | 策略 |
|------|----------|------|
| `node_master` | 是 | 读写锁 + 细粒度锁 |
| `publisher` | 是 | 发布线程安全 |
| `subscriber` | 是 | 回调可以注册在调用者线程或专用线程池 |
| `service_server` | 是 | 请求处理可能并发 |
| `transport` | 取决于实现 | 进程内需外部同步；HTTP 内部管理 |
| `node_handle` | 是 | 所有操作委托给线程安全的 master |

## 资源管理总结

| 资源 | 所有权 | 释放方式 |
|------|--------|----------|
| 控制台句柄 | `console` 独占 | `detach()` / 析构 |
| 日志文件 fd | `log_archive_config` 独占 | 析构 |
| TensorBoard 事件文件 | `tensorboard_logger` 独占 | `close()` / 析构 |
| 共享内存 | `intra_process_transport` 独占 | 析构 |
| HTTP 连接 | `http_transport` 独占 | 析构 |
| 主题注册 | `publisher/subscriber_handle` | RAII 析构取消注册 |
| 节点注册 | `node_handle` | RAII 析构注销 |
