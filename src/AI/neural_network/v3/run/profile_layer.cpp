// profile_layer.cpp - V3 执行器性能调试层实现（T2）
//
// 关闭态（MYLIB_V3_PROFILE == 0）：本文件整体被 `#if` 剔除 ⇒ 空 TU，不产出任何
// 符号/字符串（C1）。开启态见 profile_layer.h 的文件头说明。
//
// 退出期铁律（C3 / 用户硬裁定）：本文件**不包含 message 模块**，析构路径只调
// std::fopen / std::fwrite / std::fflush / std::fclose / stderr —— 绝不 print、不用
// MES::、也不用 std::cout / std::cerr（它们的静态析构与线程池/日志静态析构竞态，
// 历史已复现 0xC0000409 与 0xC00005）。文件句柄在 flush_now() 内显式关闭。

#include "AI/neural_network/v3/run/profile_layer.h"

#if MYLIB_V3_PROFILE

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <mutex>
#include <unordered_map>
#include <utility>

// ── T1 时间轴的可选挂接（三条前提同时成立才编译真实适配段）─────────────────
//   ① rhi 头存在（__has_include）；
//   ② 该头自身的开关 MYLIB_PERF_TIMELINE 为真 —— T1 的 C1 约定是「开关为 0 时整个
//      接口定义消失」，此时把我们的适配段编进去只会得到「rhi 不是命名空间」的编译
//      错误，故必须先看它的宏。T10 起该开关有三条来源（外部覆盖 / MYLIB_PERF_PROFILE
//      / 中立头的 MYLIB_DEBUG_PROFILE），所以「调试层开着 ⇒ 时间轴跟着编进来」；
//   ③ 之后在运行期还要 perf_timeline::available() 为真才真正挂接（无 DX12 设备时
//      为 false，如实报不可用）。
// 任一前提不满足 ⇒ attach_rhi_timeline() 返回 false（不假装可用），本层其余功能
// （CPU 侧四类证据）完全不受影响。
#if defined(__has_include)
#  if __has_include(<rhi/debug/perf_timeline.h>)
#    include <rhi/debug/perf_timeline.h>
#    if defined(MYLIB_PERF_TIMELINE) && MYLIB_PERF_TIMELINE
#      define MYLIB_V3_PROFILE_HAS_RHI_TIMELINE 1
#    endif
#  endif
#endif
namespace AI::neural_network::v3::profile {

// ════════════════════════════════════════════════════════════════════════════
// 冻结 schema（唯一定义点；字段名与顺序不得随手改）
// ════════════════════════════════════════════════════════════════════════════

const char* const k_schema_id = "v3-executor-profile/1";

const char* const k_row_fields[] = {
    "frame",        "node",         "op_key",           "backend",
    "path",         "wall_ms",      "peak_concurrency", "dispatched_tasks",
    "task_ms_mean", "task_ms_p50",  "task_ms_p90",      "upload_bytes",
    "download_bytes",
};
const std::size_t k_row_field_count = sizeof(k_row_fields) / sizeof(k_row_fields[0]);

const char* const k_frame_fields[] = {
    "frame", "frame_ms", "nodes", "dispatched_tasks", "upload_bytes", "download_bytes",
};
const std::size_t k_frame_field_count =
    sizeof(k_frame_fields) / sizeof(k_frame_fields[0]);

const char* const k_json_top_keys[] = {
    "schema", "row_fields", "frame_fields", "rows", "frames", "timeline",
};
const std::size_t k_json_top_key_count =
    sizeof(k_json_top_keys) / sizeof(k_json_top_keys[0]);

namespace {

// ── 小工具 ────────────────────────────────────────────────────────────────
constexpr std::int64_t k_ns_min = (std::numeric_limits<std::int64_t>::min)();
constexpr std::int64_t k_ns_max = (std::numeric_limits<std::int64_t>::max)();

std::int64_t steady_ns() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void atomic_min(std::atomic<std::int64_t>& a, std::int64_t v) noexcept {
    std::int64_t cur = a.load(std::memory_order_relaxed);
    while (v < cur && !a.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {
    }
}

void atomic_max(std::atomic<std::int64_t>& a, std::int64_t v) noexcept {
    std::int64_t cur = a.load(std::memory_order_relaxed);
    while (v > cur && !a.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {
    }
}

void atomic_max_int(std::atomic<int>& a, int v) noexcept {
    int cur = a.load(std::memory_order_relaxed);
    while (v > cur && !a.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {
    }
}

std::string fmt_u64(std::uint64_t v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%llu", static_cast<unsigned long long>(v));
    return std::string(buf);
}

std::string fmt_int(int v) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%d", v);
    return std::string(buf);
}

// 毫秒统一 6 位小数：CSV 与 JSON 用**同一个**函数 ⇒ 同名字段逐字符一致。
std::string fmt_ms(double v) {
    if (!std::isfinite(v) || v < 0.0) v = 0.0;
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.6f", v);
    return std::string(buf);
}

void append_json_string(std::string& out, const char* s) {
    out.push_back('"');
    for (const char* p = s; p && *p; ++p) {
        const unsigned char c = static_cast<unsigned char>(*p);
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x",
                                  static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    out.push_back('"');
}

void append_csv_field(std::string& out, const std::string& s) {
    bool quote = false;
    for (const char c : s) {
        if (c == ',' || c == '"' || c == '\n' || c == '\r') {
            quote = true;
            break;
        }
    }
    if (!quote) {
        out += s;
        return;
    }
    out.push_back('"');
    for (const char c : s) {
        if (c == '"') out.push_back('"');
        out.push_back(c);
    }
    out.push_back('"');
}

double percentile_nearest_rank(const std::vector<double>& sorted, double pct) {
    if (sorted.empty()) return 0.0;
    double rank = std::ceil(pct / 100.0 * static_cast<double>(sorted.size()));
    if (rank < 1.0) rank = 1.0;
    std::size_t idx = static_cast<std::size_t>(rank) - 1;
    if (idx >= sorted.size()) idx = sorted.size() - 1;
    return sorted[idx];
}

// ── 直接 I/O（退出期唯一允许的写通道；不用 ofstream / iostream）──────────────
bool write_file_raw(const std::string& path, const std::string& content) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = true;
    if (!content.empty()) {
        ok = std::fwrite(content.data(), 1, content.size(), f) == content.size();
    }
    if (std::fflush(f) != 0) ok = false;
    if (std::fclose(f) != 0) ok = false;
    return ok;
}

void write_stderr_raw(const std::string& text) noexcept {
    if (text.empty()) return;
    std::fwrite(text.data(), 1, text.size(), stderr);
    std::fflush(stderr);
}

// ── 传输累计（GPU 侧 note_upload/note_download 累加）────────────────────────
struct transfer_counter {
    std::atomic<std::uint64_t> up{0};
    std::atomic<std::uint64_t> down{0};
    std::atomic<std::uint64_t> uploads{0};
    std::atomic<std::uint64_t> downloads{0};
};
transfer_counter g_transfers;

// ── 时间轴挂接槽（无挂接 = 全部 no-op）─────────────────────────────────────
// T10 去锁（本层自己引入的争用点，不许留给后续轮）：
//
// 病灶：此前 begin_mark / end_mark 每个 GPU 节点各取一次全局 g_tl_mutex。挂接
// 之前 g_tl_attached 恒 false，那只是纯锁开销；一旦时间轴真挂上（T10 让
// MYLIB_PERF_TIMELINE 跟着调试层一起开），它就变成跨线程真争用点，而且是每节点
// 两次 —— 观测者效应足以改变被测对象本身。
//
// 新形态：
//   · 热路径（begin_mark / end_mark，每节点各一次）不加任何锁：只做一次
//     acquire 读，取出已发布的 sink 快照指针，然后直接调后端。快照在发布后不再
//     被改写（双缓冲：写入未发布的那个槽，再以 release 换指针）。
//   · 冷路径（挂接/摘除、可用性查询、backend 名、帧首帧尾）走 g_tl_publish_mutex。
//   · 标记账本 g_tl_marks 的追加从「每节点」降到「每帧一次」（end_frame 里
//     collect 之后整体追加），锁也随之只被每帧取一次，不再是逐节点争用。
//
// 语义没变：未挂接时所有入口仍是 no-op；挂接失败不假装可用。
std::mutex g_tl_publish_mutex;              // 只在挂接/摘除与冷路径查询时取
std::atomic<const timeline_sink*> g_tl_sink{nullptr};  // 热路径唯一读的对象
timeline_sink g_tl_sink_slot[2];            // 双缓冲：发布中的槽不被就地改写
int g_tl_sink_publish_index = 0;            // 受 g_tl_publish_mutex 保护
std::mutex g_tl_marks_mutex;                // 只护 g_tl_marks，每帧一次
std::vector<timeline_mark> g_tl_marks;

// ── CSV / JSON 单元格式化（两路共用 ⇒ 同名字段逐字符一致）──────────────────
// 逐算子 schema 里哪些列是数值（JSON 不加引号）：frame(0)/node(1) 数值；
// op_key(2)/backend(3)/path(4) 字符串；wall_ms(5) 起全数值。
bool row_field_is_numeric(std::size_t k) { return k == 0 || k == 1 || k >= 5; }

std::vector<std::string> cells_of(const op_row& r) {
    std::vector<std::string> c;
    c.reserve(k_row_field_count);
    c.push_back(fmt_u64(r.frame));
    c.push_back(fmt_int(r.node));
    c.push_back(r.op_key);
    c.push_back(r.backend);
    c.push_back(r.path);
    c.push_back(fmt_ms(r.wall_ms));
    c.push_back(fmt_int(r.peak_concurrency));
    c.push_back(fmt_int(r.dispatched_tasks));
    c.push_back(fmt_ms(r.task_ms_mean));
    c.push_back(fmt_ms(r.task_ms_p50));
    c.push_back(fmt_ms(r.task_ms_p90));
    c.push_back(fmt_u64(r.upload_bytes));
    c.push_back(fmt_u64(r.download_bytes));
    return c;
}

std::vector<std::string> cells_of(const frame_row& r) {
    std::vector<std::string> c;
    c.reserve(k_frame_field_count);
    c.push_back(fmt_u64(r.frame));
    c.push_back(fmt_ms(r.frame_ms));
    c.push_back(fmt_int(r.nodes));
    c.push_back(fmt_int(r.dispatched_tasks));
    c.push_back(fmt_u64(r.upload_bytes));
    c.push_back(fmt_u64(r.download_bytes));
    return c;
}

void append_csv_row(std::string& out, const std::vector<std::string>& c) {
    for (std::size_t i = 0; i < c.size(); ++i) {
        if (i) out.push_back(',');
        append_csv_field(out, c[i]);
    }
    out.push_back('\n');
}

}  // namespace

// ════════════════════════════════════════════════════════════════════════════
// 采样单元
// ════════════════════════════════════════════════════════════════════════════

// 一个 (帧, 节点) 的采样单元。生命周期：begin_node_* 建档 → 若干 task_scope 并发
// 进出 → end_node / end_node_frame 收口出行。热路径字段全为原子量（时长数组元素
// 互不相同 ⇒ 无同址竞争），不加互斥，避免观测者效应扭曲 task_ms。
struct node_sample {
    // 元数据：建档时写一次，之后只读
    std::uint64_t frame = 0;
    int node = -1;
    std::string op_key;
    std::string backend;
    std::string path;
    int dispatched = 0;

    // 并发度与跨度（真实采样，不估算）
    std::atomic<int> active{0};
    std::atomic<int> peak{0};
    std::atomic<std::int64_t> t_first{k_ns_max};
    std::atomic<std::int64_t> t_last{k_ns_min};

    // 每执行单元时长（ns）：容量 = dispatched，索引由 next 原子领取
    std::vector<std::int64_t> durs;
    std::atomic<std::size_t> next{0};

    // 传输增量（层全局计数在 begin/end 的差）
    std::uint64_t up_begin = 0;
    std::uint64_t down_begin = 0;

    // 收口幂等：每节点恰一行（多条完成回调路径共享同一采样单元）。
    std::atomic<bool> ended{false};
};

struct frame_ctx {
    std::uint64_t up_begin = 0;
    std::uint64_t down_begin = 0;
    int nodes = 0;
    int dispatched = 0;
    std::uint64_t up_bytes = 0;
    std::uint64_t down_bytes = 0;
};

namespace {
std::atomic<layer*> g_active{nullptr};
}

// ════════════════════════════════════════════════════════════════════════════
// 层实现
// ════════════════════════════════════════════════════════════════════════════

struct layer::impl {
    mutable std::mutex mu;
    std::string dir;
    std::atomic<bool> flushed{false};

    std::vector<op_row> rows;
    std::vector<frame_row> frames;
    std::unordered_map<std::uint64_t, frame_ctx> open_frames;
    // (帧, 节点) → 采样单元：执行器的完成回调只有 (seq,node) ⇒ 用它找回句柄。
    std::unordered_map<std::uint64_t, node_sample*> by_key;
    // 采样单元所有权：退出期**故意不释放**（见 ~layer 注释）。
    std::vector<std::unique_ptr<node_sample>> samples;

    static std::uint64_t key_of(std::uint64_t seq, int node) noexcept {
        return (seq << 20) | (static_cast<std::uint64_t>(node) & 0xFFFFF);
    }

    std::string join_path(const char* name) const {
        if (dir.empty()) return std::string(name);
        std::string p = dir;
        const char last = p.back();
        if (last != '/' && last != '\\') p.push_back('/');
        p += name;
        return p;
    }

    bool write_rows_csv(const std::string& path) const {
        std::string out;
        for (std::size_t i = 0; i < k_row_field_count; ++i) {
            if (i) out.push_back(',');
            append_csv_field(out, k_row_fields[i]);
        }
        out.push_back('\n');
        for (const op_row& r : rows) append_csv_row(out, cells_of(r));
        return write_file_raw(path, out);
    }

    bool write_frames_csv(const std::string& path) const {
        std::string out;
        for (std::size_t i = 0; i < k_frame_field_count; ++i) {
            if (i) out.push_back(',');
            append_csv_field(out, k_frame_fields[i]);
        }
        out.push_back('\n');
        for (const frame_row& r : frames) append_csv_row(out, cells_of(r));
        return write_file_raw(path, out);
    }

    bool write_json(const std::string& path, bool include_timeline) const {
        std::string out;
        out.reserve(8192 + rows.size() * 224 + frames.size() * 96);
        out += "{\n  ";
        // 键序 = k_json_top_keys（冻结）
        append_json_string(out, k_json_top_keys[0]);
        out += ": ";
        append_json_string(out, k_schema_id);

        out += ",\n  ";
        append_json_string(out, k_json_top_keys[1]);
        out += ": [";
        for (std::size_t i = 0; i < k_row_field_count; ++i) {
            if (i) out += ", ";
            append_json_string(out, k_row_fields[i]);
        }
        out += "]";

        out += ",\n  ";
        append_json_string(out, k_json_top_keys[2]);
        out += ": [";
        for (std::size_t i = 0; i < k_frame_field_count; ++i) {
            if (i) out += ", ";
            append_json_string(out, k_frame_fields[i]);
        }
        out += "]";

        out += ",\n  ";
        append_json_string(out, k_json_top_keys[3]);
        out += ": [\n";
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const std::vector<std::string> c = cells_of(rows[i]);
            out += "    {";
            for (std::size_t k = 0; k < c.size(); ++k) {
                if (k) out += ", ";
                append_json_string(out, k_row_fields[k]);
                out += ": ";
                if (row_field_is_numeric(k)) {
                    out += c[k];
                } else {
                    append_json_string(out, c[k].c_str());
                }
            }
            out += "}";
            if (i + 1 < rows.size()) out.push_back(',');
            out.push_back('\n');
        }
        out += "  ]";

        out += ",\n  ";
        append_json_string(out, k_json_top_keys[4]);
        out += ": [\n";
        for (std::size_t i = 0; i < frames.size(); ++i) {
            const std::vector<std::string> c = cells_of(frames[i]);
            out += "    {";
            for (std::size_t k = 0; k < c.size(); ++k) {
                if (k) out += ", ";
                append_json_string(out, k_frame_fields[k]);
                out += ": ";
                out += c[k];  // 帧级行全为数值
            }
            out += "}";
            if (i + 1 < frames.size()) out.push_back(',');
            out.push_back('\n');
        }
        out += "  ]";

        out += ",\n  ";
        append_json_string(out, k_json_top_keys[5]);
        out += ": [";
        // P7 修复轮：退出期（include_timeline == false）跳过 timeline 段的加锁读。
        // 理由见 ~layer / flush_now 的注释：锁对象是本 TU 的命名空间级 static，退出期
        // 跨 TU 析构顺序未定义，此时再加锁可能与已析构的互斥量竞争；而退出期已无并发
        // 的 timeline 写者（采样在 active 摘除后停止），故直接 readonly 遍历安全。
        // 显式 flush_now（进程内、还在跑）仍走持锁路径。
        // T10：锁对象从全局 g_tl_mutex 换成只护账本的 g_tl_marks_mutex（写侧同样是
        // 每帧一次，不再是逐节点），退出期跳锁的口径与理由一字未变。
        {
            std::unique_lock<std::mutex> lk(g_tl_marks_mutex, std::defer_lock);
            if (include_timeline) lk.lock();
            for (std::size_t i = 0; i < g_tl_marks.size(); ++i) {
                if (i) out += ", ";
                out += "{\"label\": ";
                append_json_string(out, g_tl_marks[i].label.c_str());
                out += ", \"ms\": ";
                out += fmt_ms(g_tl_marks[i].ms);
                out += "}";
            }
        }
        out += "]\n}\n";
        return write_file_raw(path, out);
    }

    void emit_all(bool include_timeline) noexcept {
        const std::string rows_csv = join_path("v3_profile.csv");
        const std::string frames_csv = join_path("v3_profile_frames.csv");
        const std::string json = join_path("v3_profile.json");
        const bool ok_rows = write_rows_csv(rows_csv);
        const bool ok_frames = write_frames_csv(frames_csv);
        const bool ok_json = write_json(json, include_timeline);
        std::string line = "[v3-profile] rows=";
        line += fmt_u64(static_cast<std::uint64_t>(rows.size()));
        line += " frames=";
        line += fmt_u64(static_cast<std::uint64_t>(frames.size()));
        line += ok_rows ? " csv=ok" : " csv=FAIL";
        line += ok_frames ? " frames_csv=ok" : " frames_csv=FAIL";
        line += ok_json ? " json=ok" : " json=FAIL";
        line += " -> ";
        line += json;
        line.push_back('\n');
        write_stderr_raw(line);
    }
};

layer::layer(const char* dir) : impl_(std::make_unique<impl>()) {
    if (dir) impl_->dir = dir;
    g_active.store(this, std::memory_order_release);
}

layer::~layer() {
    // 顺序很关键：先摘 active（此后不再有新样本 / 新行），再汇总输出。
    layer* expected = this;
    g_active.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
    // 退出期路径：flush_impl(true) ⇒ 持 mu 汇总、且跳过 timeline 段的账本锁。
    flush_impl(true);
    // impl_ 与其中的采样单元故意不释放：退出期静态析构顺序不可控，池任务的尾部
    // RAII 可能仍在触碰采样单元；留给 OS 回收比 UAF 安全（本层不持有文件句柄）。
    (void)impl_.release();
}

bool layer::flushed() const noexcept {
    return impl_ && impl_->flushed.load(std::memory_order_acquire);
}

int layer::flush_now() { return flush_impl(false); }

// 汇总的唯一实现（P6/P7 修复轮）。
//
// P6：`rows` / `frames` 的 stable_sort 与遍历**过去不持 impl_->mu**，而 close_sample
//     / frame_completed / record_gpu_node 都持锁写 ⇒ 数据竞争（退出期尤甚：驱动线程
//     或池线程可能仍在收口）。修法：**全程持 impl_->mu**。这里不用 recursive_mutex：
//     emit_all 内部只读 rows/frames（write_rows_csv / write_frames_csv / write_json
//     都不回调本层），不存在自我重入，普通 mutex 足够且能暴露将来的误用。
//     代价：写文件期间采样线程会短暂阻塞 —— 但本层在退出期本就该停止采样，而显式
//     flush_now 是终局动作，短时背压可接受；换来的是「无锁读 vs 持锁写」这条
//     data race 的确定性消除。
//
// P7：退出期跨 TU 静态析构顺序未定义。g_tl_marks_mutex / g_tl_sink_slot /
//     g_tl_marks 都是本 TU 的命名空间级 static —— 若 layer 的析构晚于它们，退出期再
//     加锁就是与已析构对象竞争。修法：退出期路径**跳过 timeline 段的加锁读**（口径 D
//     已允许 GPU 时间轴降级为可选、默认关闭）。为保证 JSON 结构不变（keys 冻结、
//     timeline 数组仍存在），该段照常输出，只是退出期不再持账本锁读 g_tl_marks：
//     此时本层已从 active 摘除、采样停止，不再有并发写者，只读遍历是安全的。
int layer::flush_impl(bool exit_path) {
    if (!impl_) return 1;
    bool expected = false;
    if (!impl_->flushed.compare_exchange_strong(expected, true,
                                               std::memory_order_acq_rel)) {
        return 0;  // 幂等：已写过
    }
    // P6：整段（排序 + 写盘）持层互斥量，与采样侧的持锁写互斥。
    std::lock_guard<std::mutex> lk(impl_->mu);
    // 排序：frame 升序 → node 升序（= plan 节点序），输出稳定可对照
    std::stable_sort(impl_->rows.begin(), impl_->rows.end(),
                     [](const op_row& a, const op_row& b) {
                         if (a.frame != b.frame) return a.frame < b.frame;
                         return a.node < b.node;
                     });
    std::stable_sort(impl_->frames.begin(), impl_->frames.end(),
                     [](const frame_row& a, const frame_row& b) {
                         return a.frame < b.frame;
                     });
    impl_->emit_all(!exit_path);
    return 0;
}

layer* layer::active() noexcept { return g_active.load(std::memory_order_acquire); }

layer::impl* layer::raw_impl() const noexcept { return impl_.get(); }

const char* layer::dir() const noexcept {
    return impl_ ? impl_->dir.c_str() : "";
}

// ════════════════════════════════════════════════════════════════════════════
// 时间轴挂接
// ════════════════════════════════════════════════════════════════════════════

bool set_timeline_sink(const timeline_sink* sink) noexcept {
    std::lock_guard<std::mutex> lk(g_tl_publish_mutex);
    if (!sink || !sink->ctx || !sink->collect) {
        g_tl_sink.store(nullptr, std::memory_order_release);
        {
            std::lock_guard<std::mutex> mlk(g_tl_marks_mutex);
            g_tl_marks.clear();
        }
        return false;
    }
    // 写未发布的那一格，再以 release 换指针：热路径永远只读到已完整写好的对象。
    const int next = 1 - g_tl_sink_publish_index;
    g_tl_sink_slot[next] = *sink;
    g_tl_sink.store(&g_tl_sink_slot[next], std::memory_order_release);
    g_tl_sink_publish_index = next;
    return true;
}

bool timeline_available() noexcept {
    return g_tl_sink.load(std::memory_order_acquire) != nullptr;
}

const char* timeline_backend_name() noexcept {
    const timeline_sink* s = g_tl_sink.load(std::memory_order_acquire);
    if (!s || !s->backend_name) return "none";
    const char* n = s->backend_name(s->ctx);
    return n ? n : "none";
}

void timeline_begin_frame() noexcept {
    // T10：惰性挂接。此前 attach_rhi_timeline() 全仓零外部调用者 ⇒ 即使时间轴
    // 编进来了也从不挂上，timeline 恒为空数组（所谓死代码的第二层）。这里在首次
    // 帧起点尝试一次：此时 rhi 设备/队列已建好（层实例的静态构造早于设备创建，
    // 放构造函数里必然解析失败）。挂接失败就保持未挂接、本函数继续 no-op，
    // 绝不假装可用；下一帧会再试（后端延迟可用也能追上）。
    if (g_tl_sink.load(std::memory_order_acquire) == nullptr) {
        (void)attach_rhi_timeline();
    }
    const timeline_sink* s = g_tl_sink.load(std::memory_order_acquire);
    if (!s || !s->begin_frame) return;
    s->begin_frame(s->ctx);
}

// 热路径：每 GPU 节点各一次，不取任何锁。
// 只做一次 acquire 读拿 sink 快照，之后直接调后端 —— 后端自己的内部状态一致性
// 由后端负责（DX12 实现是每节点 submit_and_wait 的顺序路径）。
std::uint32_t timeline_begin_mark(const char* label) noexcept {
    const timeline_sink* s = g_tl_sink.load(std::memory_order_acquire);
    if (!s || !s->begin_mark || !label) return 0xFFFFFFFFu;
    return s->begin_mark(s->ctx, label);
}

void timeline_end_mark(std::uint32_t slot) noexcept {
    const timeline_sink* s = g_tl_sink.load(std::memory_order_acquire);
    if (!s || !s->end_mark) return;
    s->end_mark(s->ctx, slot);
}

void timeline_end_frame() noexcept {
    const timeline_sink* s = g_tl_sink.load(std::memory_order_acquire);
    if (!s || !s->end_frame || !s->collect) return;
    if (!s->end_frame(s->ctx)) return;
    timeline_mark buf[256];
    const std::size_t n = s->collect(s->ctx, buf, 256);
    if (n == 0) return;
    // 账本追加每帧一次（不再是逐节点）：锁频率从 O(节点数) 降到 O(帧数)。
    std::lock_guard<std::mutex> lk(g_tl_marks_mutex);
    for (std::size_t i = 0; i < n; ++i) g_tl_marks.push_back(buf[i]);
}

#if defined(MYLIB_V3_PROFILE_HAS_RHI_TIMELINE)
// T1 契约适配。只在该头真实可用时编译（见上方 gate 的三条前提），否则本段整体不
// 参与编译，attach_rhi_timeline() 落到恒 false 的兜底实现。
namespace {

const char* rhi_backend_name(void* c) noexcept {
    auto* t = static_cast<rhi::debug::perf_timeline*>(c);
    return t ? t->backend_name() : nullptr;
}
bool rhi_begin_frame(void* c) noexcept {
    auto* t = static_cast<rhi::debug::perf_timeline*>(c);
    return t ? t->begin_frame() : false;
}
std::uint32_t rhi_begin_mark(void* c, const char* label) noexcept {
    auto* t = static_cast<rhi::debug::perf_timeline*>(c);
    return t ? t->begin_mark(label) : rhi::debug::perf_timeline::k_invalid_slot;
}
void rhi_end_mark(void* c, std::uint32_t slot) noexcept {
    auto* t = static_cast<rhi::debug::perf_timeline*>(c);
    if (t) t->end_mark(slot);
}
bool rhi_end_frame(void* c) noexcept {
    auto* t = static_cast<rhi::debug::perf_timeline*>(c);
    return t ? t->end_frame() : false;
}
std::size_t rhi_collect(void* c, timeline_mark* out, std::size_t cap) {
    auto* t = static_cast<rhi::debug::perf_timeline*>(c);
    if (!t || !out || cap == 0) return 0;
    std::vector<rhi::debug::timeline_mark> raw;
    t->collect(raw);
    const std::size_t n = std::min(raw.size(), cap);
    for (std::size_t i = 0; i < n; ++i) {
        out[i].label = raw[i].label ? raw[i].label : "";
        out[i].ms = raw[i].ms;
    }
    return n;
}
timeline_sink g_rhi_adapter{};

}  // namespace

bool attach_rhi_timeline() noexcept {
    rhi::debug::perf_timeline* t = rhi::debug::get_perf_timeline();
    if (!t || !t->available()) return false;
    g_rhi_adapter.ctx = t;
    g_rhi_adapter.backend_name = &rhi_backend_name;
    g_rhi_adapter.begin_frame = &rhi_begin_frame;
    g_rhi_adapter.begin_mark = &rhi_begin_mark;
    g_rhi_adapter.end_mark = &rhi_end_mark;
    g_rhi_adapter.end_frame = &rhi_end_frame;
    g_rhi_adapter.collect = &rhi_collect;
    return set_timeline_sink(&g_rhi_adapter);
}

#else  // 无 rhi 时间轴头 / 该头在自己的开关下整段消失 ⇒ 恒不可挂

bool attach_rhi_timeline() noexcept { return false; }

#endif  // MYLIB_V3_PROFILE_HAS_RHI_TIMELINE

// ════════════════════════════════════════════════════════════════════════════
// 采样入口
// ════════════════════════════════════════════════════════════════════════════

namespace {

// (帧, 节点) → 采样单元 的键（与层内 key_of 同口径：seq 低位段 | node 低 20 位）。
std::uint64_t impl_key(std::uint64_t seq, int node) noexcept {
    return layer::impl::key_of(seq, node);
}

node_sample* registry_add(layer* l, std::unique_ptr<node_sample> s) noexcept {
    node_sample* raw = s.get();
    layer::impl* impl = l->raw_impl();
    std::lock_guard<std::mutex> lk(impl->mu);
    impl->by_key[impl_key(raw->frame, raw->node)] = raw;
    impl->samples.push_back(std::move(s));
    return raw;
}

}  // namespace

// begin_node_* 的公共实现。
node_probe begin_node_pool(std::uint64_t frame_seq, int node, const char* op_key,
                           int dispatched_tasks) noexcept {
    layer* l = layer::active();
    if (!l) return no_probe;
    try {
        auto s = std::make_unique<node_sample>();
        s->frame = frame_seq;
        s->node = node;
        s->op_key = op_key ? op_key : "";
        s->backend = "cpu";
        s->path = "pool";
        s->dispatched = dispatched_tasks > 0 ? dispatched_tasks : 0;
        s->durs.assign(
            static_cast<std::size_t>(s->dispatched > 0 ? s->dispatched : 1), 0);
        s->up_begin = g_transfers.up.load(std::memory_order_relaxed);
        s->down_begin = g_transfers.down.load(std::memory_order_relaxed);
        node_probe p;
        p.sample = registry_add(l, std::move(s));
        return p;
    } catch (...) {
        return no_probe;  // 采样设施永不把异常抛进执行器
    }
}

node_probe begin_node_inline(std::uint64_t frame_seq, int node,
                             const char* op_key) noexcept {
    layer* l = layer::active();
    if (!l) return no_probe;
    try {
        auto s = std::make_unique<node_sample>();
        s->frame = frame_seq;
        s->node = node;
        s->op_key = op_key ? op_key : "";
        s->backend = "cpu";
        s->path = "inline";
        s->dispatched = 1;
        s->durs.assign(1, 0);
        s->up_begin = g_transfers.up.load(std::memory_order_relaxed);
        s->down_begin = g_transfers.down.load(std::memory_order_relaxed);
        node_probe p;
        p.sample = registry_add(l, std::move(s));
        return p;
    } catch (...) {
        return no_probe;
    }
}

namespace {

void close_sample(layer* l, node_sample* s) noexcept {
    bool expected = false;
    if (!s->ended.compare_exchange_strong(expected, true,
                                          std::memory_order_acq_rel)) {
        return;  // 已收口：每节点恰一行
    }
    try {
        op_row row;
        row.frame = s->frame;
        row.node = s->node;
        row.op_key = s->op_key;
        row.backend = s->backend;
        row.path = s->path;
        row.peak_concurrency = s->peak.load(std::memory_order_relaxed);
        row.dispatched_tasks = s->dispatched;
        const std::int64_t t0 = s->t_first.load(std::memory_order_relaxed);
        const std::int64_t t1 = s->t_last.load(std::memory_order_relaxed);
        row.wall_ms = (t0 != k_ns_max && t1 != k_ns_min && t1 >= t0)
                          ? static_cast<double>(t1 - t0) / 1e6
                          : 0.0;
        const std::size_t n = s->next.load(std::memory_order_relaxed);
        if (n > 0) {
            std::vector<double> ms;
            ms.reserve(n);
            for (std::size_t i = 0; i < n && i < s->durs.size(); ++i) {
                ms.push_back(static_cast<double>(s->durs[i]) / 1e6);
            }
            if (!ms.empty()) {
                double sum = 0.0;
                for (const double v : ms) sum += v;
                row.task_ms_mean = sum / static_cast<double>(ms.size());
                std::sort(ms.begin(), ms.end());
                row.task_ms_p50 = percentile_nearest_rank(ms, 50.0);
                row.task_ms_p90 = percentile_nearest_rank(ms, 90.0);
            }
        }
        const std::uint64_t up_end = g_transfers.up.load(std::memory_order_relaxed);
        const std::uint64_t down_end =
            g_transfers.down.load(std::memory_order_relaxed);
        row.upload_bytes = up_end >= s->up_begin ? up_end - s->up_begin : 0;
        row.download_bytes =
            down_end >= s->down_begin ? down_end - s->down_begin : 0;

        auto* impl = l->raw_impl();
        std::lock_guard<std::mutex> lk(impl->mu);
        impl->rows.push_back(std::move(row));
        // 帧级聚合：逐算子行是唯一事实源，帧级行在此累加（不另记一套账）
        auto fit = impl->open_frames.find(s->frame);
        if (fit != impl->open_frames.end()) {
            ++fit->second.nodes;
            fit->second.dispatched += s->dispatched;
        }
    } catch (...) {
        // 忽略：采样设施绝不影响执行语义
    }
}

}  // namespace

void end_node(node_probe probe) noexcept {
    if (!probe.sample) return;
    layer* l = layer::active();
    if (!l) return;
    close_sample(l, static_cast<node_sample*>(probe.sample));
}

void end_node_frame(std::uint64_t frame_seq, int node) noexcept {
    layer* l = layer::active();
    if (!l) return;
    layer::impl* impl = l->raw_impl();
    node_sample* s = nullptr;
    {
        std::lock_guard<std::mutex> lk(impl->mu);
        auto it = impl->by_key.find(impl_key(frame_seq, node));
        if (it != impl->by_key.end()) s = it->second;
    }
    if (s) close_sample(l, s);
}

void record_gpu_node(std::uint64_t frame_seq, int node, const char* op_key,
                     const char* backend, double wall_ms,
                     std::uint64_t upload_bytes,
                     std::uint64_t download_bytes) noexcept {
    layer* l = layer::active();
    if (!l) return;
    try {
        op_row row;
        row.frame = frame_seq;
        row.node = node;
        row.op_key = op_key ? op_key : "";
        row.backend = backend ? backend : "cpu";
        row.path = "gpu_seq";
        row.wall_ms = wall_ms;
        row.peak_concurrency = 1;  // 顺序单帧路径：节点内并发恒 1
        row.dispatched_tasks = 1;
        row.task_ms_mean = wall_ms;
        row.task_ms_p50 = wall_ms;
        row.task_ms_p90 = wall_ms;
        row.upload_bytes = upload_bytes;
        row.download_bytes = download_bytes;
        auto* impl = l->raw_impl();
        std::lock_guard<std::mutex> lk(impl->mu);
        impl->rows.push_back(std::move(row));
        auto fit = impl->open_frames.find(frame_seq);
        if (fit != impl->open_frames.end()) {
            ++fit->second.nodes;
            ++fit->second.dispatched;
        }
    } catch (...) {
    }
}

task_scope::task_scope(node_probe probe) noexcept : sample_(probe.sample) {
    if (!sample_) return;
    t0_ = std::chrono::steady_clock::now();
    auto* s = static_cast<node_sample*>(sample_);
    const int a = s->active.fetch_add(1, std::memory_order_relaxed) + 1;
    atomic_max_int(s->peak, a);
    atomic_min(s->t_first,
               std::chrono::duration_cast<std::chrono::nanoseconds>(
                   t0_.time_since_epoch())
                   .count());
}

task_scope::task_scope(task_scope&& other) noexcept
    : sample_(other.sample_), t0_(other.t0_) {
    other.sample_ = nullptr;
}

task_scope::~task_scope() { finish(); }

void task_scope::finish() noexcept {
    if (!sample_) return;
    auto* s = static_cast<node_sample*>(sample_);
    sample_ = nullptr;
    const std::int64_t ns_end = steady_ns();
    const std::int64_t ns_begin = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                     t0_.time_since_epoch())
                                     .count();
    s->active.fetch_sub(1, std::memory_order_relaxed);
    atomic_max(s->t_last, ns_end);
    const std::size_t idx = s->next.fetch_add(1, std::memory_order_relaxed);
    if (idx < s->durs.size()) {
        s->durs[idx] = ns_end >= ns_begin ? ns_end - ns_begin : 0;
    }
}

transfer_totals transfers() noexcept {
    transfer_totals t;
    t.up = g_transfers.up.load(std::memory_order_relaxed);
    t.down = g_transfers.down.load(std::memory_order_relaxed);
    t.uploads = g_transfers.uploads.load(std::memory_order_relaxed);
    t.downloads = g_transfers.downloads.load(std::memory_order_relaxed);
    return t;
}

void note_upload(std::uint64_t bytes) noexcept {
    g_transfers.up.fetch_add(bytes, std::memory_order_relaxed);
    g_transfers.uploads.fetch_add(1, std::memory_order_relaxed);
}

void note_download(std::uint64_t bytes) noexcept {
    g_transfers.down.fetch_add(bytes, std::memory_order_relaxed);
    g_transfers.downloads.fetch_add(1, std::memory_order_relaxed);
}

void frame_submitted(std::uint64_t frame_seq) noexcept {
    layer* l = layer::active();
    if (!l) return;
    try {
        std::lock_guard<std::mutex> lk(l->raw_impl()->mu);
        frame_ctx c;
        c.up_begin = g_transfers.up.load(std::memory_order_relaxed);
        c.down_begin = g_transfers.down.load(std::memory_order_relaxed);
        l->raw_impl()->open_frames[frame_seq] = c;
    } catch (...) {
    }
}

void frame_completed(std::uint64_t frame_seq, double frame_ms) noexcept {
    layer* l = layer::active();
    if (!l) return;
    try {
        std::vector<node_sample*> leftovers;
        {
            std::lock_guard<std::mutex> lk(l->raw_impl()->mu);
            frame_row r;
            r.frame = frame_seq;
            r.frame_ms = frame_ms;
            auto it = l->raw_impl()->open_frames.find(frame_seq);
            if (it != l->raw_impl()->open_frames.end()) {
                r.nodes = it->second.nodes;
                r.dispatched_tasks = it->second.dispatched;
                const std::uint64_t up_end =
                    g_transfers.up.load(std::memory_order_relaxed);
                const std::uint64_t down_end =
                    g_transfers.down.load(std::memory_order_relaxed);
                r.upload_bytes =
                    up_end >= it->second.up_begin ? up_end - it->second.up_begin : 0;
                r.download_bytes = down_end >= it->second.down_begin
                                       ? down_end - it->second.down_begin
                                       : 0;
                l->raw_impl()->open_frames.erase(it);
            }
            l->raw_impl()->frames.push_back(std::move(r));
        }
        (void)leftovers;
    } catch (...) {
    }
}

}  // namespace AI::neural_network::v3::profile

#endif  // MYLIB_V3_PROFILE
