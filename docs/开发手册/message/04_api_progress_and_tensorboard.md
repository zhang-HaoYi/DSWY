# 进度条与 TensorBoard 日志

## 1. progress_bar — 终端进度条

**文件**: `include/message/progress_bar.hpp`  
**命名空间**: `message`  
**类型**: 类

### 设计目标

在终端渲染进度条，支持自定义格式、颜色、分辨率。用于长时间操作（训练、下载、批量处理）的可视化反馈。

### API

```cpp
class progress_bar {
public:
    // 进度条样式
    enum class style {
        filled,     // [████████░░░░] 100%   — 填充方块
        arrow,      // [>>>>>>>>>>>>] 100%   — 箭头
        braille,    // ⡿⠿⠿⠿⠿⠿     — Braille 图案（不推荐）
        spinner     // ◐ ◓ ◑ ◒        — 不确定进度（无限旋转）
    };

    progress_bar() = default;
    ~progress_bar();

    // 配置
    void set_total(int64_t total);
    void set_style(style s);
    void set_width(int chars);           // 进度条宽度（默认 40）
    void set_color(std::string_view ansi_color);  // ANSI 颜色序列
    void set_show_percentage(bool show);
    void set_show_time(bool show);       // 显示已用/剩余时间

    // 更新
    void update(int64_t current);
    void set_message(std::string_view msg);  // 尾部附加消息
    void tick();                         // 无参数步进（用于 spinner）

    // 完成
    void finish();                       // 完成渲染并换行
    bool is_finished() const;

    // 查询
    int64_t current() const;
    int64_t total() const;
    double  percentage() const;          // [0.0, 100.0]
    std::chrono::seconds elapsed() const;
    std::chrono::seconds eta() const;    // 预计剩余时间

private:
    int64_t current_ = 0;
    int64_t total_   = 100;
    style   style_   = style::filled;
    int     width_   = 40;
    bool    finished_ = false;
    std::string message_;
    std::string color_;
    bool    show_pct_ = true;
    bool    show_time_ = true;
    std::chrono::steady_clock::time_point start_time_;
};
```

### 格式输出

