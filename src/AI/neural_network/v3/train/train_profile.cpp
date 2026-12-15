// train_profile.cpp - T6 训练路径性能调试层实现
//
// 关闭态（MYLIB_V3_PROFILE == 0）：本文件整体被 #if 剔除 ⇒ 空 TU，不产出任何符号、
// 表头、JSON 键名或文件路径字符串（C7 零开销）。开启态见 train_profile.h 的文件头。
//
// 退出期铁律（沿用推理层）：本文件不包含 message 模块，析构路径只调 std::fopen /
// std::fwrite / std::fflush / std::fclose / stderr —— 不 print、不用 MES::、也不用
// std::cout / std::cerr。文件句柄在 flush_now() 内显式关闭。

#include "AI/neural_network/v3/train/train_profile.h"

#if MYLIB_V3_PROFILE

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace AI::neural_network::v3::train_profile {

// ════════════════════════════════════════════════════════════════════════════
// 冻结 schema（唯一定义点；字段名与顺序不得随手改）
// ════════════════════════════════════════════════════════════════════════════

const char* const k_schema_id = "v3-train-profile/1";

const char* const k_node_fields[] = {
    "phase",   "epoch",       "batch", "step", "node",
    "op_key",  "wall_ms",     "concurrency", "tasks", "grad_bytes",
};
const std::size_t k_node_field_count = sizeof(k_node_fields) / sizeof(k_node_fields[0]);

const char* const k_stage_fields[] = {
    "stage", "calls", "samples", "nodes", "total_ms",
};
const std::size_t k_stage_field_count = sizeof(k_stage_fields) / sizeof(k_stage_fields[0]);

const char* const k_stage_names[] = {
    "data", "forward", "loss", "backward", "step",
};
const std::size_t k_stage_name_count = sizeof(k_stage_names) / sizeof(k_stage_names[0]);

const char* const k_json_top_keys[] = {
    "schema", "node_fields", "stage_fields", "nodes", "stages",
};
const std::size_t k_json_top_key_count =
    sizeof(k_json_top_keys) / sizeof(k_json_top_keys[0]);

namespace {

// 阶段累加槽上限（固定值，数组不能用 extern const 的运行时常量定长）
constexpr std::size_t k_stage_slot_cap = 8;

// ── 小工具（全部直接 I/O，不用 iostream）─────────────────────────────────────
std::int64_t steady_ns() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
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

// 毫秒统一 6 位小数：CSV 与 JSON 用同一个函数 ⇒ 同名字段逐字符一致。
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
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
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

void append_csv_row(std::string& out, const std::vector<std::string>& cells) {
    for (std::size_t i = 0; i < cells.size(); ++i) {
        if (i) out.push_back(',');
        append_csv_field(out, cells[i]);
    }
    out.push_back('\n');
}

// 节点行数值列：phase(0) 字符串，epoch(1)/batch(2)/step(3)/node(4) 数值，op_key(5)
// 字符串，wall_ms(6) 起全数值。
bool node_field_is_numeric(std::size_t k) { return k != 0 && k != 5; }

std::vector<std::string> cells_of(const node_row& r) {
    std::vector<std::string> c;
    c.reserve(k_node_field_count);
    c.push_back(r.phase);
    c.push_back(fmt_u64(r.epoch));
    c.push_back(fmt_u64(r.batch));
    c.push_back(fmt_u64(r.step));
    c.push_back(fmt_int(r.node));
    c.push_back(r.op_key);
    c.push_back(fmt_ms(r.wall_ms));
    c.push_back(fmt_int(r.concurrency));
    c.push_back(fmt_int(r.tasks));
    c.push_back(fmt_u64(r.grad_bytes));
    return c;
}

std::vector<std::string> cells_of(const stage_row& r) {
    std::vector<std::string> c;
    c.reserve(k_stage_field_count);
    c.push_back(r.stage);
    c.push_back(fmt_u64(r.calls));
    c.push_back(fmt_u64(r.samples));
    c.push_back(fmt_u64(r.nodes));
    c.push_back(fmt_ms(r.total_ms));
    return c;
}

// 输出顺序：step 升序 → phase 升序（forward 在前）→ node 升序
int phase_rank(const std::string& phase) {
    if (phase == "forward") return 0;
    if (phase == "backward") return 1;
    return 2;
}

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

std::atomic<layer*> g_active{nullptr};

}  // namespace

// 一个节点采样单元（begin_node 建档 → end_node 收口出行）
struct node_cell {
    std::string phase;
    std::string op_key;
    int node = -1;
    std::uint64_t epoch = 0;
    std::uint64_t batch = 0;
    std::uint64_t step = 0;
    std::int64_t t0_ns = 0;
};

// ════════════════════════════════════════════════════════════════════════════
// 层实现
// ════════════════════════════════════════════════════════════════════════════

struct layer::impl {
    mutable std::mutex mu;
    std::string dir;
    std::atomic<bool> flushed{false};

    std::vector<node_row> nodes;
    // 采样单元所有权：退出期故意不释放（与推理层同理：静态析构顺序不可控）
    std::vector<std::unique_ptr<node_cell>> cells;

    // 训练上下文（由 Trainer 每个样本设置一次）
    std::uint64_t ctx_epoch = 0;
    std::uint64_t ctx_batch = 0;
    std::uint64_t ctx_step = 0;

    struct stage_acc {
        double total_ms = 0.0;
        std::uint64_t calls = 0;
        std::uint64_t samples = 0;
        std::uint64_t nodes = 0;
    };
    // 固定 8 个阶段槽（k_stage_name_count 是 extern const，不能给数组定长；
    // 实际只用到前 k_stage_name_count 个）
    stage_acc fixed_stages[k_stage_slot_cap];

    std::vector<stage_row> stage_rows() const {
        std::vector<stage_row> out;
        out.reserve(k_stage_name_count);
        for (std::size_t i = 0; i < k_stage_name_count && i < k_stage_slot_cap; ++i) {
            stage_row r;
            r.stage = k_stage_names[i];
            const stage_acc& a = fixed_stages[i];
            r.calls = a.calls;
            r.samples = a.samples;
            r.nodes = a.nodes;
            r.total_ms = a.total_ms;
            out.push_back(std::move(r));
        }
        return out;
    }

    std::string join_path(const char* name) const {
        if (dir.empty()) return std::string(name);
        std::string p = dir;
        const char last = p.back();
        if (last != '/' && last != '\\') p.push_back('/');
        p += name;
        return p;
    }

    bool write_nodes_csv(const std::string& path) const {
        std::string out;
        for (std::size_t i = 0; i < k_node_field_count; ++i) {
            if (i) out.push_back(',');
            append_csv_field(out, k_node_fields[i]);
        }
        out.push_back('\n');
        for (const node_row& r : nodes) append_csv_row(out, cells_of(r));
        return write_file_raw(path, out);
    }

    bool write_stages_csv(const std::string& path) const {
        std::string out;
        for (std::size_t i = 0; i < k_stage_field_count; ++i) {
            if (i) out.push_back(',');
            append_csv_field(out, k_stage_fields[i]);
        }
        out.push_back('\n');
        for (const stage_row& r : stage_rows()) append_csv_row(out, cells_of(r));
        return write_file_raw(path, out);
    }

    bool write_json(const std::string& path) const {
        std::string out;
        const std::vector<stage_row> st = stage_rows();
        out.reserve(4096 + nodes.size() * 200 + st.size() * 96);
        out += "{\n  ";
        append_json_string(out, k_json_top_keys[0]);
        out += ": ";
        append_json_string(out, k_schema_id);

        out += ",\n  ";
        append_json_string(out, k_json_top_keys[1]);
        out += ": [";
        for (std::size_t i = 0; i < k_node_field_count; ++i) {
            if (i) out += ", ";
            append_json_string(out, k_node_fields[i]);
        }
        out += "]";

        out += ",\n  ";
        append_json_string(out, k_json_top_keys[2]);
        out += ": [";
        for (std::size_t i = 0; i < k_stage_field_count; ++i) {
            if (i) out += ", ";
            append_json_string(out, k_stage_fields[i]);
        }
        out += "]";

        out += ",\n  ";
        append_json_string(out, k_json_top_keys[3]);
        out += ": [\n";
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            const std::vector<std::string> c = cells_of(nodes[i]);
            out += "    {";
            for (std::size_t k = 0; k < c.size(); ++k) {
                if (k) out += ", ";
                append_json_string(out, k_node_fields[k]);
                out += ": ";
                if (node_field_is_numeric(k)) {
                    out += c[k];
                } else {
                    append_json_string(out, c[k].c_str());
                }
            }
            out += "}";
            if (i + 1 < nodes.size()) out.push_back(',');
            out.push_back('\n');
        }
        out += "  ]";

        out += ",\n  ";
        append_json_string(out, k_json_top_keys[4]);
        out += ": [\n";
        for (std::size_t i = 0; i < st.size(); ++i) {
            const std::vector<std::string> c = cells_of(st[i]);
            out += "    {";
            for (std::size_t k = 0; k < c.size(); ++k) {
                if (k) out += ", ";
                append_json_string(out, k_stage_fields[k]);
                out += ": ";
                if (k == 0) {
                    append_json_string(out, c[k].c_str());
                } else {
                    out += c[k];
                }
            }
            out += "}";
            if (i + 1 < st.size()) out.push_back(',');
            out.push_back('\n');
        }
        out += "  ]\n}\n";
        return write_file_raw(path, out);
    }

    void emit_all() noexcept {
        const std::string nodes_csv = join_path("v3_train_profile.csv");
        const std::string stages_csv = join_path("v3_train_profile_stages.csv");
        const std::string json = join_path("v3_train_profile.json");
        const bool ok_nodes = write_nodes_csv(nodes_csv);
        const bool ok_stages = write_stages_csv(stages_csv);
        const bool ok_json = write_json(json);
        std::string line = "[v3-train-profile] nodes=";
        line += fmt_u64(static_cast<std::uint64_t>(nodes.size()));
        line += " stages=";
        line += fmt_u64(static_cast<std::uint64_t>(k_stage_name_count));
        line += ok_nodes ? " csv=ok" : " csv=FAIL";
        line += ok_stages ? " stages_csv=ok" : " stages_csv=FAIL";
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
    // 先摘 active（此后不再有新样本），再汇总输出
    layer* expected = this;
    g_active.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
    flush_impl(true);
    // impl_ 与采样单元故意不释放（退出期静态析构顺序不可控，留给 OS 回收比 UAF 安全）
    (void)impl_.release();
}

bool layer::flushed() const noexcept {
    return impl_ && impl_->flushed.load(std::memory_order_acquire);
}

int layer::flush_now() { return flush_impl(false); }

int layer::flush_impl(bool exit_path) {
    (void)exit_path;  // 本层没有跨 TU 的退出期账本锁，两种路径同形
    if (!impl_) return 1;
    bool expected = false;
    if (!impl_->flushed.compare_exchange_strong(expected, true,
                                               std::memory_order_acq_rel)) {
        return 0;  // 幂等：已写过
    }
    std::lock_guard<std::mutex> lk(impl_->mu);
    std::stable_sort(impl_->nodes.begin(), impl_->nodes.end(),
                     [](const node_row& a, const node_row& b) {
                         if (a.step != b.step) return a.step < b.step;
                         const int ra = phase_rank(a.phase);
                         const int rb = phase_rank(b.phase);
                         if (ra != rb) return ra < rb;
                         return a.node < b.node;
                     });
    impl_->emit_all();
    return 0;
}

layer* layer::active() noexcept { return g_active.load(std::memory_order_acquire); }

layer::impl* layer::raw_impl() const noexcept { return impl_.get(); }

const char* layer::dir() const noexcept {
    return impl_ ? impl_->dir.c_str() : "";
}

// ════════════════════════════════════════════════════════════════════════════
// 采样入口
// ════════════════════════════════════════════════════════════════════════════

std::int64_t now_ns() noexcept { return steady_ns(); }

void set_context(std::uint64_t epoch, std::uint64_t batch,
                 std::uint64_t step) noexcept {
    layer* l = layer::active();
    if (!l) return;
    try {
        std::lock_guard<std::mutex> lk(l->raw_impl()->mu);
        l->raw_impl()->ctx_epoch = epoch;
        l->raw_impl()->ctx_batch = batch;
        l->raw_impl()->ctx_step = step;
    } catch (...) {
    }
}

void add_stage(const char* stage, std::int64_t t0_ns, std::uint64_t calls,
               std::uint64_t samples) noexcept {
    layer* l = layer::active();
    if (!l || !stage) return;
    try {
        const double ms =
            static_cast<double>(steady_ns() - t0_ns) / 1e6;
        std::lock_guard<std::mutex> lk(l->raw_impl()->mu);
        for (std::size_t i = 0; i < k_stage_name_count && i < k_stage_slot_cap; ++i) {
            if (std::strcmp(k_stage_names[i], stage) != 0) continue;
            auto& a = l->raw_impl()->fixed_stages[i];
            a.total_ms += ms;
            a.calls += calls;
            a.samples += samples;
            return;
        }
        // 未知阶段名：静默忽略（不把异常或错误抛进训练循环）
    } catch (...) {
    }
}

node_probe begin_node(const char* phase, int node, const char* op_key) noexcept {
    layer* l = layer::active();
    if (!l || !phase) return node_probe{};
    try {
        auto cell = std::make_unique<node_cell>();
        cell->phase = phase;
        cell->op_key = op_key ? op_key : "";
        cell->node = node;
        cell->t0_ns = steady_ns();
        node_probe p;
        {
            std::lock_guard<std::mutex> lk(l->raw_impl()->mu);
            cell->epoch = l->raw_impl()->ctx_epoch;
            cell->batch = l->raw_impl()->ctx_batch;
            cell->step = l->raw_impl()->ctx_step;
            p.cell = cell.get();
            l->raw_impl()->cells.push_back(std::move(cell));
        }
        return p;
    } catch (...) {
        return node_probe{};
    }
}

void end_node(node_probe probe, int concurrency, int tasks,
              std::uint64_t grad_bytes) noexcept {
    if (!probe.cell) return;
    layer* l = layer::active();
    if (!l) return;
    try {
        auto* cell = static_cast<node_cell*>(probe.cell);
        node_row r;
        r.phase = cell->phase;
        r.epoch = cell->epoch;
        r.batch = cell->batch;
        r.step = cell->step;
        r.node = cell->node;
        r.op_key = cell->op_key;
        const std::int64_t end_ns = steady_ns();
        r.wall_ms = end_ns >= cell->t0_ns
                        ? static_cast<double>(end_ns - cell->t0_ns) / 1e6
                        : 0.0;
        r.concurrency = concurrency;
        r.tasks = tasks;
        r.grad_bytes = grad_bytes;
        std::lock_guard<std::mutex> lk(l->raw_impl()->mu);
        // 阶段聚合的 nodes 计数由节点行本身累加（唯一事实源：节点行）⇒
        // stages.csv 的 nodes 列恒等于同阶段节点行数，不会两处口径漂移。
        for (std::size_t i = 0; i < k_stage_name_count && i < k_stage_slot_cap; ++i) {
            if (std::strcmp(k_stage_names[i], cell->phase.c_str()) != 0) continue;
            ++l->raw_impl()->fixed_stages[i].nodes;
            break;
        }
        l->raw_impl()->nodes.push_back(std::move(r));
    } catch (...) {
    }
}

}  // namespace AI::neural_network::v3::train_profile

#endif  // MYLIB_V3_PROFILE
