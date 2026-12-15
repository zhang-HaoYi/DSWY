# ROS 1/2 桥接方案：非 ROS 管理进程接入 ROS 通信

> 状态：方案探讨稿
> 日期：2026-11-15
> 背景：AI 模块（推理/神经网络）、UI 模块（RHI/DX12/OpenGL）依赖 GPU，受限于 Docker nvtool 国内网络问题与 Ubuntu 20.04 对新硬件（驱动/内核）的兼容性，无法保证在容器或 Ubuntu 20 上正常运行。本文探讨让这些模块**以宿主机原生进程**的身份接入 ROS 1/2 通信体系——ROS 在跑（容器或另一台机器），但提供信息的程序不被 ROS 管理。

## 一、核心结论

| 版本 | 可行性 | 机制 | 工作量 |
|---|---|---|---|
| ROS 1 | ✅ 可行 | XMLRPC（注册）+ TCPROS（数据），裸协议客户端 | 千行级 C++，零 ROS 依赖 |
| ROS 2 | ✅ 可行（推荐） | DDS 分布式发现，无 Master，链接 rclcpp 纯库即可 | 链接 rclcpp 最小；手写 RTPS 不值得 |

关键认知：**"节点"不是被 ROS 管理的进程，而是遵守注册协议与线缆协议的通信端点**。外部进程只要协议正确，Master/DDS 层面与其他节点无法区分。

## 二、ROS 1 桥接（裸协议客户端）

### 2.1 架构

```
宿主机进程（本库 AI/UI 模块）          Docker / 远端 Ubuntu 20
┌────────────────────────┐           ┌─────────────────────────┐
│  mylib_ros1_bridge      │  XMLRPC   │  roscore (Master :11311)│
│  - XMLRPC 客户端         │ ────────→ │  注册 pub/sub/service   │
│  - XMLRPC 服务端(Slave)  │           │                         │
│  - TCPROS 连接           │  TCPROS   │  其他 roscpp/rospy 节点  │
│    (点对点数据流)        │ ←───────→ │  (不经 Master 直连)      │
└────────────────────────┘           └─────────────────────────┘
```

### 2.2 注册层：Master XMLRPC API

Master 地址默认 `http://<master_host>:11311/`（环境变量 `ROS_MASTER_URI`）。核心方法（源码核实自 `ros_comm/tools/rosgraph/src/rosgraph/masterapi.py`，noetic-devel）：

```cpp
// 注册发布者：返回 [code, statusMessage, subscribers]
// subscribers = [ [caller_id, caller_api(对方Slave URI), [topics...]], ... ]
int registerPublisher(string caller_id, string topic, string topic_type, string caller_api);

// 注册订阅者：返回 [code, statusMessage, publishers]
// publishers = [ [caller_id, caller_api(对方Slave URI)], ... ]
int registerSubscriber(string caller_id, string topic, string topic_type, string caller_api);

// 注册服务
int registerService(string caller_id, string service, string service_api, string caller_api);

// 其他常用
int lookupNode(string caller_id, string node_name);      // 节点URI查询
int unregisterPublisher(string caller_id, string topic, string caller_api);
int unregisterSubscriber(string caller_id, string topic, string caller_api);
```

注：XMLRPC 参数以 `caller_id`（节点名）开头，这与 masterapi.py 的 Python 封装签名（省略 caller_id）不同，以 Master 实际 wire 协议为准。

### 2.3 Slave API：本进程需暴露的 XMLRPC 服务

Master 会把本进程的 `caller_api` 广播给对端节点，对端将回调本进程。最小实现集：

| 方法 | 何时被调 | 必须实现 |
|---|---|---|
| `requestTopic(caller_id, topic, protocols)` | 对方要订阅本进程发布的主题 | ✅ 必须（返回 `tcpros://ip:port`） |
| `publisherUpdate(caller_id, topic, publishers)` | 本进程为订阅者时，Master 推送发布者列表变化 | ✅ 做订阅者必须 |
| `getPid` / `getBusInfo` / `getMasterUri` | 调试与工具查询 | 建议实现（rosout/诊断兼容） |
| `shutdown` | 远程停止 | 可选 |

只做纯发布者可省略 publisherUpdate；双向收发则两者都要。XMLRPC 服务端用任意轻量实现（如自写 HTTP + `<methodCall>` 解析，或引入 xmlrpc-c/TinyXML-RPC）。