```
默认格式 (filled + 百分比):
  [████████████████████░░░░░░░░░░░░░░]  65%

带时间:
  [████████████████████░░░░░░░░░░░░░░]  65%  1:23/0:45

带消息:
  [████████████████████░░░░░░░░░░░░░░]  65%  Epoch 7/10

Spinner 模式:
  ◐  Processing...

更新动画使用 ANSI 转义序列光标上移 (`\033[A`) 重写当前行，
通过 `std::cout.flush()` 强制刷新。
```

### 使用示例

```cpp
#include "message/progress_bar.hpp"
#include <thread>

void train_model() {
    message::progress_bar bar;
    bar.set_total(1000);
    bar.set_width(50);
    bar.set_style(message::progress_bar::style::filled);
    bar.set_color(ansi::cyan);
    bar.set_show_time(true);

    for (int i = 0; i <= 1000; ++i) {
        bar.update(i);
        bar.set_message("Epoch 7");
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    bar.finish();
}
```

### 实现细节

```
update(current):
  1. 检查阈值：跳过更新频率过高的帧（默认 > 50ms 间隔）
  2. 计算百分比：current_ / total_ * 100.0
  3. 计算填充字符数：static_cast<int>(width_ * percentage / 100.0)
  4. 构造 ANSI 字符串：
     - 回退一行 \033[A（若非第一帧）
     - 清除当前行 \033[K
     - 输出颜色序列 + 左括号 + 填充块 + 背景块 + 右括号
     - 输出百分比 + 时间 + 消息 + reset
  5. std::cout << 构造的字符串 << std::flush

finish():
  1. 若已完成则跳过
  2. 输出 100% 完成行
  3. 输出换行符
  4. 设置 finished_ = true
```

### 线程安全

**非线程安全**。多线程同时调用 `update()` 需要外部同步。典型用法是在单个"工作线程"中驱动进度条，在 UI 线程中不操作。

---

## 2. tensorboard_logger — TensorBoard 事件日志

**文件**: `include/message/tensorboard_logger.hpp`  
**命名空间**: `message`  
**类型**: 类  

**编译需求**: `MESSAGE_ENABLE_TENSORBOARD` 宏 + protobuf 依赖

### 设计目标

生成 TensorBoard 兼容的事件文件（`events.out.tfevents.*`），记录训练过程中的标量、直方图等指标。使训练可视化无需切换工具。

### API

```cpp
class tensorboard_logger {
public:
    enum class compression { none, gzip };

    // 构造 — 创建事件文件
    tensorboard_logger(std::filesystem::path logdir,
                       compression comp = compression::none);

    ~tensorboard_logger();

    // --- 写入 API ---

    // 标量: 记录单个值随时间的变化
    void add_scalar(std::string_view tag,
                    int64_t step,
                    float value,
                    std::optional<std::string> description = std::nullopt);

    // 直方图: 记录值分布
    void add_histogram(std::string_view tag,
                       int64_t step,
                       std::span<const float> data,
                       int num_buckets = 0);  // 0=自动

    // 图像: 记录图像作为摘要（可选）
    void add_image(std::string_view tag,
                   int64_t step,
                   int width, int height,
                   std::span<const uint8_t> rgb_data);

    // 文本: 记录文本摘要
    void add_text(std::string_view tag,
                  int64_t step,
                  std::string_view text);

    // --- 控制 ---

    void flush();       // 刷新到磁盘
    void close();       // 关闭事件文件

    // --- 查询 ---

    std::filesystem::path logdir() const;
    int64_t global_step() const;

private:
    std::ofstream event_file_;
    int64_t step_ = 0;
    // 内部序列化为 protobuf Summary 格式
    void write_summary(const tensorboard::Summary& summary);
};
```

### 事件文件格式

```
events.out.tfevents.{timestamp}.{hostname}.{pid}
  ── 内容: 序列化的 Summary protobuf
    Summary {
      repeated Summary.Value value {
        tag: string
        simple_value: float  (scalar)
        // 或
        histo: HistogramProto { ... }
        // 或
        image: ImageProto { ... }
        // 或
        tensor: TensorProto { ... }
      }
    }
```

### 使用示例

```cpp
#include "message/tensorboard_logger.hpp"

message::tensorboard_logger tb("runs/experiment_001");

for (int step = 0; step < 1000; ++step) {
    float loss = compute_loss(step);
    float acc  = compute_accuracy(step);

    tb.add_scalar("loss/train", step, loss);
    tb.add_scalar("accuracy/train", step, acc);

    if (step % 100 == 0) {
        // 记录每 100 步的梯度分布
        auto gradients = get_gradients();
        tb.add_histogram("gradients", step, gradients);
    }

    tb.flush();  // 可选，确保不丢失
}
```

查看结果：
```bash
tensorboard --logdir runs/experiment_001
```

---

## 3. 与其他模块集成

### Core 输出 + 进度条

```cpp
message::println("开始训练...");

message::progress_bar bar;
bar.set_total(epochs);

for (int epoch = 0; epoch < epochs; ++epoch) {
    bar.update(epoch + 1);
    bar.set_message(fmt::format("Epoch {}/{}", epoch + 1, epochs));

    // 使用 print_colored 输出中途指标
    if (epoch % 10 == 0) {
        message::println(" epoch {}, loss: {:.4f}", epoch, current_loss);
    }
}
bar.finish();
```

### TensorBoard + print + log_archive

```cpp
message::log_archive_config log("training.log");
message::tensorboard_logger tb("runs/exp1");

for (int step = 0; step < 10000; ++step) {
    float loss = train_step();

    tb.add_scalar("loss", step, loss);
    log.write(std::format("step={} loss={}\n", step, loss));

    if (step % 100 == 0) {
        message::println("step {}/10000, loss={:.4f}", step, loss);
    }
}
```

### Node 子系统 + TensorBoard（跨进程指标收集）

```cpp
// 训练 worker 节点
void worker_node() {
    message::node::node_handle node("worker");
    auto pub = node.advertise<float>("metrics/loss");

    for (...) {
        float loss = train();
        pub->publish(loss);
    }
}

// 监控聚合节点
void monitor_node() {
    message::node::node_handle node("monitor");
    message::tensorboard_logger tb("runs/live");

    node.subscribe<float>("metrics/loss",
        [&tb](float loss) {
            static int step = 0;
            tb.add_scalar("loss/worker", step++, loss);
            tb.flush();
        });

    std::this_thread::sleep_until(some_stop_condition);
}
```
