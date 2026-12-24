# tensorboard_logger 模块手册

> 模块文件：`include/message/tensorboard_logger.hpp`（声明 + 全部实现内联在头文件中，无对应 `.cpp`）
> 职责：写 TensorBoard 兼容事件文件（`events.out.tfevents.*`，TFRecord + 简易 protobuf 风格编码），记录标量/直方图指标，支持多实验管理与 JSON 导出。
> 相关：[README.md](./README.md) · [print.md](./print.md)（启动/失败日志输出）

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：只负责"训练指标 → 事件文件"，不做可视化；文件命名遵循 `events.out.tfevents.{时间戳}.{主机}.{pid}` 约定，TensorBoard 可直接 `--logdir` 加载。
- 设计要点：
  1. TFRecord 帧格式：`u64 长度 + CRC32C(长度) + 数据 + CRC32C(数据)`（CRC32C 多项式 `0x82F63B78`，查表实现）。
  2. Event/Summary 用手写 varint + fixed 编码模拟 protobuf 字段（wall_time=field1、step=field2、summary=field4）。
  3. 标量记录同时存内存（`records_`）与落盘；支持回调实时监控、JSON 导出。

## 2. 引入方式与依赖

```cpp
#include "message/tensorboard_logger.hpp"
```

内部引入：`print.hpp` 与 `<string>/<vector>/<map>/<fstream>/<sstream>/<chrono>/<ctime>/<iomanip>/<mutex>/<cstdint>/<cstring>/<algorithm>/<filesystem>`。Windows 主机名/PID API（`GetComputerNameA`/`GetCurrentProcessId`）经 `print.hpp → console.hpp` 间接引入 `<windows.h>`；非 Windows 用 `<unistd.h>` 的 `gethostname`/`getpid`（同路径间接引入）。header-only，链接 `message` 基础库。

## 3. 类型定义

### 3.1 `class crc32c_calculator`

| 接口 | 说明 |
|---|---|
| `static uint32_t calculate(const void* data, size_t length)` | CRC32C（Castagnoli，反射多项式 `0x82F63B78`）；内部单例 + 256 项查表，`init ^ 0xFFFFFFFF` 收尾 |

### 3.2 `enum class summary_value_type`

| 取值 | 含义 |
|---|---|
| `SIMPLE = 0` | 简单值 |
| `SCALAR = 1` | 标量 |
| `HISTOGRAM = 2` | 直方图 |
| `IMAGE = 3` | 图像（仅定义，未实现写入） |
| `TENSOR = 4` | 张量（仅定义，未实现写入） |

### 3.3 结构体

| 结构 | 字段 | 说明 |
|---|---|---|
| `scalar_record` | `tag`、`value(float)`、`step(int64_t)`、`timestamp` | 一条标量记录 |
| `histogram_bucket` | `min_value`、`max_value`、`count(double)` | 一个桶 |
| `histogram_record` | `tag`、`buckets`、`step`、`timestamp`、`num(int)` | 直方图记录，`num` = 样本总数 |

## 4. API 参考

### 4.1 `class MES::tensorboard_logger`

```cpp
explicit tensorboard_logger(const std::string& log_dir = "./logs",
                            const std::string& experiment_name = "experiment");
~tensorboard_logger();                       // 调 close()
// 不可拷贝；可移动（移动后源对象 is_open_=false）

void add_scalar(const std::string& tag, float value, int64_t step = -1);
void add_scalars(const std::map<std::string, float>& scalars, int64_t step = -1);
void add_histogram(const std::string& tag, const std::vector<float>& data,
                   int num_bins = 30, int64_t step = -1);
void add_training_metrics(float loss, float accuracy, float learning_rate,
                          float val_loss = -1.0f, float val_accuracy = -1.0f,
                          int64_t step = -1);
void add_weights_histogram(const std::string& name,
                           const std::vector<float>& weights,
                           const std::vector<float>& biases, int64_t step = -1);
void flush();
void close();
int64_t get_current_step() const;
void set_step(int64_t step);
int64_t increment_step();
std::string get_log_dir() const;
std::string get_experiment_name() const;
std::map<std::string, std::vector<scalar_record>> get_all_scalars() const;
std::vector<scalar_record> get_scalars(const std::string& tag) const;
using scalar_callback_t = std::function<void(const std::string&, float, int64_t)>;
void set_scalar_callback(scalar_callback_t callback);
std::string to_json() const;
```

