# ROS 桥接模块一期：ROS1 裸协议后端（mylib::ros）

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-11-15T11:58:50.497Z
> 会话：s-04ffc1ca1f（session-43ae51ac-ffa5-44d8-8ce8-abc0e307aa84）
> 路线裁定：严格串行 T1→T2→T3→T4→T5（全部路线1），全部完成后进入共享最终质量轮；T1 接口未定稿前 T2/T3 不开工

---

## 0. 目标与范围

为 My_lib 新增 ROS 桥接模块（一期交付 ROS1 后端）：以非 ROS 管理进程身份接入 ROS1（Noetic）通信体系，零 ROS 链接依赖（纯标准库 + 本库 network 分支），跨平台（Windows/Linux）。统一 namespace mylib::ros + 聚合字段初始化配置（version 字段选 Ros1/Ros2 后端）；一期实现 Version::Ros1 全功能 topic pub/sub（Master XMLRPC 注册 + Slave XMLRPC 服务 + TCPROS 数据面），消息经 std_msgs/String 透传 json 载荷并预留类型扩展接口；作为 message::node 的第 4 个 transport 实现（ros_transport）接入，现有 publisher/subscriber 零改动复用；service 桥接占位返回不支持；Version::Ros2 只留枚举与后端扩展点，技术路线（CycloneDDS 直连 vs 其他）二期再定。组播分支（multicast_discovery）不纳入本期范围。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 零 ROS 链接依赖、跨平台** | 桥接模块只用 C++20 标准库 + 本库 network 分支，不链接 roscpp/rclcpp/任何 ROS 头，Windows(MSVC) 与 Linux 双平台编译；构建目录不得降完整性级别，被拒即提权 | Windows vcpkg 独立构建全量编译通过；grep 确认桥接源文件无 ros/*.h include；质量轮核对链接依赖列表 |
| **C2 统一 ros 命名空间 + 字段初始化** | namespace mylib::ros 下用聚合配置字段初始化选择后端（version=Version::Ros1/Ros2）与参数（node_name、master_uri、namespace、topics），上层不感知版本差异 | 头文件评审：bridge 配置结构体含 version 字段；示例代码用 designated initializer 创建 ROS1 节点成功 pub/sub |
| **C3 ROS2 仅留扩展点** | Version::Ros2 枚举与后端工厂扩展点存在，实例化时返回「二期未实现」明确错误；不预设 DDS 技术路线 | 实例化 Ros2 后端返回明确错误码/异常「后端未编译」；编译开关与接口占位存在 |
| **C4 transport 接口接入** | 作为 transport 第 4 个实现接入 message::node，经 node_handle::create 的 mode/host 路径或新增接入路径可达 | ros transport 实现 include/message/node/transport.h 全部 7 个纯虚方法；现有 publisher/subscriber 模板不改一行即可经 node_handle 以 ros 模式收发 |
| **C5 一期仅 topic，service 占位** | transport 的 service 四方法返回「不支持」占位，ROS1 service 注册/连接模型留作增量 | advertise_service/call_service 返回统一的不支持错误；文档明确标注增量边界 |
| **C6 String 透传 + 增量空间** | 消息体经 std_msgs/String 透传（json 字符串放入 data 字段），但类型注册/序列化接口按可扩展设计（后续可挂 md5 表 + 二进制编解码），不做构建期 .msg 生成器 | 线上载荷为 std_msgs/String，data 字段承载原 json 字符串，round-trip 测试字节级一致；接口评审确认扩展点 |
| **C7 组播分支不纳入** | multicast_discovery 与 udp_socket 不改动，ROS1 发现仅走 Master XMLRPC；手册 udp_socket 组播 API 漂移不在本期修复范围 | diff 范围核对：multicast_discovery.* 与 udp_socket.* 不在变更清单 |
| **C8 后端自持线程** | XMLRPC 服务端、TCPROS 收发、重连逻辑各持独立线程，spin/spin_once/shutdown 语义对齐 node_handle 现有约定，上层无感知 | 并发评审：连接断开/重连/线程退出路径有测试或代码走查记录 |
| **C9 发行版锁定 Noetic** | md5 表、连接头字段按 Noetic ros_comm 行为实现；ROS_MASTER_URI 环境变量兜底 | md5 常量与 ROS_MASTER_URI 环境变量读取有单元测试；CI/手工验证说明写入手册 |
| **C10 基于工作区现状编辑共享构建文件** | 根 CMakeLists.txt、cmake/Variables.cmake、src/CMakeLists.txt 当前有未提交改动（v3 任务），编辑必须基于工作区现状而非 HEAD；目标区域 src/message、src/network 干净 | 实现前重新读取三个文件现状，编辑基于当前工作区内容；git status 基线快照记录 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| ROS 连接能力 | 全库零 ROS 代码（grep roscpp/rclcpp/ros.h 零命中），桥接为纯增量 | Windows/Linux 宿主机进程不链接 roscpp，即可与 Noetic roscore 完成注册并完成 topic pub/sub（容器内 ROS、容器外程序） |
| transport 实现数 | 3 个（intra_process / http / queue），见 include/message/node/transport.h | 4 个：新增 ros transport，现有 node_handle/publisher/subscriber 代码零改动可用 |
| 跨平台 | network 模块已双平台（platform.hpp 宏 + ws2_32 条件链接），可复用 | 桥接模块 Windows(MSVC)/Linux 双平台编译，构建/运行不设低完整性目录 |
| md5/消息集合 | 未锁定；讨论稿提议 md5 查表但未定消息集合 | std_msgs/String md5 固化（992ce8a1687cec8c8bd883ec73ca41d1），名字解析（相对/私有→全局 /ns/name）实现并有测试 |

## 3. 明确不做

- ROS1 service 桥接（XMLRPC service 注册 + TCPROS service 连接模型）
- ROS2 后端的任何具体实现（CycloneDDS/rclcpp 路线均不预设、不写 stub 代码）
- 构建期 .msg 解析器与代码生成器
- 除 std_msgs/String 外的任何消息类型的 md5 表与二进制编解码
- 组播分支改造：udp_socket 组播 API 补齐、multicast_discovery 复用/修改
- 修复 udp_socket 手册组播 API 文档漂移
- rosout 上报、parameter、tf、action 等 ROS 生态功能
- 动作：不改 node_handle/publisher/subscriber 现有公开 API（只新增接入路径）

## 4. 关键决策

- 一期只交付 ROS1 后端，ROS2 留扩展点不预设技术路线（用户确认）
- ROS2 不链接 rclcpp：宿主机程序无 ROS 环境、ROS 在容器内，rclcpp 依赖整 rosidl/rmw 栈不可独立使用；二期候选 CycloneDDS 直连，届时再定
- 统一 mylib::ros 命名空间 + 聚合字段初始化选后端（用户确认）
- String 透传起步但序列化接口按可扩展设计，为 md5 表/二进制编解码留增量空间（用户确认）
- 接入点选 message::node 内 ros_transport 而非独立顶层模块：复用 node_handle 类型化包装，构建门禁模式与 MYLIB_NODE_ENABLED 同构
- 组播分支不纳入：ROS1 发现走 Master XMLRPC 已足够，自定义 JSON 组播协议与 ROS 标准无关
- Slave API 的 caller_api 必须绑定容器可路由的 IP（非 127.0.0.1），在配置中显式暴露 advertised_host 字段

## 5. 风险

- 网络分支 http_client/http_server 若缺少 XMLRPC 需要的定制点（原始 body POST、Content-Type、多值响应解析），T2 可能需要在 network 模块加小功能——涉及共享模块，改动要最小化并记录
- 阻塞 socket + 线程模型在订阅者异常断开时可能产生阻塞读挂起：TCPROS 读线程需带超时/关闭通知机制，T3 重点验证
- 容器 bridge 网络下 caller_api 回连不可达是部署期最常见故障：文档必须给 ROS_MASTER_URI/advertised_host 配置说明与排查步骤
- 三个共享构建文件有未提交改动，与其他任务并行编辑可能冲突：开工前基线快照，编辑基于工作区现状
- MD5 校验失败（对端消息定义不一致）时的降级策略（拒绝连接 vs * 通配）需在 T4 明确并写入手册

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T1 · ros 命名空间核心：配置、接口与类型层

**路线：** 路线 1
**改动意图：** 新建 include/message/node/ros/ 与 src/message/node/ros/：bridge_config（聚合体，字段：version、node_name、namespace、master_uri/ROS_MASTER_URI 兜底、advertised_host、topics、nodelay 等）、Version 枚举（Ros1/Ros2）、ros 节点门面类与后端抽象（内部 pimpl/多态，Ros2 分支返回未实现错误）、错误码。只定义接口与配置，不含协议实现。
**涉及范围：** include/message/node/ros/*.hpp（新增），src/message/node/ros/（新增目录）

**质量门：**

- [ ] 头文件编译通过（Windows + 语法检查）
- [ ] designated initializer 示例可构造 Ros1 配置
- [ ] Ros2 实例化返回明确不支持错误
- [ ] 手册新增章节骨架存在（docs/开发手册/message/ 下 ros 桥接条目）

### T2 · XMLRPC 层：Master 客户端与 Slave 服务端

**路线：** 路线 1
**改动意图：** 基于 network::api::http_client 实现 Master XMLRPC 客户端：registerPublisher/registerSubscriber/unregisterPublisher/unregisterSubscriber/lookupNode/getUri，methodCall/methodResponse 编码解析（含 fault 处理）。基于 http_server 或轻量自写实现 Slave XMLRPC 服务端：requestTopic（返回 tcpros://ip:port）、publisherUpdate、getPid/getBusInfo/getMasterUri。caller_id/节点名与 advertised_host 可路由地址在此层落地。
**涉及范围：** src/message/node/ros/xmlrpc_master_client.cpp、xmlrpc_slave_server.cpp + 对应头

**质量门：**

- [ ] 单元测试：mock/本地 HTTP 验证 methodCall 编码与响应解析（含 fault）
- [ ] 对 masterapi.py 核对方法签名（caller_id 在 wire 协议首位的注释落实）
- [ ] Slave 服务端可用任意 XMLRPC 客户端（如 Python xmlrpc.client）回调 requestTopic/publisherUpdate 成功

### T3 · TCPROS 数据面：握手、分帧与收发线程

**路线：** 路线 1
**改动意图：** 实现 TCPROS 连接头（4 字节长度前缀 + name=value\0 序列）编解码；发布者侧 TCP 监听接受订阅者连接（配合 T2 requestTopic）；订阅者侧主动连接对端 Slave、解析连接头、按 md5sum 校验；消息分帧（4 字节小端长度 + body）；nodelay 支持；断线检测与重连。复用 network::socket/tcp_client 阻塞模型 + 自持线程（与 multicast_discovery 线程模式一致）。
**涉及范围：** src/message/node/ros/tcpros_connection.cpp、tcpros_header.cpp + 对应头

**质量门：**

- [ ] 单元测试：两个桥接实例在本机回环互为 pub/sub，String 消息 round-trip 字节级一致
- [ ] 连接头字段（callerid/topic/md5sum/type）编码符合 ROS 规范
- [ ] 对端断开不挂死，shutdown 全线程干净退出

### T4 · ros_transport 适配器与集成

**路线：** 路线 1
**改动意图：** 实现 include/message/node/transport.h 的 ros 实现（7 方法，service 四方法返回不支持占位）：把 T1 配置、T2 注册、T3 数据面串成 pub/sub 通路；std_msgs/String 序列化与 md5 常量固化（992ce8a1687cec8c8bd883ec73ca41d1）；类型注册接口预留（typeName+md5+编解码器挂载点，为增量类型支持铺路）；名字解析（/ns/name 全局化）。与 node_handle 的接入路径落地（mode/工厂扩展，不改现有公开 API）。
**涉及范围：** src/message/node/ros/ros_transport.cpp + include/message/node/ros/ros_transport.h、md5/message_string/名称解析

**质量门：**

- [ ] md5 常量与 ROS msg 规范核对（std_msgs/String 规范化文本 MD5）
- [ ] 名字解析单元测试（相对/私有/全局名全覆盖）
- [ ] 经 node_handle 以 ros 后端 advertise/subscribe 与独立 roscpp/rospy 节点互通（Linux 手工集成验证；Windows 无 ROS 环境时以本库双桥接实例互测代替，方法写入手册）

### T5 · 构建接入、测试与手册同步

**路线：** 路线 1
**改动意图：** src/message/node/CMakeLists.txt 增加 ros 子目录（总是编译，零外部依赖，无门禁）；cmake/Variables.cmake 模块清单、根 CMakeLists.txt 伞状目标与 InstallRules.cmake 导出集按工作区现状增补（注意 BUILD_INTERFACE 包装先例）；tests/ 新增单元测试（XMLRPC 编解码、TCPROS 回环、名字解析）；手册同步：docs/开发手册/message/ 新增 ros 桥接条目（架构图、配置字段表、容器网络部署说明、增量路线：ROS2/service/类型扩展）。
**涉及范围：** src/message/node/CMakeLists.txt、cmake/Variables.cmake、根 CMakeLists.txt、cmake/InstallRules.cmake、tests/（新增）、docs/开发手册/message/

**质量门：**

- [ ] Windows vcpkg 独立构建 + Linux 构建均编译通过
- [ ] tests 下新增桥接测试可在无 ROS 环境运行（回环互测）
- [ ] 伞状目标 mylib 收录新目标
- [ ] 开发手册 message/ 下 ros 桥接章节完整（架构、配置、容器网络部署、增量路线）

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
