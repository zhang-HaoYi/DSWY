# context_host 开发手册

> 模块文件：`include/engine/core/context_host.h`（声明）+ `src/engine/context_host.cpp`（实现，编译进静态库 target `mylib_engine`，r2 起 engine 分支不再纯 header-only）
> 职责：RHI 上下文宿主——物理上下文池（GL share group / DX12 单 device 归并）+ 逻辑上下文引用计数 + rhi 工厂透明接入开关 + GL 线程独占纪律。
> 交叉链接：[../README.md](../README.md)（engine 分支总览）、透明钩子 `include/rhi/context.h`、验收测试 `tests/engine/test_context_host.cpp` + 实测探针 `tests/engine/test_context_spike.cpp`

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [概念模型](#3-概念模型)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [spike 实测结论](#6-spike-实测结论)
7. [测试清单](#7-测试清单)
8. [常见问题](#8-常见问题)

## 1. 模块定位

| 相邻模块 | 分工 | 与本模块的关系 |
|---|---|---|
| `include/rhi/context.h` | 上下文抽象与工厂 | r2 唯一 rhi 侵入点：纯新增 `context_provider` 槽 + `context_factory::create` 4 行空判分支；**现有上下文接口签名零变化** |
| `rhi/opengl/gl_context.h` | GL 上下文实现 | 宿主类 `hostedGlContext` **IS-A** `gl_context`（派生自具体后端），既有 `dynamic_cast` 与非虚方法照常可用 |
| `rhi/directx12/dx12_context.h` | DX12 上下文实现 | 宿主类 `hostedDx12Context` **IS-A** `dx12_context`（`get_dx12_device` 等兼容） |
| `rhi/backend_registry.h` | 后端注册与旧创建路径 | 提供器对不接管的后端（vulkan/webui/未构建后端）等价回退 registry 直造——「激活 ≠ 改变不相关后端的行为」 |
| 调用方（ui、CV `GpuBackend`、AI `compute_context`、tests） | 上下文消费者 | **一行不改**：仍调 `rhi::create_context` / `context_factory::create`，激活后自动获得物理共享 |

设计要点：

1. 透明接入。钩子只落在 `context.h` 的提供器槽上：`activate()` 安装提供器 ⇒ 此后既有工厂创建路径自动归并；槽未安装（默认）⇒ `create` 内快照读到空指针走原 registry 路径，与 r1 及更早行为**逐位一致**。
2. 逻辑隔离、物理共享。多逻辑上下文 = 独立命令提交通道与同步边界；物理层共享一份 GPU 资源（DX12 同适配器单 `ID3D12Device`、GL 同适配器 share group）。
3. 生命周期引用计数。物理条目在最后一个逻辑上下文 `shutdown`（或析构）时才真正销毁，乱序析构不悬空。
4. 可回滚。显式 `activate()`/`deactivate()`（幂等）+ 环境变量 `MYLIB_RHI_CONTEXT_HOST` 部署级强制回滚；已创建的宿主上下文不受回滚影响。

## 2. 引入方式与依赖

```cpp
#include <engine/core/context_host.h>
```

头文件内部相对引入：

```text
context_host.h
├── mylib/result.hpp → mylib::result（activate / deactivate / release_gl_claim 返回）
├── <cstdint> / <cstddef> → uint64_t / size_t（查询谓词返回）
└── namespace rhi { class context; } → 仅前置声明（指针参数，完整类型由实现与调用方按需包含）
```

| 依赖 | 来源 | 用途 |
|---|---|---|
| `mylib::result` | 仓内 `include/mylib/result.hpp` | 操作类接口的统一返回 |
| `mylib_rhi`（+ 已构建后端） | 仓内 CMake target | 提供器触达 `context.h` 钩子、`backend_registry` 与具体后端上下文类 |
| `mylib_message` | 仓内 CMake target | `_inf`/`_war` 日志（激活提示、共存告警） |
| GLFW（可选，`USE_GLFW` 门控） | 三方 | 宿主 GL share group 的隐藏共享窗口；缺失时宿主不接管 GL |

链接目标：r2 起建静态库 **`mylib_engine`**（`src/engine/CMakeLists.txt`：`mylib_add_library(NAME engine SOURCES context_host.cpp DEPENDS rhi message)`），并按「符号面补链口径」逐个补链已存在的后端 target（`mylib_rhi_opengl` / `mylib_rhi_dx12`），`glfw3` 找到时才定义 `USE_GLFW`（条件与 `mylib_rhi_opengl` 严格一致，防头/库分支口径分裂）。r1 的 `coordinate.h` 仍 header-only，仅 `context_host` 需要链接。

```cmake
target_link_libraries(demo PRIVATE mylib_engine)   # 连带 rhi / message / 已构建后端
```

编译标准 C++20（仓库 `MYLIB_CXX_STANDARD`）。

## 3. 概念模型

### 3.1 逻辑上下文 vs 物理条目

| 层 | OpenGL | DirectX12 |
|---|---|---|
| 逻辑上下文 | `hostedGlContext`（IS-A `gl_context`）：每逻辑一个 share group **成员**上下文（以组根为 share 创建），各自独立绑定状态与提交流 | `hostedDx12Context`（IS-A `dx12_context`）：每逻辑自建 DIRECT/COMPUTE/COPY 三队列 + 独立 fence |
| 物理条目 | `glShareGroup`：同适配器**单 share group**（组根 = 首个初始化的逻辑上下文的隐藏窗口），组内纹理/缓冲/程序对象共享 | `dx12Physical`：**单 `ID3D12Device`**（按适配器 LUID 归并，判据 `ID3D12Device::GetAdapterLuid()`），单 device 多呈现目标 |
| 生命周期 | 物理条目按 `ref` 引用计数，最后一个逻辑 `shutdown`/析构时销毁 | 同左 |

> r2 为单组/单池口径：GL 首逻辑定组、DX12 首逻辑初始化的适配器即归并目标。多组/多适配器扩展点在 `glShareGroup` / `dx12Physical` 结构改 key 化即可（源码注释已标）。

### 3.2 透明接入拓扑

```text
调用方（ui / CV GpuBackend / AI compute_context / tests …）
        │   一行不改
        ▼
rhi::context_factory::create(type)
        ├── ① backend_registry 注册检查（语义与旧路径逐字一致，未注册仍抛 rhi_error）
        ├── ② get_context_provider() 原子快照 ── 非空 → (*provider)(type)
        │                                              └── host_provide → hostedGlContext / hostedDx12Context
        └── ③ 快照为空 → backend_registry::instance().create_context(type)   ← 旧路径逐位一致
```

- 槽体 `context_provider_slot()`：`std::atomic<std::shared_ptr<const context_provider>>`（inline 函数局部静态，跨 TU 同址、无 ODR 分裂）——写侧原子换槽、读侧先取快照再调用，与并发 `set/清空` 无数据竞争（质量门 P1-① 修复项）。
- 回滚路径：`deactivate()` 卸载槽（或环境变量拒绝激活）⇒ ③ 生效；**已创建的宿主逻辑上下文不受影响**（其 `shutdown`/析构仍正确归还物理引用）。

### 3.3 静态门面

`engine::core::contextHost` 是**无实例的静态门面类**（全部接口 `static`），背后是进程级全局状态：物理池（`g_gl_group` / `g_dx12`）由 `g_host_mutex` 保护，违规/共存计数为无锁 `std::atomic<uint64_t>`（relaxed 读）。API 口径：**操作类返回 `mylib::result`，谓词/查询类返回裸值**（`bool` / `size_t` / `uint64_t`）。类名 camelCase、函数与变量 snake_case。

## 4. API 参考

### 4.1 激活 / 去激活

#### 4.1.1 activate

```cpp
static mylib::result<void> activate();
```

| 项 | 说明 |
|---|---|
| 返回 | 成功 = 后续既有创建路径自动获得物理共享；失败见 `message()` |
| 幂等 | 已激活时重复调用为成功，不重置物理池 |
| 范围 | 只影响「此后创建」的上下文，不迁移既有上下文 |

处理流程（与实现一致）：

1. 检查环境变量 `MYLIB_RHI_CONTEXT_HOST`（`∈ {0, off, false, no}`，大小写不敏感）⇒ 打印 `_war` 并返回 `failure(error_code::unavailable, "MYLIB_RHI_CONTEXT_HOST 强制回滚，宿主未激活")`。
2. `std::call_once` 打印**共存约束一次性提示**（每进程至多一次，见 §5.4）。
3. 加 `g_host_mutex`，`rhi::set_context_provider(&host_provide)` 安装提供器，打印 `_inf`。
4. 返回 `success()`。

#### 4.1.2 deactivate

```cpp
static mylib::result<void> deactivate();
```

处理流程：加锁 `rhi::set_context_provider(rhi::context_provider{})`（空函数 = 卸载）⇒ 打印 `_inf` ⇒ `success()`。

- 运行时回滚开关：后续创建回旧路径；未激活时调用为成功空操作（幂等）。
- 槽位卸载为原子换槽（P1-①），与并发 `create` 无数据竞争；语义上仍建议启动/停机阶段调用（与 `backend_registry::clear()` 同款口径）。

#### 4.1.3 is_active

```cpp
static bool is_active();
```

返回：提供器是否已安装。实现为 `static_cast<bool>(rhi::get_context_provider())`（原子快照读）。

### 4.2 记账查询

| 函数 | 返回 | 语义 | 失败值 |
|---|---|---|---|
| `logical_count()` | `size_t` | 已初始化（加入物理池）的宿主逻辑上下文数量 | activate 前 / 全部归还后恒 0 |
| `physical_count()` | `size_t` | 物理池条目数（GL 共享组与 DX12 共享设备各计一，`ref > 0` 才计） | 空池 = 0；上界 2 |
| `physical_id_of(const rhi::context*)` | `uint64_t` | 逻辑上下文 → 物理条目 id；**同 id ⇒ 归并到同一份物理 GPU 资源** | 非宿主对象 / 空指针 / **仅 create 未 initialize** = 0 |
| `is_hosted(const rhi::context*)` | `bool` | 对象级判别：是否宿主创建（`dynamic_cast` 到宿主类，**与 GPU/初始化状态无关**） | 旧路径对象 / 空指针 = false |
| `ref_count_of(const rhi::context*)` | `size_t` | 所在物理条目的引用计数 | 非宿主对象 = 0 |

> ⚠️ `physical_id_of` 与 `is_hosted` 的区别：id 在逻辑上下文 `initialize()` 成功（加入物理池）后才存在；需要不依赖 GPU 的「宿主对象 / 旧路径对象」判别请用 `is_hosted()`。

### 4.3 GL 线程纪律

#### 4.3.1 is_thread_owner

```cpp
static bool is_thread_owner(const rhi::context* logical);
```

返回：**当前线程**是否持有该 GL 逻辑上下文的绑定声明。仅对 GL 宿主上下文有意义——DX12 无上下文亲和约束、非宿主对象恒 `false`；未登记且未绑定也返回 `false`。

#### 4.3.2 gl_thread_violation_count

```cpp
static uint64_t gl_thread_violation_count();
```

返回：GL 线程独占违规累计次数（他线程在持有时抢占 `make_current_on_thread` 被拒的次数）。无锁 relaxed 原子读。

#### 4.3.3 release_gl_claim

```cpp
static mylib::result<void> release_gl_claim(const rhi::context* logical);
```

显式释放当前线程对该 GL 逻辑上下文的绑定声明（线程交接；上下文 `shutdown` 会自动释放）。失败分支与 `error_code`：

| 条件 | error_code | message |
|---|---|---|
| 空指针 | `null_pointer` | 逻辑上下文为空 |
| 宿主对象未 initialize | `not_initialized` | 逻辑上下文未初始化（无绑定声明） |
| 无物理窗口 / 无绑定声明可释放 | `not_found` | 逻辑上下文无物理窗口 / 当前无绑定声明可释放 |
| 声明由其他线程持有 | `unavailable` | 绑定声明由其他线程持有，仅持有线程可释放 |
| 非 GL 宿主（含 DX12、非宿主对象） | `unsupported` | 仅 GL 宿主逻辑上下文具有线程绑定声明 |

### 4.4 共存观测

```cpp
static uint64_t coexist_warning_count();
```

返回：宿主激活期观测到「未走宿主的 GL 上下文」的累计次数（P1-②）。**只观测不阻断**；0 = 未观测到共存事件。观测面与能力边界见 §5.4。

## 5. 行为详解

### 5.1 激活与回滚三态

| 状态 | 创建路径 | 判别 |
|---|---|---|
| 未激活（默认） | registry 直造（旧路径逐位一致） | `is_active()==false`，产物 `is_hosted()==false` |
| 已激活 | 经提供器归并（GL/DX12 宿主类；不接管的后端仍回退 registry） | 产物 `is_hosted()==true`，`initialize` 后 `physical_id_of != 0` 且同组同 id |
| 环境变量强制回滚 | `MYLIB_RHI_CONTEXT_HOST=0/off/false/no` ⇒ `activate()` 返回失败，宿主保持未激活 | 失败 `message()` 含变量名 |

运行时切换：`deactivate()` 后新建回旧路径，**已创建的宿主上下文不受影响**（`host_rollback` 用例覆盖两态对照）。

### 5.2 并发与内存

- 槽位：`atomic<shared_ptr>` 快照读写，与并发 `create`/`set_context_provider` 无撕裂读（`host_slot` 用例做多线程并发 set/清空 × 并发 create 回归）。
- 物理池与 GL 绑定声明表：`g_host_mutex` 串行；`logical_count`/`physical_count`/`ref_count_of` 均锁内读。
- 违规/共存计数：`std::atomic<uint64_t>` relaxed，无锁读。
- 宿主对象状态：`m_joined`（已加入物理池）与 `m_physical_id` 为 `std::atomic`（质量门修复项），乱序析构/并发 initialize 下不读到撕裂值。

### 5.3 GL 单上下文线程独占

GLFW/WGL 规则：一个 GL 上下文同一时刻只能绑定一个线程（驱动级依据见 §6 GL-③）。

- 宿主在 `make_current_on_thread()` / `initialize()` 处**登记**绑定线程；他线程抢占时返回 `false` 并累计 `gl_thread_violation_count()`，**不静默窃取**。
- 线程交接经 `release_gl_claim()` 显式释放（上下文 `shutdown` 自动释放）。
- 纪律只覆盖**经宿主的入口**；调用方绕开宿主直接 `glfwMakeContextCurrent` 属越过契约，宿主不追捕。

### 5.4 【重要】GL 共存约束（宿主激活期纪律）

宿主激活期间，**禁止创建/销毁任何未走宿主（`context_provider`）的无窗口 GL 上下文**（旧路径 `rhi::opengl::gl_context` 直造 / registry 直造）：其析构在 `m_owns_window` 时调用 `glfwTerminate()`，会**连坐销毁宿主 share group 的全部窗口**（组根 + 全部成员），此后宿主 GL 操作即 use-after-free 崩溃、共享对象全部丢失。

- 时序要求：旧路径 GL 上下文的创建与销毁必须整体落在 `activate()` 之前或 `deactivate()` 之后（进程级错峰）；`activate()` 成功时一次性打印本约束提示（`call_once`）。
- 观测面（累计于 `coexist_warning_count()`，能力边界）：
  1. 钩子 `host_provide` 内经工厂的 GL registry 直造（仅当本构建宿主未接管 GL 时可达）⇒ 计数 + `_war`；
  2. 宿主 GL `initialize` 登记点检测到当前线程绑定**非宿主窗口** ⇒ 计数 + `_war`；
  3. 绕开工厂直造且不绑定当前线程的旧路径 GL 上下文（`gl_context.h` / `backend_registry.h` 为禁改文件，无法挂钩）**不可观测**——仅受本节约束约束，不在计数覆盖内。
- 计数只观测不阻断：出现非零即表示进程内已发生共存风险，须按上文时序要求排查。

### 5.5 边界行为

| 输入/状态 | 实际行为 |
|---|---|
| `physical_id_of(nullptr)` / `is_hosted(nullptr)` / `ref_count_of(nullptr)` | 0 / false / 0 |
| `physical_id_of` 传宿主对象但未 `initialize` | 0（未加入物理池）；对象判别用 `is_hosted` |
| `physical_id_of` 传旧路径（registry 直造）对象 | 0 |
| 环境变量回滚值下 `activate()` | 返回 `failure(unavailable)`，宿主保持未激活 |
| 本构建未接管 GL（缺 GLFW / 未构建 opengl 后端）时激活并 `create(opengl)` | 提供器退回 registry 旧路径直造，**同时共存计数 +1 并打 `_war`** |
| 提供器不接管的后端（vulkan/webui 等） | 等价旧路径直造，行为不变 |
| `release_gl_claim` 各失败分支 | 见 §4.3.3 表，不抛异常 |
| `context_factory::create` 遇未注册后端 | 仍抛 `rhi_error`（① 注册检查先于钩子，语义与旧路径逐字一致） |

> ⚠️ 宿主不校验调用时序（activate/deactivate 与并发 create 的语义口径见 §4.1.2）；共存约束属契约而非强制检查，违反的第 ③ 类路径无法被观测。

## 6. spike 实测结论

`tests/engine/test_context_spike.cpp` 用原始 API（GLFW / D3D12）在本机驱动上实测，结论固化为可重复执行的测试，是宿主层设计选型的证据（断言取自驱动真值查询 `glIsTexture` / HRESULT / 指针与 LUID 比较，不取自被测方内部状态）：

| 探针 | 实测结论 | 对宿主设计的意义 |
|---|---|---|
| GL-① `spike_gl.independent_contexts_do_not_share_objects` | 两个互不共享的 GL 上下文：A 创建的纹理对象在 B 中不可见（`glIsTexture` 为 false） | 独立上下文 = 双份物理资源，必须 share group 归并 |
| GL-② `spike_gl.share_group_shares_texture_and_program` | B 以 A 为 share 创建：A 的纹理/程序对象在 B 中可见 | 物理共享形态 = 同适配器 share group（`glShareGroup` 组根=首逻辑） |
| GL-③ `spike_gl.context_is_exclusive_to_one_thread` | A 绑定主线程时，他线程 `glfwMakeContextCurrent` 抢占失败 | 宿主独占纪律的驱动级依据（§5.3：抢占拒绝 + 违规计数） |
| DX12-① `spike_dx12.dual_devices_are_distinct_objects_on_same_adapter` | 两次 `D3D12CreateDevice` 均 S_OK、`GetAdapterLuid` 同值（本机 LUID 115662）；本机实测返回同一缓存对象（「双 device = 双份物理资源」的论断在本机不成立，以输出固化）；`ID3D12Device` QI→`IDXGIDevice` 返回 `E_NOINTERFACE` | 归并判据**必须**用 `ID3D12Device::GetAdapterLuid()`——「QI DXGI 链反查适配器」在 D3D12 上不成立 |
| DX12-② `spike_dx12.single_device_supports_dual_swapchains` | 单 device + 双队列 + 双隐藏窗口：两条交换链均创建成功（S_OK） | 「单 device 多呈现目标」可行 ⇒ 宿主 DX12 归并形态依据 |

环境不可用（远程/虚拟屏无 GL ICD、无 D3D 设备）时用例提前返回记「真空跑」，`main` 末尾打印自描述汇总行（N>0 ⇒ 对应 PASSED 不计覆盖）。

## 7. 测试清单

| 目标（`tests/engine/`） | 用例数 | 覆盖 |
|---|---|---|
| `test_coordinate` | 12 | r1 坐标层（glm 缺失时 WARNING 跳过配置，r2 目标不受 glm 门禁影响） |
| `test_context_spike` | 5 | §6 五探针：GL 独立/共享/线程独占 + DX12 双 device/双交换链 |
| `test_context_host` | 9 | 见下 |

`test_context_host` 九用例（对照 r2 交付物 4）：

| 用例 | 覆盖点 |
|---|---|
| `host_merge.dx12_two_logicals_share_one_device` | 激活后既有工厂两次 create 归并同一物理设备（逻辑句柄不同、`ID3D12Device` 同指针、`dynamic_cast<dx12_context*>` 透明） |
| `host_refcount.dynamic_growth_and_destruction_order` | 引用计数动态增减（中途退出/再加入）与乱序析构安全（未 shutdown 直接析构走宿主防御路径） |
| `host_submit.multithreaded_concurrent_submit_stress` | 激活态双逻辑上下文并存 + 4 线程并发提交压测与逻辑隔离（`gl_submitter` 软通道，不绑定上下文） |
| `host_rollback.inactive_matches_legacy_and_runtime_switch` | 未激活=旧行为（非宿主对象）；激活即宿主对象；运行时 `deactivate` 回滚（已创建者不受影响）；环境变量强制回滚拒绝激活 |
| `host_gl_thread.exclusivity_violation_detected` | GL 线程独占：他线程抢占被拒 + 违规计数；显式交接（释放声明 + 解绑）后他线程可绑定；无声明释放走失败分支 |
| `host_merge.gl_two_logicals_share_group_objects` | 两次 create(opengl) 归并同一 share group（物理 id 相同），逻辑 2 上下得同一纹理（`glIsTexture` 实证共享） |
| `host_slot.concurrent_provider_toggle_and_create_safe`（P1-① 槽竞态回归） | 多线程并发 set/清空提供器 × 并发 `create`：无崩溃且每个产物行为可判定（后端类型一致、宿主判别与归并记账自洽、收尾归零） |
| `host_merge.dx12_second_logical_swapchain_via_factory_backfill`（P2-⑤） | 第二逻辑上下文（`initialize_with_device` 加入共享设备、无 DXGI 工厂）建交换链：`create_swap_chain` 必经「按需补齐工厂」防御分支，双隐藏窗口双交换链走通 |
| `host_submit.hosted_dx12_hw_channel_multithreaded_batch_stress`（P2-⑥） | 经宿主提供的提交通道压测：宿主两条 DX12 逻辑上下文自建三硬件队列（`dx12_submitter` 直绑宿主上下文），4 线程 × 200 批 = 800 批 |

验收口径：

- ctest `tests/engine` **3/3 全过**（r2 时点：坐标 12 + spike 5 + 宿主 9）；rhi 冒烟 `test_rhi_register_fallback` / `test_rhi_opengl` 通过。**r3/r4 后扩为 5/5**（+ `test_ui_canvas_bridge` 3 + `test_engine_runtime` 9，见 [../README.md §9](../README.md)），r2 用例全部回归通过。
- 真空跑口径：环境不可用（无 D3D12 设备 / 无 GL ICD）⇒ 用例提前清理返回记「真空跑」，`main` 末尾打印自描述汇总行，判覆盖必须连汇总一起读。
- 用例间互不串扰：每条用例自带 activate/deactivate 生命周期，结束态恒为「宿主未激活、物理池排空、逻辑计数归零」。
- 质量门 PASS-with-fixes 已修：槽原子化（`atomic<shared_ptr>`）、`glfwTerminate` 共存路径防御与告警、失败路径悬空停放方案、`m_joined`/`m_physical_id` 原子化。

## 8. 常见问题

**激活宿主要改现有调用方代码吗？** 不用。钩子只在 `context.h` 工厂内做 4 行空判，`ui`/`CV`/`AI`/`tests` 仍调原来的 `rhi::create_context` / `context_factory::create`；返回对象 IS-A 具体后端，既有 `dynamic_cast` 与非虚方法照常。

**怎么回滚？** 三方式：① 运行时 `contextHost::deactivate()`（已创建者不受影响）；② 部署级环境变量 `MYLIB_RHI_CONTEXT_HOST=0`（`off`/`false`/`no` 同效，大小写不敏感）使 `activate()` 拒绝激活；③ 从不调用 `activate()`（默认即旧路径，逐位一致）。

**`activate()` 之前创建的上下文会被归并吗？** 不会。激活只影响「此后创建」，不迁移既有上下文。

**宿主激活期还能建旧路径的无窗口 GL 上下文吗？** 不能。旧路径 `gl_context` 析构会 `glfwTerminate()` 连坐销毁宿主 share group 全部窗口（§5.4）；此类操作须整体落在 `activate()` 之前或 `deactivate()` 之后。

**`physical_id_of` 返回 0 是 bug 吗？** 先看 `is_hosted`：宿主对象仅在 `initialize()` 成功后才有 id；非宿主（旧路径）对象恒 0。两者判别目的不同（§4.2 提示）。

**为什么 DX12 归并判据用 `GetAdapterLuid` 而不是 QI DXGI？** spike 实测 `ID3D12Device` QI→`IDXGIDevice` 返回 `E_NOINTERFACE`，DXGI 链反查适配器在 D3D12 上不成立（§6 DX12-①）；`ID3D12Device::GetAdapterLuid()` 是直读正解。

**本构建没有 GLFW 时激活会怎样？** 宿主不接管 GL（`USE_GLFW` 未定义）：`create(opengl)` 经提供器退回 registry 旧路径直造，同时共存计数 +1 打 `_war` 提示——这是观测面 ①，不是错误。
