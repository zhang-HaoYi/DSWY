# progress_bar 模块手册

> 模块文件：`include/message/progress_bar.hpp`（声明 + 全部实现内联在头文件中，无对应 `.cpp`）
> 职责：单行控制台进度条组件，支持 ETA、samples/s 速度、刷新频率控制与复用重置。
> 相关：[README.md](./README.md) · [print.md](./print.md)（首行输出）· [console.md](./console.md)（输出锁与光标）

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：只画"一行进度条"并原位刷新；不做多进度条布局（用 `print_at` + 多实例拼）。
- 设计要点：
  1. 构造时用 `print(_inf, …)` 打出首行，记录返回的行号 `cursor_count`，此后 `set_cursor_pos(cursor_count,0)` 原位覆盖。
  2. 绘制/更新全部用 `get_console().get_mutex().try_lock()`，拿不到锁就跳过本次刷新，不阻塞业务线程。
  3. 析构时若 `auto_finish` 且未 finish，自动补一条 100% 完成行。

## 2. 引入方式与依赖

```cpp
#include "message/progress_bar.hpp"
```

内部引入：`print.hpp`（连带 console/ansi/fmt）与 `<cmath>/<string>/<algorithm>/<chrono>/<atomic>`。header-only，链接 `message` 基础库。

## 3. 类型定义

### `class MES::ProgressBar`

私有成员（关键）：

| 字段 | 类型 | 说明 |
|---|---|---|
| `total_num` | `unsigned int` | 总步数 |
| `cursor_count` | `unsigned int` | 首行行号（`print` 返回值；try_lock 失败时为 0） |
| `progress` | `std::atomic<int>` | 当前百分比 0–100 |
| `min_refresh_interval` | `int` | 最小刷新间隔（毫秒，默认 100） |
| `start_time_` / `last_update_time_` | `steady_clock::time_point` | 速度/ETA 基准 |
| `auto_finish` / `finished` | `std::atomic<bool>` | 自动收尾/已结束 |
| `samples_processed_` | `std::atomic<unsigned long long>` | 累计样本数（速度分子） |
| `total_samples_` | `unsigned int` | 总样本数（仅记录，不参与 ETA） |

## 4. API 参考

```cpp
ProgressBar(std::string test_name, unsigned int total_num, std::string txt = " ");
~ProgressBar();   // 未 finish 且 auto_finish 时调 finish(true)

void update(unsigned int new_num, std::string txt = " ");
void update(unsigned int new_num, unsigned int batch_samples, std::string txt = " ");
void update_with_samples(unsigned int new_num, unsigned int batch_samples,
                         unsigned int total_samples, std::string txt = " ");
void finish(bool is_internal = false);
void set_auto_finish(bool enable);
void set_min_refresh_interval(int interval);
double get_speed() const;
double get_eta() const;
void set_total_samples(unsigned int total);
void reset(unsigned int new_total_num = 0);
```

| 函数 | 行为 |
|---|---|
| 构造 | try_lock 成功则 `print(_inf, "[name] " + bar(0%))` 并记下行号；失败 `cursor_count=0` 且不输出 |
| `update(new_num, txt)` | 把 `new_num` 换算成百分比（四舍五入）；**百分比变化**且（到 100% 或距上次刷新 ≥ `min_refresh_interval`）才重绘 |
| `update(new_num, batch_samples, …)` | `samples_processed_ += batch_samples` 后转调上一个 `update`（⚠️ `total_samples_` 累加而非设置） |
| `update_with_samples(…)` | `samples_processed_ += batch_samples`，`total_samples_ = total_samples` 后转调 `update` |
| `finish(is_internal)` | 幂等（`finished` 后直接返回）。`is_internal=false`：加锁后 `update(total_num)`；`true`：try_lock 直接画 100% 行 |
| `get_speed()` | `samples_processed_ / 耗时秒`；耗时 < 10 ms 返回 `0.0` |
| `get_eta()` | `剩余步数 / speed`；`speed<=0` 返回 `0.0`。剩余步数 = `total_num - progress*total_num/100` |
| `set_min_refresh_interval(n)` | 仅 `n>0` 生效 |
| `reset(new_total_num)` | `new_total_num>0` 时更新总数；清零进度/样本/finished 并重置两个时钟 |

进度条文本（私有 `get_progress_bar`）：`"NN% [" + '='*done + '-'*rest + "]"`，0<进度<100 时追加 ` | ETA: …`（>1h 显示 `Xh Ym`、>60s 显示 `Xm Ys`、否则 `Xs`）与速度（≥1 显示 `N samples/s`，<1 显示 `N s/sample`）；100% 时追加 ` | Total: …`，整行套 `ansi::green` 并加"完成"。

## 5. 行为详解

| 事项 | 事实 |
|---|---|
| 并发 | 多线程可调 `update`（`progress` 为 atomic）；绘制靠 try_lock，拿不到锁**本次刷新直接丢失** |
| `total_num == 0` | ⚠️ `update` 里 `new_num / total_num` 浮点除零 → 百分比是 inf/NaN，`static_cast<int>` 行为未定义；使用前保证总数 > 0 |
| ETA 的单位口径 | ⚠️ 速度分子是 **samples**（`samples_processed_`），分母剩余量是**步数**；没用带样本的 `update` 时 speed=0，ETA 恒 0 |
| `cursor_count == 0`（构造时锁竞争失败） | 后续 `update` 会画到行 0（`set_cursor_pos(0,0)`），可能覆盖已有输出 |
| 析构抛异常 | 构造/`finish` 的输出都在 try/catch(...) 内，析构不抛 |

## 6. 完整示例

```cpp
#include "message/progress_bar.hpp"

int main() {
    MES::ProgressBar bar("训练", 100);        // ① 首行 0%
    for (unsigned i = 1; i <= 100; ++i) {
        bar.update_with_samples(i, 32, 3200); // ② 步数 + 本批样本 + 总样本
    }
    bar.finish();                             // ③ 画 100% + Total
}
```

预期输出（单行原位刷新，示意最终态）：

```text
[训练] 100% [==================================================] | Total: 3s完成
```

## 7. 常见问题

**速度/ETA 为什么一直是 0？**
结论：`get_speed()` 只统计 `samples_processed_`，只有带 `batch_samples` 的 `update` 重载或 `update_with_samples` 会累加它；纯 `update(new_num)` 调用下 speed=0、ETA=0。正确写法见 §6。

**进度条和普通 print 混用会串行吗？**
结论：两者共用 `get_console().get_mutex()`，print 会插行并把 `cursor_count` 之下推，进度条仍按原行号覆盖，可能错位；建议在进度条存活期间不要穿插 `print`，或先 `finish()`。