| 函数 | 参数 | 成功/失败与流程 |
|---|---|---|
| 构造 | `log_dir`、`experiment_name` | `create_writer()`：建目录 → 拼文件名 `events.out.tfevents.{unix秒}.{hostname}.{pid}` → 二进制 append 打开；成功打两条 `_inf`（文件路径与 `tensorboard --logdir=` 提示），失败打 `_war`，异常打 `_err`；`is_open_` 置位 |
| `add_scalar` | `tag`、`value`、`step`（-1=自动 `step_++`） | 加锁 → 存 `records_` → `write_scalar_event`（写 TFRecord）→ 触发 `scalar_callback_` |
| `add_scalars` | `{tag: value}`、`step` | `step<0` 时取当前 `step_`；逐条 `add_scalar(tag,value,step)`（同一步号）；**显式 step ≥ 0 时收尾 `step_ = step + 1`** |
| `add_histogram` | `data`、`num_bins`、`step` | `data` 为空直接返回（不写事件）；`min==max` 时 `max=min+1`；按等宽分桶，最后一个桶额外并入 `val == data_max` 的样本 → 写直方图事件 |
| `add_training_metrics` | loss/acc/lr，可选 val_* | 组装 `{"loss","accuracy","learning_rate"}`（val ≥ 0 才加）→ `add_scalars` |
| `add_weights_histogram` | name、weights、biases | 等价 `add_histogram(name+"/weights",…)` + `name+"/biases"` |
| `flush` | — | 加锁后 `file_stream_->flush()` |
| `close` | — | ⚠️ 见 §5：加锁后调用 `flush()`（递归锁） |
| `to_json` | — | 导出 `{experiment, log_dir, scalars:{tag:[{step,value,time}]}}`（时间 `%Y-%m-%d %H:%M:%S`） |

### 4.2 `class MES::tensorboard_manager`（单例）

| 接口 | 说明 |
|---|---|
| `static tensorboard_manager& instance()` | 函数内静态单例 |
| `tensorboard_logger& get_logger(const std::string& experiment_name = "default", const std::string& log_dir = "./logs")` | 按实验名取/建 logger（首次建时用传入 `log_dir`） |
| `void close_all()` | 逐个 `close()` 并清空表 |

### 4.3 便捷函数

```cpp
inline void log_scalar(const std::string& tag, float value, int64_t step = -1,
                       const std::string& experiment = "default");
inline void log_training_metrics(float loss, float accuracy, float learning_rate,
                                 float val_loss = -1.0f, float val_accuracy = -1.0f,
                                 int64_t step = -1, const std::string& experiment = "default");
```

等价 `tensorboard_manager::instance().get_logger(experiment).add_…`。

## 5. 行为详解

### 5.1 编码细节

| 事项 | 事实 |
|---|---|
| Event 编码 | field1 `wall_time`（tag `0x09`，**按 `time_t` 整数的 8 字节原样写**）、field2 `step`（varint）、field4 `summary`（length-delimited） |
| Summary 标量 | `Summary.Value{tag(field1), simple_value(field2/fixed32)}` |
| Summary 直方图 | `HistogramProto`：min/max/num/sum/sum_squares + `bucket_limit`（各桶 max）+ `bucket`（各桶 count） |
| TFRecord | `u64 length + crc32c(length) + payload + crc32c(payload)`，小端 |

### 5.2 错误与并发

| 失败点 | 行为 |
|---|---|
| 事件文件创建失败 | `is_open_ = false`；后续 `write_tf_record` 检查 `is_open()` 直接 return（**静默不写**），`add_scalar` 仍会更新 `records_` 与回调 |
| `add_histogram` 空数据 | 静默返回，无事件、无记录 |
| `close()` 递归锁 | ⚠️ `close()` 持 `writer_mutex_` 后调用 `flush()`，而 `flush()` 再锁同一非递归 `writer_mutex_`——同线程递归加锁是未定义行为（典型表现：析构时死锁）。当前源码即如此，调用方**避免显式 `close()`/析构前自行 `flush()`**（见待确认清单） |
| 读接口无锁 | `get_all_scalars`/`get_scalars`/`to_json` 不加 `writer_mutex_`，与 `add_scalar` 并发时读到的是竞态快照 |
| 线程安全范围 | `add_*`/`flush`/`close` 有锁；`step_`、`is_open_` 为 atomic |

## 6. 完整示例

```cpp
#include "message/tensorboard_logger.hpp"

int main() {
    // ① 按实验名取 logger（首次自动创建事件文件）
    auto& lg = MES::tensorboard_manager::instance().get_logger("exp1", "./logs");
    lg.set_scalar_callback([](const std::string& tag, float v, int64_t s) {
        // 实时监控（不在此调用 close）
    });

    // ② 逐条标量（step 自动递增）
    for (int step = 0; step < 3; ++step) {
        lg.add_scalar("loss", 1.0f / (step + 1));
    }

    // ③ 直方图 + 汇总指标
    lg.add_histogram("conv1/weights", {0.1f, -0.2f, 0.3f}, 3);
    lg.add_training_metrics(0.5f, 0.9f, 0.001f, 0.6f, 0.88f, 10);

    lg.flush();          // ④ 刷盘（close 存在递归锁问题，先 flush 更稳）
}
```

## 7. 常见问题

**`close()` 会不会死锁？**
结论：会。`close()` 在持有 `writer_mutex_` 时调用 `flush()`，`flush()` 又对同一 `std::mutex` 加锁，同线程递归加锁是 UB（Windows SRWLOCK 表现为死锁）。当前安全做法：只用 `flush()`，让析构前先手动 `flush()` 并避免触发 `close()`；修复需拆出无锁的 `flush_locked()`。已列入待确认清单。
