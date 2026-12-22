// gpu_path_telemetry.cpp - GPU 路径遥测实现（见头文件的设计说明）
//
// 纯观测 + 计数：不参与任何控制流；回退原因按 (算子, 类别) 去重后首次打印，计数每 2 的幂再提示。

#include "AI/neural_network/compute/gpu_path_telemetry.h"

#include "message/print.hpp"
#include "rhi/types.h"
// T4：回退台账复用 debug 主分支的调用栈证据。
#include <debug/stacktrace.hpp>

#include <map>
#include <mutex>
#include <utility>

namespace AI::neural_network::diagnostics {
namespace {

// 台账状态（进程级单例；函数内 static 保证初始化顺序安全）
struct telemetry_state {
    std::mutex mtx;
    std::map<std::pair<std::string, std::string>, gpu_fallback_entry> fallbacks;  // (op, category)
    std::map<std::string, uint64_t> rb_attempts;   // op → 尝试次数
    std::map<std::string, uint64_t> rb_successes;  // op → 成功次数
    uint64_t rb_attempts_total  = 0;
    uint64_t rb_successes_total = 0;
    // T-P0 观测字段（累计到 reset；batch_io 按 kind 分桶）
    uint64_t flush_count           = 0;
    uint64_t bytes_up              = 0;
    uint64_t bytes_down            = 0;
    uint64_t weight_reupload_count = 0;
    uint64_t weight_reupload_bytes = 0;
    std::map<std::string, uint64_t> batch_io;  // kind → 次数
    uint64_t batch_io_bytes_down = 0;           // download 方向字节（供快照）
    uint64_t batch_io_bytes_up   = 0;           // weight_upload 方向字节
    // T-P1C：批内 download 按 site 分桶；终端预测读计数
    std::map<std::string, uint64_t> batch_io_dl_sites;
    uint64_t terminal_dl_ok        = 0;
    uint64_t terminal_dl_mid_batch = 0;
    // T-P2：批内 upload 按 site 分桶
    std::map<std::string, uint64_t> batch_io_up_sites;
    // DX1：Prologue 批量窗口内成功上传次数/字节
    uint64_t prologue_upload_count = 0;
    uint64_t prologue_upload_bytes = 0;
    // DX2：关批拆分 + 多缓冲合并读回
    uint64_t batch_split_count    = 0;
    uint64_t multi_download_count = 0;
    uint64_t multi_download_bytes = 0;
    // N3：拆批 site 分桶 + fence wait 计数
    std::map<std::string, uint64_t> batch_split_sites;
    uint64_t fence_wait_count     = 0;
    // R8：分段墙钟（ms）
    std::map<std::string, uint64_t> segment_ms;
};

// 线程局部下载站点（download_site_scope 维护；无 scope ⇒ nullptr ⇒ 记 "unscoped"）
thread_local const char* t_download_site = nullptr;
// T-P2：线程局部上传站点（upload_site_scope 维护；无 scope ⇒ nullptr ⇒ 记 "unscoped"）
thread_local const char* t_upload_site = nullptr;
// DX1：线程局部 Prologue 上传窗口深度（prologue_upload_scope 维护；>0 ⇒ 在窗口内）
thread_local int t_prologue_upload_depth = 0;

telemetry_state& state() {
    static telemetry_state s;
    return s;
}

// 2 的幂判定（1、2、4、8…）：长训下的「对数级」提示节奏
bool is_power_of_two(uint64_t v) {
    return v != 0 && (v & (v - 1)) == 0;
}

}  // namespace

// ==============================================================================
// 回退台账
// ==============================================================================

void note_gpu_fallback(const char* op, const std::string& category,
                       const std::string& detail) {
    const std::string op_s = (op != nullptr) ? std::string(op) : std::string("?");

    uint64_t count = 0;
    bool     first = false;
    bool     report = false;
    std::string first_stack;  // T4：首次发生点栈，随首次告警一起打印（后续计数不再捕获）
    {
        std::lock_guard<std::mutex> lk(state().mtx);
        auto key = std::make_pair(op_s, category);
        auto it = state().fallbacks.find(key);
        if (it == state().fallbacks.end()) {
            gpu_fallback_entry e;
            e.op = op_s;
            e.category = category;
            e.detail = detail;
            e.count = 1;
            // T4：只在去重键新建时捕获一次发生点栈，训练热路径后续零额外开销。
            ::debug::stack_trace trace(2);
            first_stack = trace.to_string();
            e.stack = first_stack;
            state().fallbacks.emplace(std::move(key), std::move(e));
            first = true;
            report = true;
        } else {
            count = ++it->second.count;
            // 首次已由 `first` 分支处理；此后仅每 2 的幂提示（避免洪泛又保留量级可见性）
            report = is_power_of_two(count);
        }
        if (first) count = 1;
    }

    if (!report) return;
    if (first) {
        // 首次：带上类别与具体消息（此后同类回退静默计数）
        print(MES::_war,
              "<NN_GPU> [回退可见化] 算子={} 类别={} 累计=1（同一组合仅首次与 2 的幂次提示）原因={} 发生点栈={}",
              op_s, category, detail, first_stack);
    } else {
        print(MES::_war, "<NN_GPU> [回退可见化] 算子={} 类别={} 累计={}", op_s, category, count);
    }
}

uint64_t gpu_fallback_count(const char* op, const std::string& category) {
    const std::string op_s = (op != nullptr) ? std::string(op) : std::string("?");
    std::lock_guard<std::mutex> lk(state().mtx);
    auto it = state().fallbacks.find(std::make_pair(op_s, category));
    return (it == state().fallbacks.end()) ? 0 : it->second.count;
}

uint64_t gpu_fallback_count_for_op(const char* op) {
    const std::string op_s = (op != nullptr) ? std::string(op) : std::string("?");
    std::lock_guard<std::mutex> lk(state().mtx);
    uint64_t sum = 0;
    for (const auto& kv : state().fallbacks) {
        if (kv.first.first == op_s) sum += kv.second.count;
    }
    return sum;
}

uint64_t gpu_fallback_total() {
    std::lock_guard<std::mutex> lk(state().mtx);
    uint64_t sum = 0;
    for (const auto& kv : state().fallbacks) sum += kv.second.count;
    return sum;
}

std::vector<gpu_fallback_entry> gpu_fallback_snapshot() {
    std::lock_guard<std::mutex> lk(state().mtx);
    std::vector<gpu_fallback_entry> out;
    out.reserve(state().fallbacks.size());
    for (const auto& kv : state().fallbacks) out.push_back(kv.second);
    return out;
}

std::string gpu_fallback_stack(const char* op, const std::string& category) {
    const std::string op_s = (op != nullptr) ? std::string(op) : std::string("?");
    std::lock_guard<std::mutex> lk(state().mtx);
    const auto it = state().fallbacks.find(std::make_pair(op_s, category));
    return (it == state().fallbacks.end()) ? std::string() : it->second.stack;
}

// ==============================================================================
// GPU 常驻路径命中计数
// ==============================================================================

void note_gpu_resident_backward(const char* op, bool ok) {
    const std::string op_s = (op != nullptr) ? std::string(op) : std::string("?");
    std::lock_guard<std::mutex> lk(state().mtx);
    ++state().rb_attempts[op_s];
    ++state().rb_attempts_total;
    if (ok) {
        ++state().rb_successes[op_s];
        ++state().rb_successes_total;
    }
}

uint64_t gpu_resident_backward_attempts(const char* op) {
    std::lock_guard<std::mutex> lk(state().mtx);
    if (op == nullptr) return state().rb_attempts_total;
    auto it = state().rb_attempts.find(std::string(op));
    return (it == state().rb_attempts.end()) ? 0 : it->second;
}

uint64_t gpu_resident_backward_successes(const char* op) {
    std::lock_guard<std::mutex> lk(state().mtx);
    if (op == nullptr) return state().rb_successes_total;
    auto it = state().rb_successes.find(std::string(op));
    return (it == state().rb_successes.end()) ? 0 : it->second;
}

// ==============================================================================
// T-P0 观测字段（flush / bytes / weight_reupload / batch_io）
// ==============================================================================

void note_batch_flush() {
    std::lock_guard<std::mutex> lk(state().mtx);
    ++state().flush_count;
}

void note_bytes_up(uint64_t bytes) {
    std::lock_guard<std::mutex> lk(state().mtx);
    state().bytes_up += bytes;
}

void note_bytes_down(uint64_t bytes) {
    std::lock_guard<std::mutex> lk(state().mtx);
    state().bytes_down += bytes;
}

void note_weight_reupload(uint64_t bytes) {
    std::lock_guard<std::mutex> lk(state().mtx);
    ++state().weight_reupload_count;
    state().weight_reupload_bytes += bytes;
}

void note_batch_io(const char* kind, uint64_t bytes) {
    const std::string kind_s = (kind != nullptr) ? std::string(kind) : std::string("?");

    uint64_t count = 0;
    bool     first = false;
    bool     report = false;
    std::string site_s;
    {
        std::lock_guard<std::mutex> lk(state().mtx);
        auto& c = state().batch_io[kind_s];
        if (c == 0) {
            first = true;
            report = true;
            c = 1;
            count = 1;
        } else {
            count = ++c;
            report = is_power_of_two(count);
        }
        // 方向字节累计（download 记 down，其余记 up；仅观测）
        if (kind_s == "download") {
            state().batch_io_bytes_down += bytes;
            // T-P1C：批内 download 按当前 site scope 分桶（无 scope ⇒ "unscoped"）
            site_s = (t_download_site != nullptr) ? std::string(t_download_site)
                                                   : std::string("unscoped");
            ++state().batch_io_dl_sites[site_s];
        } else {
            state().batch_io_bytes_up += bytes;
            // T-P2：批内 upload（含 weight_upload 之外的普通 upload）按 site 分桶
            if (kind_s == "upload") {
                site_s = (t_upload_site != nullptr) ? std::string(t_upload_site)
                                                     : std::string("unscoped");
                ++state().batch_io_up_sites[site_s];
            }
        }
    }

    if (!report) return;
    if (first) {
        if (kind_s == "download") {
            print(MES::_log,
                  "<NN_GPU> [批内IO可见化] kind={} site={} bytes={} 累计=1（首次与2的幂次提示）"
                  " —— Compute 段违规传输，T-P1A/P1C 目标为 0",
                  kind_s, site_s, bytes);
        } else {
            print(MES::_war,
                  "<NN_GPU> [批内IO可见化] kind={} bytes={} 累计=1（首次与2的幂次提示）"
                  " —— Compute 段违规传输，T-P1A 目标为 0",
                  kind_s, bytes);
        }
    } else {
        print(MES::_log, "<NN_GPU> [批内IO可见化] kind={} 累计={}", kind_s, count);
    }
}

uint64_t gpu_flush_count() {
    std::lock_guard<std::mutex> lk(state().mtx);
    return state().flush_count;
}

uint64_t gpu_bytes_up() {
    std::lock_guard<std::mutex> lk(state().mtx);
    return state().bytes_up;
}

uint64_t gpu_bytes_down() {
    std::lock_guard<std::mutex> lk(state().mtx);
    return state().bytes_down;
}

uint64_t gpu_weight_reupload_count() {
    std::lock_guard<std::mutex> lk(state().mtx);
    return state().weight_reupload_count;
}

uint64_t gpu_weight_reupload_bytes() {
    std::lock_guard<std::mutex> lk(state().mtx);
    return state().weight_reupload_bytes;
}

uint64_t gpu_batch_io_count(const char* kind) {
    std::lock_guard<std::mutex> lk(state().mtx);
    if (kind != nullptr) {
        auto it = state().batch_io.find(std::string(kind));
        return (it == state().batch_io.end()) ? 0 : it->second;
    }
    uint64_t sum = 0;
    for (const auto& kv : state().batch_io) sum += kv.second;
    return sum;
}

// ==============================================================================
// T-P1C：下载站点 scope + 终端预测边界守卫
// ==============================================================================

download_site_scope::download_site_scope(const char* site)
    : prev_(t_download_site) {
    t_download_site = site;
}

download_site_scope::~download_site_scope() {
    t_download_site = prev_;
}

// T-P2：上传站点 scope（与 download 对称，仅观测）
upload_site_scope::upload_site_scope(const char* site)
    : prev_(t_upload_site) {
    t_upload_site = site;
}

upload_site_scope::~upload_site_scope() {
    t_upload_site = prev_;
}

void note_terminal_prediction_read(bool mid_batch) {
    uint64_t count = 0;
    {
        std::lock_guard<std::mutex> lk(state().mtx);
        if (mid_batch) {
            count = ++state().terminal_dl_mid_batch;
        } else {
            count = ++state().terminal_dl_ok;
        }
    }
    if (mid_batch && (count == 1 || is_power_of_two(count))) {
        print(MES::_err,
              "<NN_GPU> [终端下载守卫] 终端预测 get_as_cpu 发生在批内 (end_batch_submit 之前)"
              " 累计={} —— T-P1C 违规：终端读必须落在 Epilogue",
              count);
    }
}

uint64_t gpu_terminal_dl_ok() {
    std::lock_guard<std::mutex> lk(state().mtx);
    return state().terminal_dl_ok;
}

uint64_t gpu_terminal_dl_mid_batch() {
    std::lock_guard<std::mutex> lk(state().mtx);
    return state().terminal_dl_mid_batch;
}

std::map<std::string, uint64_t> gpu_batch_io_dl_sites() {
    std::lock_guard<std::mutex> lk(state().mtx);
    return state().batch_io_dl_sites;
}

std::map<std::string, uint64_t> gpu_batch_io_up_sites() {
    std::lock_guard<std::mutex> lk(state().mtx);
    return state().batch_io_up_sites;
}

gpu_observation gpu_observation_snapshot() {
    std::lock_guard<std::mutex> lk(state().mtx);
    gpu_observation o;
    o.flush_count           = state().flush_count;
    o.bytes_up              = state().bytes_up;
    o.bytes_down            = state().bytes_down;
    o.weight_reupload_count = state().weight_reupload_count;
    o.weight_reupload_bytes = state().weight_reupload_bytes;
    for (const auto& kv : state().batch_io) {
        o.batch_io_count += kv.second;
        if (kv.first == "download") o.batch_io_download = kv.second;
        else if (kv.first == "weight_upload") o.batch_io_weight_upload = kv.second;
        else if (kv.first == "upload") o.batch_io_upload = kv.second;
    }
    o.terminal_dl_ok        = state().terminal_dl_ok;
    o.terminal_dl_mid_batch = state().terminal_dl_mid_batch;
    o.batch_io_dl_sites     = state().batch_io_dl_sites;
    o.batch_io_up_sites     = state().batch_io_up_sites;
    o.prologue_upload_count = state().prologue_upload_count;
    o.prologue_upload_bytes = state().prologue_upload_bytes;
    o.batch_split_count     = state().batch_split_count;
    o.multi_download_count  = state().multi_download_count;
    o.multi_download_bytes  = state().multi_download_bytes;
    o.batch_split_sites     = state().batch_split_sites;
    o.fence_wait_count      = state().fence_wait_count;
    // R5：fence 分项（rhi 侧实时读取；telemetry 仅保留总字段供兼容）
    o.fence_wait_batch_tail = rhi::fence_wait_count(rhi::fence_wait_kind::batch_tail);
    o.fence_wait_transfer   = rhi::fence_wait_count(rhi::fence_wait_kind::transfer);
    o.fence_wait_other      = rhi::fence_wait_count(rhi::fence_wait_kind::other);
    // 覆盖为 rhi 实时总计（与分项同源，保证 分项之和 ≡ 总）
    o.fence_wait_count      = rhi::fence_wait_count();
    // R8：分段墙钟
    o.segment_ms            = state().segment_ms;
    return o;
}

// ==============================================================================
// DX1：Prologue 批量上传观测
// ==============================================================================

prologue_upload_scope::prologue_upload_scope() {
    ++t_prologue_upload_depth;
}

prologue_upload_scope::~prologue_upload_scope() {
    if (t_prologue_upload_depth > 0) --t_prologue_upload_depth;
}

bool in_prologue_upload() {
    return t_prologue_upload_depth > 0;
}

void note_prologue_upload(uint64_t bytes) {
    std::lock_guard<std::mutex> lk(state().mtx);
    ++state().prologue_upload_count;
    state().prologue_upload_bytes += bytes;
}

uint64_t gpu_prologue_upload_count() {
    std::lock_guard<std::mutex> lk(state().mtx);
    return state().prologue_upload_count;
}

uint64_t gpu_prologue_upload_bytes() {
    std::lock_guard<std::mutex> lk(state().mtx);
    return state().prologue_upload_bytes;
}

// ==============================================================================
// DX2：关批拆分 + 多缓冲合并读回
// ==============================================================================

void note_batch_split(const char* site) {
    std::lock_guard<std::mutex> lk(state().mtx);
    ++state().batch_split_count;
    // N3：按调用点分桶（无 site ⇒ "unscoped"）
    const std::string site_s = (site != nullptr) ? std::string(site) : std::string("unscoped");
    ++state().batch_split_sites[site_s];
}

uint64_t gpu_batch_split_count() {
    std::lock_guard<std::mutex> lk(state().mtx);
    return state().batch_split_count;
}

std::map<std::string, uint64_t> gpu_batch_split_sites() {
    std::lock_guard<std::mutex> lk(state().mtx);
    return state().batch_split_sites;
}

void note_multi_download(uint64_t bytes) {
    std::lock_guard<std::mutex> lk(state().mtx);
    ++state().multi_download_count;
    state().multi_download_bytes += bytes;
}

uint64_t gpu_multi_download_count() {
    std::lock_guard<std::mutex> lk(state().mtx);
    return state().multi_download_count;
}

uint64_t gpu_multi_download_bytes() {
    std::lock_guard<std::mutex> lk(state().mtx);
    return state().multi_download_bytes;
}

// ==============================================================================
// R8：分段墙钟计时
// ==============================================================================

void note_segment_ms(const char* segment, uint64_t ms) {
    if (!segment) return;
    std::lock_guard<std::mutex> lk(state().mtx);
    state().segment_ms[segment] += ms;
}

std::map<std::string, uint64_t> gpu_segment_ms() {
    std::lock_guard<std::mutex> lk(state().mtx);
    return state().segment_ms;
}

segment_timer::segment_timer(const char* segment)
    : segment_(segment), t0_(std::chrono::steady_clock::now()) {}

segment_timer::~segment_timer() {
    const auto t1 = std::chrono::steady_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0_).count();
    note_segment_ms(segment_, ms > 0 ? static_cast<uint64_t>(ms) : 0ull);
}

// ==============================================================================
// 公共
// ==============================================================================

void reset_gpu_telemetry() {
    std::lock_guard<std::mutex> lk(state().mtx);
    state().fallbacks.clear();
    state().rb_attempts.clear();
    state().rb_successes.clear();
    state().rb_attempts_total  = 0;
    state().rb_successes_total = 0;
    state().flush_count           = 0;
    state().bytes_up              = 0;
    state().bytes_down            = 0;
    state().weight_reupload_count = 0;
    state().weight_reupload_bytes = 0;
    state().batch_io.clear();
    state().batch_io_bytes_down = 0;
    state().batch_io_bytes_up   = 0;
    state().batch_io_dl_sites.clear();
    state().batch_io_up_sites.clear();
    state().terminal_dl_ok        = 0;
    state().terminal_dl_mid_batch = 0;
    state().prologue_upload_count = 0;
    state().prologue_upload_bytes = 0;
    state().batch_split_count    = 0;
    state().multi_download_count = 0;
    state().multi_download_bytes = 0;
    state().batch_split_sites.clear();
    state().fence_wait_count     = 0;
    state().segment_ms.clear();
}

}  // namespace AI::neural_network::diagnostics