### 2.4 数据层：TCPROS 线缆协议

连接握手（源码核实自 `ros_comm/clients/rospy/src/rospy/impl/tcpros_pubsub.py:94-148`）：

1. 建立普通 TCP 连接（发布者监听端口，订阅者按 Slave API 拿到的 URI 连接）。
2. 订阅者先发 **4 字节小端长度 + 连接头字段**；发布者回自己的连接头确认。

连接头为 4 字节长度前缀的紧缩序列：`字段名=值` 用 `\0` 分隔，关键字段：

```
callerid=/mylib_bridge          // 本端节点名
topic=/chatter                  // 已解析话题全名
md5sum=<消息md5>                // 消息定义指纹；"*" 表示不校验（调试用）
type=std_msgs/String            // 可选，消息类型全名
tcp_nodelay=1                   // 可选
```

3. 之后每条消息：`4 字节小端长度 + 消息体`。消息体是该 msg 的**小端紧缩二进制布局**（按 msg 字段声明顺序、含对齐 padding 规则，见 ROS msg 规范）。

### 2.5 md5sum 计算

`md5sum` = 对消息定义的"规范化文本"求 MD5：

- 规范化规则：按 msg 文件字段逐行拼接（去掉注释与默认值），内嵌类型递归展开为 `<子类型名>\n<子类型字段...>`，常量保留在文本中。完整算法见 ROS msg 规范页（wiki.ros.org/msg）。
- 实现策略（推荐组合）：
  1. **构建期生成**：解析仓库内维护的 `.msg` 文本，按算法生成 md5 与 C++ 序列化代码（与本库"config-driven"风格一致，可用 CMake 自定义命令，依赖仅 CMake 3.20+）。
  2. 常用标准消息（std_msgs/sensor_msgs）的 md5 直接查表固化。
- 服务（srv）的 md5 = MD5(`请求msg文本 + 响应msg文本`) 拼接规则，需同样处理。

### 2.6 ROS 1 路径的工作量清单

| 模块 | 内容 | 规模 |
|---|---|---|
| xmlrpc client | Master 注册/注销调用 | ~200 行 |
| xmlrpc server | Slave API 最小集（requestTopic/publisherUpdate） | ~300 行 |
| tcpros | TCP 连接头握手 + 消息分帧 + nodelay | ~300 行 |
| msg 序列化 | 目标消息集合的小端紧缩编解码（构建期生成） | 视消息数 |
| md5sum | 规范化文本 MD5（构建期生成或查表） | ~150 行 |
| 名字解析 | 相对/私有名 → 全局名（`/ns/name`） | ~100 行 |

无任何 ROS 链接依赖，纯标准库 + socket 即可。**附带优势：ROS 1 无 Windows 官方运行时，而裸协议方案不需要链接 roscpp，天然绕开这个限制**——本库 AI/UI 模块在 Windows 宿主机上即可直连 Linux 容器里的 ROS 1。

## 三、ROS 2 桥接（推荐）

### 3.1 架构

ROS 2 无 Master。发现基于 DDS 的 RTPS 组播/单播，任何 DDS 参与者类型匹配即互通。映射规则（官方设计文档 design.ros2.org/articles/ros_on_dds.html）：

| ROS 2 概念 | DDS 映射 |
|---|---|
| 话题 `/chatter` | DDS topic `rt/chatter`（`rt/` 前缀） |
| 消息类型 | DDS 类型，**CDR 序列化**（DDS 标准线缆格式，ROS 2 沿用） |
| 节点名 | 参与 DDS participant 的命名约定（`ros2` 相关前缀） |

### 3.2 三条实现路径

1. **手写 RTPS + CDR**：需实现参与者发现协议（SPDP/SEDP），复杂度高，不推荐。
2. **直接用 DDS 库**（Fast DDS / CycloneDDS 原生 API，不链接 ROS）：中等工作量，需保证类型 CDR 布局与 rosidl 生成物一致；适合追求零 ROS 构建依赖的场景。
3. **链接 rcl/rclcpp 纯库（推荐）**：节点是进程内对象，不需要 `ros2 launch`、不进入 ROS 生命周期管理、不要求在容器内。只要网络可达（同机/跨机组播通），即与容器内 ROS 2 节点互通。rclcpp 官方支持 Windows/MSVC——AI/UI 模块留在 Windows 宿主机，ROS 2 侧跑在容器/远端 Linux，是最省力的组合。

### 3.3 集成方式（与本库构建体系衔接）

- 本库 `cmake_minimum_required(VERSION 3.20)` 与 ament_cmake 要求（ament_cmake_core rolling 同样要求 3.20）一致。
- 两种构建形态：
  - **独立构建（开发/Windows）**：现有 vcpkg 工具链不变；rclcpp 依赖可通过 vcpkg 无官方 port（实测 ports 中无 ros/rclcpp），需预编译或源码引入，或 Windows 上仅做 stub，目标平台 Linux 时启用。
  - **ROS 工作区集成（Linux）**：不挂 vcpkg 工具链（`DependencyManager.cmake` 无 `CMAKE_TOOLCHAIN_FILE` 时自动走系统路径，第 3-4 优先级已支持），用 ament_cmake 包一层，`find_package(rclcpp)` 走 ROS 环境。
- **vcpkg 冲突规避**（与前面结论一致）：ROS 构建时不传 vcpkg 工具链；`vcpkg.json` 的 linux 分支移除与 ROS 重叠的 `opencv4`/`openssl`（ODR/ABI 风险）。

### 3.4 节点形态示例（概念）

```cpp
// 进程内创建节点对象，进程本身不被 ROS 管理
rclcpp::init(argc, argv);                 // 仅初始化 DDS 参与者
auto node = rclcpp::Node::make_shared("mylib_ai_bridge");
auto pub  = node->create_publisher<sensor_msgs::msg::Image>("/camera/frames", 10);
// AI 推理线程直接 pub->publish(...)，无需 ros2 run/launch
rclcpp::spin_some(node);
```

## 四、选型建议与风险

### 4.1 选型

- **目标发行版未定时优先 ROS 2**：无 Master 单点、线缆协议标准化（DDS/CDR）、rclcpp Windows 支持好、与本库 CMake 3.20 吻合。
- **必须 ROS 1 时**走第二章裸协议方案，代价是自维护 md5/msg 序列化，收益是零 ROS 依赖且 Windows 可用。

### 4.2 风险与注意事项

| 风险 | 说明 | 对策 |
|---|---|---|
| Docker DDS 组播失效 | 默认 bridge 网络下 RTPS 组播不可靠 | `--net=host`（Linux）或配置 CycloneDDS/FastDDS peer list 单播发现 |
| ROS_MASTER_URI/ROS_HOSTNAME | ROS 1 容器内外地址可达性（Master 需要能回连本进程 caller_api） | 宿主机进程的 caller_api 必须用容器可路由的 IP，而非 127.0.0.1 |
| md5/类型版本漂移 | ROS 1 消息定义跨发行版变化（如 sensor_msgs） | 构建期从目标发行版 `.msg` 生成，或锁发行版 |
| vcpkg 与 ROS ABI 冲突 | 同进程两套 OpenCV/OpenSSL | ROS 构建不挂 vcpkg 工具链；vcpkg.json linux 分支去重叠包 |
| QoS/时间同步（ROS 2） | DDS QoS 不匹配导致"收不到" | 跨进程默认 QoS 与 rmw 一致；duration/时间戳用 rosidl 约定 |
| rosout/诊断兼容 | 非 ROS 管理进程不自动上报 rosout | 可选实现 rosout publisher（ROS 1: `/rosout` topic；ROS 2: `rt/rosout`） |

### 4.3 与本库模块的衔接点

- AI 模块（`src/AI`、`src/AI/neural_network`）：推理结果 → ROS 话题 publisher；传感器/指令话题 → 推理输入队列。GPU 停留在宿主机。
- UI/引擎模块（`src/engine`、`src/rhi*`）：遥测可视化订阅 + 控制指令发布；RHI 渲染不在容器内。
- 消息总线（`src/message/node`）：现有 httplib/节点通信与 ROS 桥可并存，桥接层作为 message 模块的一种 transport 实现接入，而非替换。

## 五、后续工作（不在本文档范围）

1. 定目标发行版（决定 ROS 1 / ROS 2 优先级）。
2. ROS 2 路径：rclcpp 依赖在 Windows 上的引入方式（预编译/源码/stub）。
3. ROS 1 路径：msg 集合冻结 → 构建期代码生成器设计。
4. 容器网络拓扑定稿（host vs 单播发现 peer list）。
