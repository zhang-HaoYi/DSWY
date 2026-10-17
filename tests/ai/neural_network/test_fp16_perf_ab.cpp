// test_fp16_perf_ab.cpp - P5/P6 性能 A/B：OFF vs 路线A vs 路线B(native) 三臂
//
// ── 定位与依据 ──
//   方案书 `docs/compose/plans/2026-10-11-fp16-fp32-mixed-precision.md` §10 P5
//   + §9.2⑥ + §1（路线 A 收益定位）+ §8.2/§10 P6（路线 B native）。预期管理
//   （§10 P5 判据，修复轮⑤写死；P6 延伸照做）：
//     · 路线 A 的收益在显存 / IO / 带宽而非 GEMM 吞吐；
//     · 「A 达不到 1.6s」是正常结论、不是失败；
//     · 报告必须分列三项：①显存降幅 ②批内 IO 字节降幅 ③步耗时变化；
//       禁止用步耗时单项否定 A 路线；
//     · 冲 1.6s 主路=路线 B（native half 计算）——判据=计算段吞吐提升、向 1.6s
//       收敛量化；如实报告，不造达标叙事。
//
// ── 三臂语义（P6-B R3）──
//   · 臂 OFF：autocast=0（纯 fp32，OFF 轨零波及）。
//   · 臂 A（路线 A）：autocast=1 + 进程内 rhi::fp16_legacy_fp32=true 强制回退
//     （R1 的可变全局，pick_shader 恒选 `_fp16` = fp32 计算+fp16 存储）。
//   · 臂 B（路线 B native）：autocast=1 + rhi::fp16_legacy_fp32=false（默认）
//     且后端 native 可用（本机 RTX 5060 GL_NV_gpu_shader5=1 / DXC available=1
//     惰性探测）⇒ pick 选 `_fp16_native`。若 native 探测不可用则 B 臂退化为
//     路线 A 行为——RUN 行打印 native_avail 字段如实声明（不静默）。
//   · LEGACY 是运行时可变全局（fp16_env.h:41，test_gpu_c2f/test_fp16_ops 的
//     legacy_pin 同款 RAII）⇒ 三臂**同进程**交错，无需 env 子进程、无需
//     override API 扩展。
//
// ── 协议（同 exe 同构建；生产零改动，全走既有公开测量面）──
//   · 三臂顺序执行逐 rep 配对交错（O1,A1,B1,O2,A2,B2,…；首跑恒 OFF，时间
//     漂移在三臂间均摊，报告贴逐 rep 原始数供判读）。三臂同 seed 同配置同
//     数据同构建，仅 autocast/legacy 不同。
//     臂/rep 间资源释放重建（r3 教训「双臂并持 97-98% 显存」）：每 rep 的
//     DAGTrainer 局部作用域析构后 compute_context::shutdown() → 下一 rep 重新
//     initialize——池残留物理释放、每 rep 均为冷启动（着色器缓存一并清，
//     `_fp16` / `_fp16_native` 名空间不跨臂串扰）。
//   · **固定批数窗口口径（时长压缩版）**：epochs 恒 1（单轮跑完即窗口），计时
//     由批序号切窗——批 1..W=暖机剔除（着色器编译/首次权重上传/升频，W 默认 5），
//     批 W+1..W+M=测量主指标（M 默认 30，argv win=W:M 可调）；train 子采样 =
//     (W+M)×batch 恰好 W+M 整批（单臂目标 ≤10min、整套 ≤30min 的时长约束下，
//     性能计时不需要收敛/全数据集——实测口径如实入报告）。
//   · 数据：apple（DetectDataset 4 参先例 test_yolov8_gen_gap_probe.cpp:240-243；
//     根目录两段回退先例 test_yolov8_fp16_e2e.cpp:947-953）；子采样先例
//     fp16_e2e SmokeAppleDataset——三臂同窗口公平；批加载在 epoch 循环前一次性
//     物化，逐批耗时行不含解码。
//   · 网络 YOLOV8N_JSON + operator_fusion=false（demo GPU 分支同款）+
//     build(config,&ds)（num_classes="auto" 由 build 从数据集解析）。
//   · val_interval=0、log_every=1（逐批耗时行）、visualize/vis_cfg/export/
//     checkpoint/test 全关——只测窗口步耗时。
//   · batch 默认 8：attempt1 已实测 batch=20 于 OFF rep1 首轮 batch1 后
//     DXGI_ERROR_DEVICE_REMOVED（描述符堆/缓冲分配失败，EXIT=1，日志
//     %TEMP%\p5ab_batch20.log）；r3 亦有 batch16 fence 超时→device removed
//     史（fp16_e2e 头注 :206-210）⇒ 按任务「20→8 降档」口径直接落 8，
//     两次尝试（20 崩 / 8）分别如实报告，不静默。
//   · 后端：argv backend=dx12（默认）|gl；device=RHI。GL 可选（本机间歇 65542
//     虚拟显示故障，初始化失败按 G-2 口径记录保持绿不判失败）。
//   · reps 默认 3（smoke 先 reps=1 验证三项采数，再定重复次数），argv reps= 可调。
//
// ── 测量三项（方案 §10 P5 分列要求；全部既有公开面，生产零改动）──
//   ① 显存 = compute_context::query_vram()（方案 §12.1）：臂前（init 后）/
//      逐 epoch 钩子（TrainConfig::on_epoch_end，0e43793b 观测钩子；epochs=1
//      ⇒ 单轮末、trainer 在场、步末态+池驻留高水位——无批级钩子，属既有公开面
//      限制如实注明）/ 臂后（trainer 析构后、池 pending 态）采样 +
//      buffer_pool::stats_summary() 只读。GL 后端 NVX 报的是全卡用量（含并行
//      负载），DX12 DXGI 报本进程用量——如实注明口径。
//   ② 批内 IO 字节 = diagnostics::gpu_observation_snapshot()（note_batch_io
//      记账面；方案 §10 P2「批内 IO 字节观测应随存储减半」）：bytes_up /
//      bytes_down 总量 + 分项（prologue_upload / weight_reupload /
//      multi_download）+ batch_io 事件计数（T-P1A 目标趋 0——note_batch_io 的
//      字节并入 bytes_up/down，事件计数单独列）。**整 run 累计÷总批数=每步字节**
//      （计数器无批窗快照面，含暖机批——三臂同窗口径互相公平，如实注明）。
//   ③ 步耗时 = 逐批「… | X.Xs」行（log_every=1，0.1s 打印粒度，**批 W+1..W+M
//      窗口中位/均值/极值为主指标**，逐 rep 贴原始样本）+ 全轮均值
//      （timing.total_seconds÷总批，含暖机，参照列）+ segment_ms 分项/步
//      （prologue_upload / compute_batch / close_drain / terminal_dl /
//      grad_epilogue / cpu_taa_loss / opt_step，gpu_observation_snapshot 直读，
//      整 run÷总批含暖机）。路线 B 判据看 compute_batch 段（计算吞吐）。
//      【方案冲突实况】§9.2⑥ 指名 TrainResult.timing avg_batch_seconds/
//      epoch_times——实读 dag_trainer.cpp：run() 只写 timing.total_seconds
//      （:2061），epoch_times 从未 push、avg_batch_seconds/avg_epoch_seconds
//      恒 0（死字段）⇒ 该字段记 N/A，步耗时以逐批行为主 + total_seconds 参照；不改生产。
//
// ── 环境记录与归因隔离 ──
//   · 跑前打印 HEAD（.git/HEAD 只读解析）、后端、GPU 型号（RHI device_info
//     device_name 探针）、协议参数、native 探测结果（dx12_native_fp16_available
//     惰性查询后缓存）；nvidia-smi 本机 PATH 不可得 → 利用率 N/A 如实。
//   · 与 3.9→4.2 s/step 回退取证隔离：只报本进程内 A−OFF / B−OFF / B−A 差值，
//     不做跨 exe 归因。
//   · 用户并行轮次干扰：三臂同构建同负载互相公平；绝对值含干扰，报告声明。
//
// ── 输出 ──
//   · 控制台 [P6-AB] 结构化行（ENV/RUN/SEG/ARM/三项汇总/预期管理）。
//   · 落盘 <exe目录>/p6_perf_ab_{backend}.md（= build/tests/Release/neural_network/
//     产物不入 git；**勿覆盖 P5 备份 p5_perf_ab_dx12.md**），每 rep 完成即整文件
//     重写（中途崩溃保留已完成数据），末尾三项分列汇总 + 预期管理声明。
//
// ── 用例门槛（结构断言；不断言性能方向）──
//   无参（CTest）：跳过绿——性能跑超时敏感，显式 argv[1]=run 才跑（add_test
//   仅登记）。有参 run：各 rep 跑通 / A 与 B 臂钩子实测 fp16_storage()==true
//   （开启有效性——否则测的不是 ON 语义）/ OFF 臂恒 false（OFF 纯度）/
//   fence_wait>0（GPU 确在提交）/ 稳态样本非空。B 相对 A 更快/更慢、IO 降幅
//   大小=测量结果不是测试判据（预期管理归方案 §10 P5/P6，禁止用步耗时单项
//   否定任一路线）。
//
// ── 红线 ──
//   生产 src/include 零改动；不 git add/commit；不开全局 log_enable（DX12
//   [DEBUG] 洪流已知）；loss 白名单 / RHI 公有接口 / 方案与计划文档不动；
//   用户并行文件（run_yolov8 / train_yolov8 / test_yolov8_fp16_e2e / h_list.txt）
//   零触碰；不改 ε（本文件无 ε）；不碰 c2f pin。

#include "debug/test.hpp"
#include "rhi/force_register_all.h"
#include "rhi/buffer_pool.h"
#include "rhi/fp16_env.h"   // P6-B R3：rhi::fp16_legacy_fp32 进程内 LEGACY pin

#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/compute/gpu_path_telemetry.h"
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/config/config_parser.h"
#include "AI/neural_network/core/config.h"
// 顺序坑（gen_gap 同款）：registry 头在任何可能引入 ::runtime 的头之前
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/loss/yolov8_loss.h"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/data/detect_dataset.h"

#include "message/print.hpp"
#include "thread/pool.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

using namespace AI::neural_network;
using AI::neural_network::training::TrainConfig;
using AI::neural_network::training::TrainResult;

namespace {

// ═══════════════════════════════════════════════════════════════════════════
// 协议常量与 argv 参数
// ═══════════════════════════════════════════════════════════════════════════
bool g_run = false;                    // argv 含 "run" 才执行重负载（CTest 防超时）
bool g_probe_md = false;               // argv "probe-md"：只做数据/配置/md 路径自检（秒级）
size_t g_batch = 8;                    // 固定批数窗口口径下默认 8（batch20 本机
                                       // device removed 已取证=attempt1；20→8 降档）
int g_epochs = 1;                      // 固定窗口口径：epochs 恒 1（main 强制），
                                       // 计时窗由批序号决定（见 g_warmup_batches）
int g_reps = 3;                        // 每臂轮数（smoke 用 reps=1）
int g_warmup_batches = 5;              // 每 run 暖机批数（批 1..W 剔除；首编译/首传在窗内）
int g_measure_batches = 30;            // 每 run 计时测量批数（批 W+1..W+M 为主指标）
size_t g_train_n = 0;                  // train 子采样 = (W+M)×batch（main 计算；0=未设）
rhi::backend_type g_be = rhi::backend_type::directx12;
const char* g_be_short = "dx12";       // md 文件名用
const char* g_be_name = "directx12";
std::string g_exe_dir;                 // 保留：仅作调试显示（UTF-8 字节，main 填）
std::filesystem::path g_exe_path_dir;  // exe 目录全程 path（宽字符内部表示，杜绝
                                       // 窄化往返——attempt 批次实测两次编码事故：
                                       // ① ofstream(窄串) ACP≠UTF-8 打不开；
                                       // ② path.string() 往返可抛 EILSEQ "No mapping…"）
std::string g_dev_name;                // device_info.device_name（探针初始化后回填）
double g_dev_vram_mb = -1.0;           // dedicated_video_memory（best-effort）

// path → 可打印 UTF-8 串（u8string 可编码任意码点，不抛 EILSEQ；仅日志用）
std::string path_u8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(u8.begin(), u8.end());
}

constexpr size_t kImgSize = 640;
constexpr size_t kCacheSize = 32;
constexpr unsigned kSeed = 42;         // demo TrainConfig 默认 seed
// （train 子采样 g_train_n / 暖机与测量批数见上方 argv 参数——固定批数窗口口径）

// 稳定分段键（gpu_path_telemetry.h note_segment_ms 注释原文；用户 T2-D 提交
// 534ad53b 新增 11 独占键但旧 7 键零移动——本报告用旧 7 键 + 其分项和不变式）
const char* kSegKeys[] = {
    "prologue_upload", "compute_batch", "close_drain", "terminal_dl",
    "grad_epilogue", "cpu_taa_loss", "opt_step",
};
constexpr int kNSeg = 7;

std::string apple_root() {
    const std::string ex = std::string(SOURCE_DIR) +
        "/examples/yolov8_demo/res/datasets/apple-forked-on-8-25-2026coco";
    if (std::filesystem::exists(ex + "/annotations/instances.json")) return ex;
    return std::string(SOURCE_DIR) +
           "/build/bin/Release/yolov8_demo/res/datasets/apple-forked-on-8-25-2026coco";
}

// apple train 子采样（fp16_e2e SmokeAppleDataset 覆写先例同法）：
// g_train_n = (暖机W+测量M)×batch ⇒ 恰好 W+M 个整批（epochs=1 单轮跑完即窗口）
class PerfAppleDataset : public data::DetectDataset {
public:
    using data::DetectDataset::DetectDataset;
    std::vector<size_t> indices_by_split(const std::string& split) const override {
        std::vector<size_t> v = data::DetectDataset::indices_by_split(split);
        if (split == "train" && v.size() > g_train_n) v.resize(g_train_n);
        return v;
    }
};

void register_yolov8_loss() {
    if (!registry::LossRegistry::is_registered("yolov8")) {
        registry::LossRegistry::register_loss(
            "yolov8",
            []() -> std::unique_ptr<LossBase> {
                return std::make_unique<loss::Yolov8Loss>();
            });
    }
}

// ═══════════════════════════════════════════════════════════════════════════
// MES 输出回调捕获（逐批耗时行 + epoch 汇总行；guard 复位防跨用例污染）
//   回调为叠加式（print.cpp:796-802：回调后仍写 console）——控制台输出不丢。
//   只收含 "Epoch " 的行（log_every=1 逐批 + 每轮汇总），其余丢弃控内存。
// ═══════════════════════════════════════════════════════════════════════════
std::mutex g_log_mtx;
std::vector<std::string> g_log_lines;
std::function<void(MES::print_type, const std::string&)> g_prev_cb;
bool g_cb_installed = false;

void install_log_callback() {
    if (g_cb_installed) return;
    g_prev_cb = MES::get_output_callback();
    MES::set_output_callback([](MES::print_type, const std::string& s) {
        if (s.find("Epoch ") != std::string::npos) {
            std::lock_guard<std::mutex> lk(g_log_mtx);
            g_log_lines.push_back(s);
        }
    });
    g_cb_installed = true;
}
void uninstall_log_callback() {
    if (!g_cb_installed) return;
    MES::set_output_callback(g_prev_cb);
    g_cb_installed = false;
}
void clear_log_lines() {
    std::lock_guard<std::mutex> lk(g_log_mtx);
    g_log_lines.clear();
}
std::vector<std::string> take_log_lines() {
    std::lock_guard<std::mutex> lk(g_log_mtx);
    return g_log_lines;
}

// ── 行解析 ──────────────────────────────────────────────────────────────────
// 末段耗时：行形如 "… | X.Xs"（批行与汇总行同构）——取最后一个 " | " 之后的
// 秒数；loss 段即使含空格也不含 " | "（rfind 取末段即安全），解析失败计数上报。
bool parse_last_sec(const std::string& s, float& out) {
    auto pos = s.rfind(" | ");
    if (pos == std::string::npos) return false;
    const std::string tail = s.substr(pos + 3);
    try {
        size_t idx = 0;
        float v = std::stof(tail, &idx);
        if (idx == 0) return false;
        // 尾随允许 's'（"4.2s"）或空白；其余后缀（如 "4.2sXXX"）不认
        size_t j = idx;
        while (j < tail.size() && (tail[j] == ' ' || tail[j] == '\r')) ++j;
        if (j < tail.size() && tail[j] != 's') return false;
        out = v;
        return true;
    } catch (...) {
        return false;
    }
}
bool parse_epoch_no(const std::string& s, int& epoch_out) {
    auto pos = s.find("Epoch ");
    if (pos == std::string::npos) return false;
    return std::sscanf(s.c_str() + pos, "Epoch %d", &epoch_out) == 1;
}

// ── 统计小工具 ──────────────────────────────────────────────────────────────
template <typename T>
double median_of(std::vector<T> v) {
    if (v.empty()) return -1.0;
    std::sort(v.begin(), v.end());
    const size_t n = v.size();
    return (n % 2 == 1) ? static_cast<double>(v[n / 2])
                        : 0.5 * (static_cast<double>(v[n / 2 - 1]) +
                                 static_cast<double>(v[n / 2]));
}
double mean_of(const std::vector<float>& v) {
    if (v.empty()) return -1.0;
    double s = 0.0;
    for (float x : v) s += x;
    return s / static_cast<double>(v.size());
}
// 降幅%：(off-on)/off×100（正=ON 更小）；off 无效 → -999（打印 N/A）
double drop_pct(double off, double on) {
    if (off <= 0.0) return -999.0;
    return (off - on) / off * 100.0;
}

// ═══════════════════════════════════════════════════════════════════════════
// 显存采样（query_vram + 池 stats；失败字段 -1 不造数）
// ═══════════════════════════════════════════════════════════════════════════
struct VramSample {
    bool ok = false;
    double used_mb = -1.0;
    double total_mb = -1.0;
    int pct = -1;
    std::string pool = "none";
};
VramSample sample_vram() {
    VramSample vs;
    auto& ctx = compute::compute_context::instance();
    compute::compute_context::vram_info vi;
    if (ctx.query_vram(vi)) {
        vs.ok = true;
        vs.used_mb = static_cast<double>(vi.used_bytes) / (1024.0 * 1024.0);
        vs.total_mb = static_cast<double>(vi.total_bytes) / (1024.0 * 1024.0);
        vs.pct = vi.usage_pct;
    }
    if (auto bp = ctx.buffer_pool()) {
        std::string summary = bp->stats_summary();
        if (!summary.empty()) vs.pool = summary;
    }
    return vs;
}

// .git/HEAD 只读解析（best-effort；packed-refs 兜底，失败 = "unknown" 不造数）
std::string git_head(const std::string& src_dir) {
    std::ifstream hf(src_dir + "/.git/HEAD");
    if (!hf.is_open()) return "unknown";
    std::string line;
    if (!std::getline(hf, line)) return "unknown";
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    const std::string ref_prefix = "ref: ";
    if (line.rfind(ref_prefix, 0) != 0) return line;   // 直接 HEAD 哈希
    const std::string ref = line.substr(ref_prefix.size());
    std::ifstream rf(src_dir + "/.git/" + ref);
    if (rf.is_open() && std::getline(rf, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        if (!line.empty()) return line.substr(0, 12);
    }
    // packed-refs 兜底
    std::ifstream pf(src_dir + "/.git/packed-refs");
    while (pf.good() && std::getline(pf, line)) {
        if (line.empty() || line[0] == '#' || line[0] == '^') continue;
        auto sp = line.find(' ');
        if (sp != std::string::npos && line.substr(sp + 1) == ref) {
            return line.substr(0, sp).substr(0, 12);
        }
    }
    return "unknown";
}

// ═══════════════════════════════════════════════════════════════════════════
// 单 rep 运行记录
// ═══════════════════════════════════════════════════════════════════════════
struct HookSample {
    int epoch = 0;
    double vram_mb = -1.0;
    int pct = -1;
    bool fp16_flag = false;            // run 内 precision_scope 活跃期读取
    std::string pool;
};

struct RunRec {
    const char* arm = "OFF";           // "OFF" / "A"（路线A LEGACY pin）/ "B"（native）
    int rep = 0;
    bool ok = false;
    std::string err;
    bool legacy_pinned = false;        // 臂内 rhi::fp16_legacy_fp32 实测
    bool native_avail = false;         // 臂内后端 native 可用性（惰性查询后）

    // 轮次与步数
    int epochs_done = 0;
    int steps_per_epoch = 0;           // 从 "batch i/n" 行取权威 n
    int total_steps = 0;               // epochs_done × steps_per_epoch

    // 步耗时（来源①逐批行，0.1s 打印粒度）
    std::vector<float> step_warmup;    // 批 1..W（暖机，剔除但列出）
    std::vector<float> step_steady;    // 批 W+1..W+M（计时窗，主指标）
    // 步耗时（来源②epoch 汇总行墙钟 / steps_per_epoch；来源③钩子墙钟差分）
    std::vector<float> epoch_wall;     // 逐轮（含 epoch1）
    std::vector<double> hook_wall;     // 钩子相邻差分（epoch2 起才有意义）

    // 显存
    VramSample pre, post;              // 臂前（init 后）/ 臂后（trainer 析构后）
    std::vector<HookSample> hook;      // 逐 epoch 钩子采样
    double vram_peak_mb = -1.0;        // hook 中最大（稳态峰值）
    int vram_peak_pct = -1;
    std::string pool_peak = "none";

    // IO（note_batch_io 记账面）
    uint64_t bytes_up = 0, bytes_down = 0;
    uint64_t prologue_up = 0, weight_reup_bytes = 0, weight_reup_n = 0;
    uint64_t multi_dl_bytes = 0, multi_dl_n = 0;
    uint64_t batch_io_count = 0, batch_io_dl = 0, batch_io_wup = 0, batch_io_up = 0;

    // 分段（ms 累计）与同步
    uint64_t seg_ms[kNSeg] = {0, 0, 0, 0, 0, 0, 0};
    // 全部分段键快照（含用户 T2-D 提交 534ad53b 的 11 个独占键——旧 7 键只覆盖
    // 步墙钟 ~1/4，全键表把「未计时黑箱」显式列出；map 自带字典序，md 按量排序）
    std::map<std::string, uint64_t> seg_all;
    uint64_t seg_sum_all_ms = 0;        // Σ全部分段键（T2-D 口径：≈循环覆盖墙钟）
    uint64_t fence_total = 0, fence_bt = 0;
    uint64_t fallback_delta = 0;       // run 期间 gpu_fallback_total 增量

    // 训练参考
    float final_loss = 0.0f;
    float run_total_s = 0.0f;          // TrainResult.timing.total_seconds（唯一被填字段）
    int log_parse_fail = 0;            // "Epoch " 行解析失败计数（诚实上报）
    int window_overflow = 0;           // 窗外批计数（W+M 之后的批；epochs=1 应为 0）
};

// ── 每 rep：init/reset → sample pre → build+run（钩子采样）→ 析构 → sample post
//      → 快照遥测 → 解析行 → shutdown（完整释放，下一 rep 冷启动）──────────
// LEGACY pin RAII（test_gpu_c2f legacy_pin 同款；臂 A 设 true、臂 B 设 false）
struct legacy_pin_guard {
    explicit legacy_pin_guard(bool v) : prev(rhi::fp16_legacy_fp32) {
        rhi::fp16_legacy_fp32 = v;
    }
    ~legacy_pin_guard() { rhi::fp16_legacy_fp32 = prev; }
    legacy_pin_guard(const legacy_pin_guard&) = delete;
    legacy_pin_guard& operator=(const legacy_pin_guard&) = delete;
    bool prev;
};

RunRec run_one(const char* arm, int rep, const NetworkConfig& net,
                const data::DetectDataset& ds) {
    RunRec rec;
    rec.arm = arm;
    rec.rep = rep;
    const std::string arm_s(arm);
    const bool autocast = (arm_s != "OFF");           // A/B 均 autocast=1
    const bool legacy = (arm_s == "A");               // 臂 A 钉 LEGACY；B 关

    auto& ctx = compute::compute_context::instance();
    // 单例跨 rep 复用：上一 rep 已 shutdown；若残留别的后端先关（vram baseline 同款）
    if (ctx.available() && ctx.backend() != g_be) ctx.shutdown();
    if (!ctx.available()) {
        if (!ctx.initialize(g_be)) {
            rec.err = std::string("GPU 上下文初始化失败(") + g_be_name + "): " + ctx.last_error();
            print(MES::_err, "[P6-AB] arm={} rep={} {}", arm, rep, rec.err);
            return rec;
        }
    }
    if (!ctx.available()) {
        rec.err = "GPU 上下文不可用（初始化后仍 available()==false）";
        print(MES::_err, "[P6-AB] arm={} rep={} {}", arm, rep, rec.err);
        return rec;
    }

    // 遥测清零（本段计数从 0 起；vram baseline 同款三清）
    diagnostics::reset_gpu_telemetry();
    rhi::reset_fence_wait_count();
    if (ctx.dispatcher()) ctx.dispatcher()->reset_uav_barrier_count();
    const uint64_t fb0 = diagnostics::gpu_fallback_total();

    clear_log_lines();
    rec.pre = sample_vram();

    // 异常兜底：DXGI_ERROR_DEVICE_REMOVED 等设备级异常不得穿透丢弃已完成数据
    //（attempt1 batch20 实测会以 std::exception 形式冒出）——记录后继续走遥测/
    // shutdown；后续 rep 由 run_one 重新 initialize 自行恢复或如实失败。
    // LEGACY pin 覆盖整个 build+run 窗口（pick_shader 在首次 dispatch 消费，
    // 进程内全局可变——R1 语义；臂间经 guard 恢复，OFF 臂见缺省值）。
    try {
        legacy_pin_guard pin(legacy);
        rec.legacy_pinned = rhi::fp16_legacy_fp32;
        // native 可用性（惰性探测；DX12=DXC 预检、GL=扩展查询）。臂 A/ OFF 也
        // 查询一次以便报告声明「B 臂是否真走 native」——查询本身零副作用。
        rec.native_avail = (g_be == rhi::backend_type::directx12)
            ? rhi::dx12_native_fp16_available_lazily()
            : rhi::gl_native_fp16_available_lazily();

        training::DAGTrainer trainer;
        auto built = trainer.build(net, &ds);
        if (!built.ok()) {
            rec.err = "build 失败: " + built.message();
            print(MES::_err, "[P6-AB] arm={} rep={} {}", arm, rep, rec.err);
            ctx.shutdown();
            return rec;
        }

        TrainConfig cfg;
        cfg.epochs = g_epochs;
        cfg.batch_size = g_batch;
        cfg.device = compute::compute_device::RHI;
        cfg.log_every = 1;             // 逐批耗时行（来源①）
        cfg.seed = kSeed;
        cfg.learning_rate = 0.01f;     // demo 默认（train_yolov8.cpp:210 先例）
        cfg.optimizer = "sgd";
        cfg.weight_decay = 0.0005f;
        cfg.lr_scheduler_type = "cosine";
        cfg.warmup_epochs = 3;
        cfg.warmup_lr = 0.001f;
        cfg.final_lr = 0.0001f;
        cfg.val_interval = 0;          // 只测稳态步耗时
        cfg.visualize = false;
        cfg.test_on_finish = false;
        cfg.model_name = std::string("p6ab_") + arm + "_" + std::to_string(rep);
        cfg.autocast = autocast;       // A/B 同 autocast=1，仅 legacy 不同
        // 逐 epoch 显存水位 + precision_scope 活跃性 + 钩子墙钟（0e43793b 钩子，纯观测）
        std::chrono::steady_clock::time_point hook_prev{};
        bool hook_have_prev = false;
        cfg.on_epoch_end = [&](int done) {
            HookSample hs;
            hs.epoch = done;
            auto vs = sample_vram();
            hs.vram_mb = vs.used_mb;
            hs.pct = vs.pct;
            hs.pool = vs.pool;
            hs.fp16_flag = ctx.fp16_storage();
            const auto now = std::chrono::steady_clock::now();
            if (hook_have_prev) {
                rec.hook_wall.push_back(
                    std::chrono::duration<double>(now - hook_prev).count());
            }
            hook_prev = now;
            hook_have_prev = true;
            rec.hook.push_back(hs);
        };

        print(MES::_inf, "[P6-AB] run start arm={} rep={} autocast={} legacy={} "
              "native_avail={} batch={} epochs={} backend={}",
              arm, rep, autocast ? 1 : 0, legacy ? 1 : 0,
              rec.native_avail ? 1 : 0, g_batch, g_epochs, g_be_name);

        auto r = trainer.run(ds, cfg);
        if (!r.ok()) {
            rec.err = "run 失败: " + r.message();
            print(MES::_err, "[P6-AB] arm={} rep={} {}", arm, rep, rec.err);
            // 继续走遥测快照与 shutdown（保留已采到的数据）
        } else if (!r.value().ok) {
            rec.err = "训练未成功: " + r.value().message;
            print(MES::_err, "[P6-AB] arm={} rep={} {}", arm, rep, rec.err);
        } else {
            rec.ok = true;
            rec.final_loss = r.value().final_loss;
            rec.run_total_s = r.value().timing.total_seconds;
        }
    } // DAGTrainer 析构：全部 GpuTensor 回池（臂间不并持，r3 教训）；pin 恢复缺省
    catch (const std::exception& e) {
        rec.err = std::string("训练异常(设备移除/内部): ") + e.what();
        print(MES::_err, "[P6-AB] arm={} rep={} {}", arm, rep, rec.err);
    } catch (...) {
        rec.err = "训练异常(非 std::exception)";
        print(MES::_err, "[P6-AB] arm={} rep={} {}", arm, rep, rec.err);
    }

    rec.post = sample_vram();          // trainer 析构后、池残留态

    // ── 遥测快照 ──
    const auto obs = diagnostics::gpu_observation_snapshot();
    rec.bytes_up = obs.bytes_up;
    rec.bytes_down = obs.bytes_down;
    rec.prologue_up = obs.prologue_upload_bytes;
    rec.weight_reup_bytes = obs.weight_reupload_bytes;
    rec.weight_reup_n = obs.weight_reupload_count;
    rec.multi_dl_bytes = obs.multi_download_bytes;
    rec.multi_dl_n = obs.multi_download_count;
    rec.batch_io_count = obs.batch_io_count;
    rec.batch_io_dl = obs.batch_io_download;
    rec.batch_io_wup = obs.batch_io_weight_upload;
    rec.batch_io_up = obs.batch_io_upload;
    for (int i = 0; i < kNSeg; ++i) {
        auto it = obs.segment_ms.find(kSegKeys[i]);
        rec.seg_ms[i] = (it == obs.segment_ms.end()) ? 0ull : it->second;
    }
    rec.seg_all = obs.segment_ms;
    rec.seg_sum_all_ms = 0;
    for (const auto& kv : rec.seg_all) rec.seg_sum_all_ms += kv.second;
    rec.fence_total = rhi::fence_wait_count();
    rec.fence_bt = rhi::fence_wait_count(rhi::fence_wait_kind::batch_tail);
    rec.fallback_delta = diagnostics::gpu_fallback_total() - fb0;

    // ── 解析捕获行 ──
    const auto lines = take_log_lines();
    int epoch_seen_max = 0;
    for (const auto& s : lines) {
        int ep = 0;
        if (!parse_epoch_no(s, ep)) { ++rec.log_parse_fail; continue; }
        epoch_seen_max = std::max(epoch_seen_max, ep);
        float sec = 0.0f;
        if (!parse_last_sec(s, sec)) { ++rec.log_parse_fail; continue; }
        if (s.find("batch ") != std::string::npos) {
            // 固定批数窗口：批 1..W=暖机（首编译/首传/升频在窗内剔除），
            // W+1..W+M=测量；窗外批（理论上 epochs=1 不会出现）计数上报不计时
            auto bp = s.find("batch ");
            int bi = 0, bn = 0;
            if (std::sscanf(s.c_str() + bp, "batch %d/%d", &bi, &bn) == 2 && bn > 0) {
                rec.steps_per_epoch = std::max(rec.steps_per_epoch, bn);
                if (bi <= g_warmup_batches) {
                    rec.step_warmup.push_back(sec);
                } else if (bi <= g_warmup_batches + g_measure_batches) {
                    rec.step_steady.push_back(sec);
                } else {
                    ++rec.window_overflow;
                }
            } else {
                ++rec.log_parse_fail;
            }
        } else if (s.find("汇总") != std::string::npos) {
            rec.epoch_wall.push_back(sec);
        }
    }
    rec.epochs_done = std::max<int>(static_cast<int>(rec.epoch_wall.size()), epoch_seen_max);
    if (rec.steps_per_epoch > 0 && rec.epochs_done > 0) {
        rec.total_steps = rec.steps_per_epoch * rec.epochs_done;
    }
    // hook_wall：钩子相邻墙钟差分（首个钩子只建立基准不入列 ⇒ 元素 i 对应
    // epoch i+2 的整轮墙钟，含上轮钩子后的 checkpoint/val 空档——val_interval=0
    // 时该空档≈0；epoch1 的 run setup 不入列，语义与汇总行对齐）

    // 峰值（逐 epoch 采样最大）
    for (const auto& hs : rec.hook) {
        if (hs.vram_mb >= 0.0 && hs.vram_mb > rec.vram_peak_mb) {
            rec.vram_peak_mb = hs.vram_mb;
            rec.vram_peak_pct = hs.pct;
            rec.pool_peak = hs.pool;
        }
    }

    // ── 完整释放（池残留物理回收；下一 rep 冷启动）──
    ctx.shutdown();
    return rec;
}

// ═══════════════════════════════════════════════════════════════════════════
// 臂聚合（中位数为主；逐 rep 原始数单独成表）
// ═══════════════════════════════════════════════════════════════════════════
struct ArmAgg {
    int reps_ok = 0;
    std::vector<float> step_pooled;        // 稳态样本跨 rep 合并（主指标）
    std::vector<double> rep_step_med;
    std::vector<double> rep_vram_peak;
    std::vector<double> rep_io_step;       // (up+down)/step，MB
    std::vector<double> rep_up_step;       // bytes_up/step，MB
    std::vector<double> rep_down_step;
    std::vector<double> rep_epoch_step;    // 汇总行 wall：epochs≥2 时 epoch2+ 每步（epochs=1 恒空→N/A）
    std::vector<double> rep_runavg;        // run_total_s/total_steps（全轮均值，含暖机——口径不同仅作参照）
    uint64_t batch_io_events = 0;
    double seg_step[kNSeg] = {-1, -1, -1, -1, -1, -1, -1};  // med(seg_ms/step)
    // 全分段键（含 T2-D 新键）：键→每步 ms 中位
    std::map<std::string, double> seg_all_step;
    double seg_sum_step = -1;           // Σ全部键/步 中位
    // 汇总值
    double step_med = -1, step_mean = -1;
    double vram_peak_med = -1, io_step_med = -1;
    double up_step_med = -1, down_step_med = -1, epoch_step_med = -1, runavg_med = -1;
};

double mb(uint64_t bytes) {
    return static_cast<double>(bytes) / (1024.0 * 1024.0);
}

ArmAgg aggregate(const std::vector<RunRec>& recs, const char* arm) {
    ArmAgg a;
    std::vector<double> seg_acc[kNSeg];
    std::map<std::string, std::vector<double>> seg_all_acc;
    std::vector<double> seg_sum_acc;
    for (const auto& r : recs) {
        if (r.arm != std::string(arm) || !r.ok) continue;
        ++a.reps_ok;
        a.step_pooled.insert(a.step_pooled.end(), r.step_steady.begin(), r.step_steady.end());
        if (!r.step_steady.empty()) a.rep_step_med.push_back(median_of(r.step_steady));
        if (r.vram_peak_mb >= 0.0) a.rep_vram_peak.push_back(r.vram_peak_mb);
        if (r.total_steps > 0) {
            a.rep_io_step.push_back(mb(r.bytes_up + r.bytes_down) / r.total_steps);
            a.rep_up_step.push_back(mb(r.bytes_up) / r.total_steps);
            a.rep_down_step.push_back(mb(r.bytes_down) / r.total_steps);
            for (int i = 0; i < kNSeg; ++i) {
                seg_acc[i].push_back(static_cast<double>(r.seg_ms[i]) / r.total_steps);
            }
            for (const auto& kv : r.seg_all) {
                seg_all_acc[kv.first].push_back(
                    static_cast<double>(kv.second) / r.total_steps);
            }
            seg_sum_acc.push_back(static_cast<double>(r.seg_sum_all_ms) /
                                  r.total_steps);
            // 汇总行交叉验证：仅 epochs≥2 有 epoch2+（epochs=1 恒空 → N/A）
            std::vector<double> per_ep;
            if (r.epoch_wall.size() >= 2) {
                for (size_t e = 1; e < r.epoch_wall.size(); ++e) {
                    per_ep.push_back(static_cast<double>(r.epoch_wall[e]) /
                                     r.steps_per_epoch);
                }
            }
            if (!per_ep.empty()) a.rep_epoch_step.push_back(median_of(per_ep));
            // 全轮均值参照（run_total/总批，**含暖机**——与测量窗中位不同口径，仅参照）
            if (r.run_total_s > 0.0f) {
                a.rep_runavg.push_back(static_cast<double>(r.run_total_s) /
                                       r.total_steps);
            }
        }
        a.batch_io_events += r.batch_io_count;
    }
    a.step_med = median_of(a.step_pooled);
    a.step_mean = mean_of(a.step_pooled);
    a.vram_peak_med = median_of(a.rep_vram_peak);
    a.io_step_med = median_of(a.rep_io_step);
    a.up_step_med = median_of(a.rep_up_step);
    a.down_step_med = median_of(a.rep_down_step);
    a.epoch_step_med = median_of(a.rep_epoch_step);
    a.runavg_med = median_of(a.rep_runavg);
    for (int i = 0; i < kNSeg; ++i) a.seg_step[i] = median_of(seg_acc[i]);
    for (const auto& kv : seg_all_acc) a.seg_all_step[kv.first] = median_of(kv.second);
    a.seg_sum_step = median_of(seg_sum_acc);
    return a;
}

// ═══════════════════════════════════════════════════════════════════════════
// 报告落盘（每 rep 完成后整文件重写：中途崩溃保留已完成数据）
// ═══════════════════════════════════════════════════════════════════════════
std::string fmt_pct(double p) {
    if (p <= -998.0) return "N/A";
    char b[32];
    std::snprintf(b, sizeof(b), "%.1f%%", p);
    return b;
}

std::filesystem::path report_path() {
    // 全程 path（宽字符）：仓库路径含中文，任何「path→窄串→fopen」往返都会撞
    // 编码（attempt-batch8 窄串打开 ENOENT；probe EILSEQ "No mapping…"）。
    // P6：新名 p6_perf_ab_*.md，勿覆盖 P5 备份 p5_perf_ab_dx12.md。
    return g_exe_path_dir / ("p6_perf_ab_" + std::string(g_be_short) + ".md");
}

void write_report(const std::vector<RunRec>& recs, const ArmAgg& off,
                  const ArmAgg& arm_a, const ArmAgg& arm_b,
                  const std::string& ds_info) {
    std::ofstream f(report_path(), std::ios::trunc);   // path 重载 → 宽字符打开
    if (!f.is_open()) {
        print(MES::_err, "[P6-AB] 报告打开失败: {}", path_u8(report_path()));
        return;
    }
    const auto now_t = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    char tbuf[64];
    std::tm tm_buf{};
#ifdef _WIN32
    localtime_s(&tm_buf, &now_t);
#else
    localtime_r(&tm_buf, &now_t);
#endif
    std::strftime(tbuf, sizeof(tbuf), "%Y-%m-%d %H:%M:%S", &tm_buf);

    // native 探测声明（任一成功 rep 的字段；空 recs 时 unknown）
    bool any_native = false, any_legacy = false;
    for (const auto& r : recs) {
        if (r.native_avail) any_native = true;
        if (r.legacy_pinned) any_legacy = true;
    }

    f << "# P6 性能 A/B 报告 — 三臂：OFF vs 路线A(LEGACY) vs 路线B(native)\n\n";
    f << "- 后端: " << g_be_name << "（device=RHI）  生成时间: " << tbuf << "\n";
    f << "- GPU: " << (g_dev_name.empty() ? "unknown（初始化探针失败，见首跑日志）" : g_dev_name)
      << (g_dev_vram_mb > 0 ? " | dedicated=" + std::to_string(g_dev_vram_mb) + "MB" : "")
      << "\n";
    f << "- HEAD: " << git_head(SOURCE_DIR) << "（.git/HEAD 只读解析，best-effort）\n";
    f << "- 臂语义: OFF=autocast=0 | A=autocast=1+`rhi::fp16_legacy_fp32=true`（强制回退"
         "路线 A `_fp16`=fp32 计算+fp16 存储）| B=autocast=1+legacy=false+native 可用"
         "（惰性探测）⇒ pick `_fp16_native`；native_avail="
      << (any_native ? 1 : 0)
      << "（本机 RTX 5060 预期 GL_NV_gpu_shader5=1/DXC available=1；若 0 则 B 退化为"
         "路线 A 行为，如实声明不静默）\n";
    f << "- LEGACY 切换口径: 进程内可变全局 `rhi::fp16_legacy_fp32`（R1 语义，"
         "test_gpu_c2f/test_fp16_ops 的 legacy_pin 同款 RAII）——三臂同进程交错，"
         "无需 env 子进程；env `RHI_FP16_LEGACY_FP32` 仍为进程启动缺省，本测试用"
         "进程内 pin 覆盖臂窗口\n";
    f << "- 协议（固定批数窗口口径）: 数据=apple train 原序前 " << g_train_n
      << "（=(暖机W " << g_warmup_batches << "+测量M " << g_measure_batches << ")×batch"
      << g_batch << "，恰好 W+M=" << (g_warmup_batches + g_measure_batches)
      << " 整批）| batch=" << g_batch << " | epochs=" << g_epochs
      << "（单轮跑完即窗口）| 计时窗=批 " << (g_warmup_batches + 1) << ".."
      << (g_warmup_batches + g_measure_batches) << "（暖机批 1.." << g_warmup_batches
      << " 剔除：首编译/首传/升频）| reps=" << g_reps
      << " 臂 | seed=" << kSeed << " | YOLOV8N_JSON + operator_fusion=false | "
         "val_interval=0、vis/export/checkpoint/test 全关、log_every=1\n";
    f << "- 窗口径说明: 步耗时=计时窗中位/均值（主指标）；**显存**=epoch 钩子采样"
         "（epochs=1 即单轮末、trainer 在场、步末态含池驻留高水位）+臂前/臂后——"
         "无批级钩子，属既有公开面限制（如实注明）；**IO/分段字节与毫秒=整 run "
         "累计÷总批数**（note_batch_io/segment 计数无批窗快照面，含暖机批，三臂同窗"
         "口径互相公平）；全轮均值(run_total/总批)单列参照（含暖机，与计时窗不同口径）\n";
    f << "- 臂序: 逐 rep 配对交错 O1,A1,B1,O2,A2,B2,…（首跑恒 OFF；三臂同进程同构建"
         "同数据，仅 autocast/legacy 不同）；每 rep 间 DAGTrainer 析构 + "
         "compute_context shutdown→re-initialize（池残留物理释放 + 着色器缓存清，"
         "`_fp16`/`_fp16_native` 名空间不跨臂串扰）\n";
    f << "- 数据集: " << ds_info << "\n";
    f << "- 干扰声明: 三臂同构建同负载互比公平；**绝对值含跑机并行负载干扰**（用户并行"
         "轮次窗口内）；nvidia-smi 本机不可得 ⇒ GPU 利用率 N/A；**与 3.9→4.2 s/step "
         "跨 exe 取证隔离——本报告只给本进程内 A−OFF / B−OFF / B−A 差值**\n";
    f << "- 显存口径: DX12 = DXGI QueryVideoMemoryInfo（本进程）；GL = NVX（全卡，含"
         "其他进程）——跨后端不可比\n";
    f << "- 步耗时粒度: 逐批行打印 0.1s；中位数为主指标，均值/极值同列\n\n";

    // ── 逐 rep 原始数 ──
    f << "## 逐 rep 原始数\n\n";
    f << "| arm | rep | ok | legacy | native | spe | epochs | n_warm | n_steady | step中位s | step均值s | step min/max "
         "| 全轮均值s(含暖) | vram_pre MB | vram_peak MB(%) | vram_post MB | up MB/步 "
         "| down MB/步 | batch_io事件 | fence总/bt | fbΔ | fp16钩子 | loss | 解析失败/窗外 |\n";
    f << "|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|\n";
    for (const auto& r : recs) {
        f << "| " << r.arm << " | " << r.rep << " | " << (r.ok ? 1 : 0)
          << " | " << (r.legacy_pinned ? 1 : 0)
          << " | " << (r.native_avail ? 1 : 0)
          << " | " << r.steps_per_epoch << " | " << r.epochs_done
          << " | " << r.step_warmup.size()
          << " | " << r.step_steady.size()
          << " | " << median_of(r.step_steady)
          << " | " << mean_of(r.step_steady)
          << " | ";
        if (r.step_steady.empty()) f << "N/A";
        else {
            auto srt = r.step_steady;
            std::sort(srt.begin(), srt.end());
            f << srt.front() << "/" << srt.back();
        }
        f << " | ";
        f << (r.total_steps > 0 && r.run_total_s > 0.0f
                  ? static_cast<double>(r.run_total_s) / r.total_steps
                  : -1.0);
        f << " | " << r.pre.used_mb
          << " | " << r.vram_peak_mb << "(" << r.vram_peak_pct << "%)"
          << " | " << r.post.used_mb
          << " | " << (r.total_steps > 0 ? mb(r.bytes_up) / r.total_steps : -1.0)
          << " | " << (r.total_steps > 0 ? mb(r.bytes_down) / r.total_steps : -1.0)
          << " | " << r.batch_io_count
          << " | " << r.fence_total << "/" << r.fence_bt
          << " | " << r.fallback_delta
          << " | ";
        int h_on = 0, h_all = 0;
        for (const auto& hs : r.hook) { ++h_all; if (hs.fp16_flag) ++h_on; }
        f << h_on << "/" << h_all;
        f << " | " << r.final_loss << " | " << r.log_parse_fail << "/"
          << r.window_overflow << " |\n";
        if (!r.err.empty()) f << "\n> run 错误: " << r.err << "\n\n";
    }

    f << "\n### 逐批原始样本（s；warm=批1.." << g_warmup_batches
      << " 剔除，steady=批" << g_warmup_batches + 1 << ".."
      << g_warmup_batches + g_measure_batches << " 计时窗）\n\n";
    for (const auto& r : recs) {
        if (!r.ok) continue;
        f << "- " << r.arm << " rep" << r.rep << " steady=[";
        for (size_t i = 0; i < r.step_steady.size(); ++i)
            f << (i ? ", " : "") << r.step_steady[i];
        f << "] warmup=[";
        for (size_t i = 0; i < r.step_warmup.size(); ++i)
            f << (i ? ", " : "") << r.step_warmup[i];
        f << "]\n";
    }

    // 分段对比（三列）
    f << "\n### 分段每步耗时（ms/步，跨 rep 中位；segment_ms 直读）\n\n";
    f << "| 分段 | OFF | A(路线A) | B(native) | ΔA/OFF | ΔB/OFF | ΔB/A |\n"
         "|---|---|---|---|---|---|---|\n";
    for (int i = 0; i < kNSeg; ++i) {
        f << "| " << kSegKeys[i] << " | " << off.seg_step[i] << " | "
          << arm_a.seg_step[i] << " | " << arm_b.seg_step[i] << " | "
          << (off.seg_step[i] > 0 && arm_a.seg_step[i] >= 0
                  ? fmt_pct(drop_pct(off.seg_step[i], arm_a.seg_step[i]))
                  : std::string("N/A"))
          << " | "
          << (off.seg_step[i] > 0 && arm_b.seg_step[i] >= 0
                  ? fmt_pct(drop_pct(off.seg_step[i], arm_b.seg_step[i]))
                  : std::string("N/A"))
          << " | "
          << (arm_a.seg_step[i] > 0 && arm_b.seg_step[i] >= 0
                  ? fmt_pct(drop_pct(arm_a.seg_step[i], arm_b.seg_step[i]))
                  : std::string("N/A"))
          << " |\n";
    }
    f << "\n（变化列为降幅%：正 = 目标臂更小；cpu_taa_loss/opt_step 为 CPU 段，"
         "路线 A/B 预期基本不变——变与不变均如实列。**路线 B 判据看 compute_batch**"
         "（计算段吞吐））\n";

    // 全分段键表（按 max(OFF,A,B) 降序）
    {
        std::vector<std::pair<std::string, double>> rows;
        auto add_max = [&](const std::map<std::string, double>& m) {
            for (const auto& kv : m) {
                double mx = kv.second;
                auto ia = arm_a.seg_all_step.find(kv.first);
                auto ib = arm_b.seg_all_step.find(kv.first);
                if (ia != arm_a.seg_all_step.end()) mx = std::max(mx, ia->second);
                if (ib != arm_b.seg_all_step.end()) mx = std::max(mx, ib->second);
                rows.emplace_back(kv.first, mx);
            }
        };
        add_max(off.seg_all_step);
        add_max(arm_a.seg_all_step);
        add_max(arm_b.seg_all_step);
        std::sort(rows.begin(), rows.end(),
                  [](const auto& x, const auto& y) { return x.second > y.second; });
        // 去重（按键；sort 后同键不保证相邻——用 seen 集合）
        std::vector<std::pair<std::string, double>> uniq;
        {
            std::map<std::string, double> seen;
            for (const auto& kv : rows) {
                auto it = seen.find(kv.first);
                if (it == seen.end()) {
                    seen.emplace(kv.first, kv.second);
                    uniq.push_back(kv);
                }
            }
        }
        f << "\n### 全分段键每步耗时（ms/步，跨 rep 中位；Σ_all=循环覆盖墙钟，"
             "T2-D 口径）\n\n";
        f << "| 分段键 | OFF | A | B | ΔA/OFF | ΔB/OFF | ΔB/A |\n"
             "|---|---|---|---|---|---|---|\n";
        auto lookup = [](const std::map<std::string, double>& m, const std::string& k) {
            auto it = m.find(k);
            return it == m.end() ? -1.0 : it->second;
        };
        for (const auto& kv : uniq) {
            const double o = lookup(off.seg_all_step, kv.first);
            const double a = lookup(arm_a.seg_all_step, kv.first);
            const double b = lookup(arm_b.seg_all_step, kv.first);
            f << "| " << kv.first << " | " << o << " | " << a << " | " << b << " | "
              << (o >= 0 && a >= 0 ? fmt_pct(drop_pct(o, a)) : std::string("N/A"))
              << " | "
              << (o >= 0 && b >= 0 ? fmt_pct(drop_pct(o, b)) : std::string("N/A"))
              << " | "
              << (a >= 0 && b >= 0 ? fmt_pct(drop_pct(a, b)) : std::string("N/A"))
              << " |\n";
        }
        f << "| **Σ_all（覆盖合计）** | " << off.seg_sum_step << " | "
          << arm_a.seg_sum_step << " | " << arm_b.seg_sum_step << " | "
          << (off.seg_sum_step > 0 ? fmt_pct(drop_pct(off.seg_sum_step, arm_a.seg_sum_step))
                                   : std::string("N/A"))
          << " | "
          << (off.seg_sum_step > 0 ? fmt_pct(drop_pct(off.seg_sum_step, arm_b.seg_sum_step))
                                   : std::string("N/A"))
          << " | "
          << (arm_a.seg_sum_step > 0 ? fmt_pct(drop_pct(arm_a.seg_sum_step, arm_b.seg_sum_step))
                                     : std::string("N/A"))
          << " |\n";
        f << "\n（口径校验: 残差/步 = 全轮均值×1000 − Σ_all = OFF "
          << (off.runavg_med * 1000.0 - off.seg_sum_step) << " / A "
          << (arm_a.runavg_med * 1000.0 - arm_a.seg_sum_step) << " / B "
          << (arm_b.runavg_med * 1000.0 - arm_b.seg_sum_step)
          << " ms（≈0 ⇒ 分段覆盖≈100%%，T2-D 新键收口））\n";
    }

    // ── 三项分列汇总（三臂） ──
    f << "\n## 三项分列汇总（方案 §10 P5/P6；跨 rep 中位数）\n\n";
    f << "### ① 显存降幅（vram_peak，逐 epoch 钩子峰值中位）\n\n";
    f << "- OFF = " << off.vram_peak_med << " MB → A = " << arm_a.vram_peak_med
      << " MB（Δ=" << fmt_pct(drop_pct(off.vram_peak_med, arm_a.vram_peak_med))
      << "）→ B = " << arm_b.vram_peak_med
      << " MB（Δ vs OFF=" << fmt_pct(drop_pct(off.vram_peak_med, arm_b.vram_peak_med))
      << "，Δ vs A=" << fmt_pct(drop_pct(arm_a.vram_peak_med, arm_b.vram_peak_med))
      << "）\n";
    f << "- 逐 rep: OFF [" << [&]{
          std::string s; for (size_t i = 0; i < off.rep_vram_peak.size(); ++i)
              s += (i ? ", " : "") + std::to_string(off.rep_vram_peak[i]); return s; }()
      << "] / A [" << [&]{
          std::string s; for (size_t i = 0; i < arm_a.rep_vram_peak.size(); ++i)
              s += (i ? ", " : "") + std::to_string(arm_a.rep_vram_peak[i]); return s; }()
      << "] / B [" << [&]{
          std::string s; for (size_t i = 0; i < arm_b.rep_vram_peak.size(); ++i)
              s += (i ? ", " : "") + std::to_string(arm_b.rep_vram_peak[i]); return s; }()
      << "] MB\n\n";

    f << "### ② 批内 IO 字节降幅（note_batch_io 记账面，按步归一）\n\n";
    f << "- 合计/步: OFF = " << off.io_step_med << " MB → A = " << arm_a.io_step_med
      << " MB（Δ=" << fmt_pct(drop_pct(off.io_step_med, arm_a.io_step_med))
      << "）→ B = " << arm_b.io_step_med
      << " MB（Δ vs OFF=" << fmt_pct(drop_pct(off.io_step_med, arm_b.io_step_med))
      << "，Δ vs A=" << fmt_pct(drop_pct(arm_a.io_step_med, arm_b.io_step_med))
      << "）\n";
    f << "- upload/步: OFF = " << off.up_step_med << " → A = " << arm_a.up_step_med
      << " → B = " << arm_b.up_step_med << " MB\n";
    f << "- download/步: OFF = " << off.down_step_med << " → A = " << arm_a.down_step_med
      << " → B = " << arm_b.down_step_med << " MB\n";
    f << "- batch_io 事件数（批内违规 IO，T-P1A 目标 0；字节已并入 up/down）: OFF = "
      << off.batch_io_events << " / A = " << arm_a.batch_io_events
      << " / B = " << arm_b.batch_io_events << "\n\n";

    f << "### ③ 步耗时变化（计时窗逐批样本=批 " << (g_warmup_batches + 1) << ".."
      << (g_warmup_batches + g_measure_batches) << "，跨 rep 合并中位）\n\n";
    f << "- OFF = " << off.step_med << " s → A = " << arm_a.step_med
      << " s（Δ=" << fmt_pct(drop_pct(off.step_med, arm_a.step_med))
      << "）→ B = " << arm_b.step_med
      << " s（Δ vs OFF=" << fmt_pct(drop_pct(off.step_med, arm_b.step_med))
      << "，Δ vs A=" << fmt_pct(drop_pct(arm_a.step_med, arm_b.step_med))
      << "）；窗内均值 OFF/A/B = " << off.step_mean << " / " << arm_a.step_mean
      << " / " << arm_b.step_mean
      << " s；全轮均值(含暖机,参照) OFF/A/B = " << off.runavg_med << " / "
      << arm_a.runavg_med << " / " << arm_b.runavg_med << " s\n";
    f << "- **路线 B 判据=计算段吞吐提升**（compute_batch 降幅）+ 向 1.6s 收敛量化；"
         "本报告如实列数，不造达标叙事。\n";
    f << "- 分项见上表（分段每步 ms）；逐 rep 原始数见逐 rep 表\n\n";

    // ── 预期管理 ──
    f << "## 预期管理声明（方案 §10 P5/P6，修复轮⑤写死，照做）\n\n";
    f << "- 路线 A 的收益在**显存 / IO / 带宽**而非 GEMM 吞吐——**「A 路线达不到 1.6s」"
         "是正常结论、不是失败**；\n";
    f << "- 报告分列三项：显存降幅 / 批内 IO 字节降幅 / 步耗时变化——**禁止用步耗时单项"
         "否定 A 路线**；\n";
    f << "- 冲 1.6s 的主路是**路线 B（原生 fp16 计算）**——判据=compute_batch 段吞吐"
         "提升、向 1.6s 收敛量化；如实报告，**不造达标叙事**；\n";
    f << "- 本报告全程同 exe 同构建，只做进程内 A−OFF / B−OFF / B−A 差值，与 3.9→4.2 "
         "s/step 跨 exe 取证互不污染。\n\n";

    // ── 方案冲突 / 实况差异 ──
    f << "## 方案冲突 / 实况差异（如实登记）\n\n";
    f << "- **§9.2⑥ 指名 TrainResult.timing avg_batch_seconds/epoch_times —— 实况未填**："
         "dag_trainer.cpp:2061 只写 timing.total_seconds，epoch_times 从未 push、"
         "avg_batch_seconds/avg_epoch_seconds 恒 0（死字段）⇒ 记 N/A，步耗时改由"
         "逐批行（0.1s 粒度）/ 汇总行 epoch 墙钟 / 钩子墙钟三源承担 + segment_ms 分项；"
         "生产零改动（只回报）。\n";
    f << "- **§10 P2「批内 IO 字节观测（note_batch_io）」—— 实况 note_batch_io 记事件数**，"
         "字节并入 bytes_up/down 总量（gpu_path_telemetry.h:115-119）⇒ IO 字节以 "
         "bytes_up/down（含 Prologue/批外全部传输）承担并对拍；batch_io 事件数单列。\n";
    f << "- **nvidia-smi 不可得** ⇒ 跑中 GPU 利用率 N/A（不造数）。\n";
    f << "- GL 后端若跑：NVX 显存口径=全卡（含并行进程），与 DX12 进程口径不可比。\n";
    f << "- **LEGACY 臂与 native 臂同进程可行性**：`rhi::fp16_legacy_fp32` 是 inline 可变"
         "全局（fp16_env.h:41），非仅 env 初始化 ⇒ 进程内 pin 即可切换，无需子进程/"
         "分两次 exe；着色器缓存按 name（`_fp16` vs `_fp16_native`）隔离且每 rep "
         "shutdown 清空，无跨臂串扰。\n";
    f.close();
    print(MES::_inf, "[P6-AB] 报告已写: {}", path_u8(report_path()));
}

// ── 控制台汇总（三项分列 + 预期管理）──────────────────────────────────────
void print_summary(const ArmAgg& off, const ArmAgg& arm_a, const ArmAgg& arm_b) {
    std::printf("[P6-AB] ====== 三项分列汇总（方案 §10 P5/P6；跨 rep 中位） ======\n");
    std::printf("[P6-AB] SUM1 显存: vram_peak OFF=%.1fMB A=%.1fMB B=%.1fMB | "
                "ΔA=%s ΔB/OFF=%s ΔB/A=%s | reps=%d/%d/%d\n",
                off.vram_peak_med, arm_a.vram_peak_med, arm_b.vram_peak_med,
                fmt_pct(drop_pct(off.vram_peak_med, arm_a.vram_peak_med)).c_str(),
                fmt_pct(drop_pct(off.vram_peak_med, arm_b.vram_peak_med)).c_str(),
                fmt_pct(drop_pct(arm_a.vram_peak_med, arm_b.vram_peak_med)).c_str(),
                off.reps_ok, arm_a.reps_ok, arm_b.reps_ok);
    std::printf("[P6-AB] SUM2 批内IO字节: 合计/步 OFF=%.3fMB A=%.3fMB B=%.3fMB | "
                "ΔA=%s ΔB/OFF=%s ΔB/A=%s | up/步 %.3f/%.3f/%.3f | "
                "down/步 %.3f/%.3f/%.3f | batch_io事件 OFF=%llu A=%llu B=%llu\n",
                off.io_step_med, arm_a.io_step_med, arm_b.io_step_med,
                fmt_pct(drop_pct(off.io_step_med, arm_a.io_step_med)).c_str(),
                fmt_pct(drop_pct(off.io_step_med, arm_b.io_step_med)).c_str(),
                fmt_pct(drop_pct(arm_a.io_step_med, arm_b.io_step_med)).c_str(),
                off.up_step_med, arm_a.up_step_med, arm_b.up_step_med,
                off.down_step_med, arm_a.down_step_med, arm_b.down_step_med,
                static_cast<unsigned long long>(off.batch_io_events),
                static_cast<unsigned long long>(arm_a.batch_io_events),
                static_cast<unsigned long long>(arm_b.batch_io_events));
    std::printf("[P6-AB] SUM3 步耗时: 计时窗(批%d..%d)中位 OFF=%.3fs A=%.3fs B=%.3fs | "
                "ΔA=%s ΔB/OFF=%s ΔB/A=%s | 窗内均值 %.3f/%.3f/%.3f | "
                "全轮均值(含暖,参照) %.3f/%.3f/%.3f\n",
                g_warmup_batches + 1, g_warmup_batches + g_measure_batches,
                off.step_med, arm_a.step_med, arm_b.step_med,
                fmt_pct(drop_pct(off.step_med, arm_a.step_med)).c_str(),
                fmt_pct(drop_pct(off.step_med, arm_b.step_med)).c_str(),
                fmt_pct(drop_pct(arm_a.step_med, arm_b.step_med)).c_str(),
                off.step_mean, arm_a.step_mean, arm_b.step_mean,
                off.runavg_med, arm_a.runavg_med, arm_b.runavg_med);
    for (int i = 0; i < kNSeg; ++i) {
        const double o = off.seg_step[i], a = arm_a.seg_step[i], b = arm_b.seg_step[i];
        if (o < 0 || a < 0 || b < 0) {
            std::printf("[P6-AB] SUM3-SEG %-16s OFF=N/A A=N/A B=N/A\n", kSegKeys[i]);
        } else {
            std::printf("[P6-AB] SUM3-SEG %-16s OFF=%8.2fms A=%8.2fms B=%8.2fms "
                        "ΔA=%s ΔB/OFF=%s ΔB/A=%s\n",
                        kSegKeys[i], o, a, b,
                        fmt_pct(drop_pct(o, a)).c_str(),
                        fmt_pct(drop_pct(o, b)).c_str(),
                        fmt_pct(drop_pct(a, b)).c_str());
        }
    }
    std::printf("[P6-AB] SUM3-SEGALL Σ_all/step OFF=%.1fms A=%.1fms B=%.1fms | "
                "ΔA=%s ΔB/OFF=%s ΔB/A=%s | 覆盖率≈OFF %.0f%% A %.0f%% B %.0f%%\n",
                off.seg_sum_step, arm_a.seg_sum_step, arm_b.seg_sum_step,
                fmt_pct(drop_pct(off.seg_sum_step, arm_a.seg_sum_step)).c_str(),
                fmt_pct(drop_pct(off.seg_sum_step, arm_b.seg_sum_step)).c_str(),
                fmt_pct(drop_pct(arm_a.seg_sum_step, arm_b.seg_sum_step)).c_str(),
                (off.runavg_med > 0 && off.seg_sum_step >= 0)
                    ? off.seg_sum_step / (off.runavg_med * 1000.0) * 100.0 : -1.0,
                (arm_a.runavg_med > 0 && arm_a.seg_sum_step >= 0)
                    ? arm_a.seg_sum_step / (arm_a.runavg_med * 1000.0) * 100.0 : -1.0,
                (arm_b.runavg_med > 0 && arm_b.seg_sum_step >= 0)
                    ? arm_b.seg_sum_step / (arm_b.runavg_med * 1000.0) * 100.0 : -1.0);
    std::printf("[P6-AB] EXPECT 方案§10 预期管理：路线A收益在显存/IO/带宽而非GEMM吞吐；"
                "「A达不到1.6s」是正常结论不是失败；禁止用步耗时单项否定A；冲1.6s主路="
                "路线B(native)——判据=compute_batch段吞吐提升+向1.6s收敛量化，如实不造"
                "达标叙事。\n");
    std::printf("[P6-AB] EXPECT 同exe同构建、只报本进程A−OFF/B−OFF/B−A，与3.9→4.2跨exe"
                "取证隔离；绝对值含跑机并行负载干扰。\n");
    std::fflush(stdout);
}

// ═══════════════════════════════════════════════════════════════════════════
// fixture：线程池 + 注册 + MES 回调（GPU 上下文由 run_one 每 rep 自管）
// ═══════════════════════════════════════════════════════════════════════════
class fp16_perf_ab_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) pool.init();
        ensure_built_in_registered();
        register_yolov8_loss();
        install_log_callback();
    }
    void tear_down() override { uninstall_log_callback(); }
};

} // namespace

// ═══════════════════════════════════════════════════════════════════════════
// 主用例：apple 三臂 OFF/A/B × reps（显式 argv[1]=run 才跑；CTest 无参=跳过绿）
// ═══════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(fp16_perf_ab_fixture, perf_ab_off_on_apple) {
    if (!g_run && !g_probe_md) {
        std::printf("[P6-AB] 跳过（性能跑超时敏感；显式 argv[1]=run 才执行，"
                    "可选 batch=/reps=/win=W:M/backend=；probe-md=路径秒级自检）\n");
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    // ── 环境记录（设备名经一次性探针初始化回填；失败=unknown 不造数，首跑重试）──
    {
        auto& ctx = compute::compute_context::instance();
        if (!ctx.available() && !ctx.initialize(g_be)) {
            print(MES::_war, "[P6-AB] 设备探针初始化失败（首跑将重试并按 G-2 口径判读）: {}",
                  ctx.last_error());
        }
        if (ctx.available() && ctx.device()) {
            try {
                const auto di = ctx.device()->get_device_info();
                g_dev_name = di.device_name;
                if (di.dedicated_video_memory > 0) {
                    g_dev_vram_mb = static_cast<double>(di.dedicated_video_memory) /
                                    (1024.0 * 1024.0);
                }
            } catch (...) {
                // device_name 非关键：保持 unknown
            }
        }
    }
    std::printf("[P6-AB] ENV head=%s backend=%s batch=%zu epochs=%d reps=%d "
                "trainN=%zu (=(W%d+M%d)xbatch) window=批%d..%d seed=%u "
                "img=640 fusion=off val=0 log_every=1\n",
                git_head(SOURCE_DIR).c_str(), g_be_name, g_batch, g_epochs, g_reps,
                g_train_n, g_warmup_batches, g_measure_batches,
                g_warmup_batches + 1, g_warmup_batches + g_measure_batches, kSeed);
    std::printf("[P6-AB] ENV gpu=%s%s | nvidia-smi=不可得(利用率N/A) | "
                "干扰声明: 三臂同构建同负载互比公平, 绝对值含并行负载; "
                "3.9→4.2跨exe取证隔离\n",
                g_dev_name.empty() ? "unknown" : g_dev_name.c_str(),
                g_dev_vram_mb > 0
                    ? ("(dedicated=" + std::to_string(static_cast<int>(g_dev_vram_mb)) + "MB)")
                          .c_str()
                    : "");
    std::fflush(stdout);

    // ── 数据 ──
    const std::string root = apple_root();
    const std::string coco = root + "/annotations/instances.json";
    PerfAppleDataset ds(coco, root + "/images",
                        static_cast<size_t>(kImgSize), static_cast<size_t>(kCacheSize));
    DEBUG_EXPECT_GT(ds.size(), static_cast<size_t>(0));
    if (ds.size() == 0) {
        print(MES::_err, "[P6-AB] 卡点：apple 数据集加载失败: {}", coco);
        return;
    }
    const int nc = ds.num_classes();
    DEBUG_EXPECT_GT(nc, 0);
    if (nc <= 0) return;
    const auto train_idx = ds.indices_by_split("train");
    std::printf("[P6-AB] ENV dataset size=%zu nc=%d train(sub)=%zu val=%zu root=%s\n",
                ds.size(), nc, train_idx.size(),
                ds.indices_by_split("val").size(), root.c_str());
    const std::string ds_info = "size=" + std::to_string(ds.size()) +
        " nc=" + std::to_string(nc) + " train=" + std::to_string(train_idx.size()) +
        " root=" + root;

    // ── 网络（stage 标记：EILSEQ 抛点定位用，见 probe 实测）──
    std::printf("[P6-AB] stage=cfg begin\n");
    std::fflush(stdout);
    auto cfg_r = ConfigParser::parse_json(yolov8::presets::YOLOV8N_JSON);
    DEBUG_ASSERT_TRUE(cfg_r.ok());
    if (!cfg_r.ok()) {
        print(MES::_err, "[P6-AB] 预设解析失败: {}", cfg_r.message());
        return;
    }
    NetworkConfig net = cfg_r.value();
    net.operator_fusion = false;   // demo GPU 分支（train_yolov8.cpp 同款）
    std::printf("[P6-AB] stage=cfg ok\n");
    std::fflush(stdout);

    // ── 双臂逐 rep 配对交错：O1,N1,O2,N2,…（首跑恒 OFF）──
    std::vector<RunRec> recs;
    bool env_blocked = false;

    // 路径自检：跑任何臂之前先落一版空报告（batch8 attempt 的 md 全败=中文路径
    // 窄串打开 ENOENT——本调用数秒内暴露同类问题，不等首臂跑完才发现）
    std::printf("[P6-AB] stage=report begin\n");
    std::fflush(stdout);
    write_report(recs, aggregate(recs, "OFF"), aggregate(recs, "A"),
                     aggregate(recs, "B"), ds_info);
    std::printf("[P6-AB] stage=report ok\n");
    std::fflush(stdout);

    if (g_probe_md) {
        const bool md_ok = std::filesystem::exists(report_path());
        std::printf("[P6-AB] probe-md: report=%s exists=%d\n",
                    path_u8(report_path()).c_str(), md_ok ? 1 : 0);
        std::fflush(stdout);
        DEBUG_EXPECT_TRUE(md_ok);
        return;   // 秒级预检：数据/配置/md 路径全过即绿，不进重负载
    }
    for (int rep = 1; rep <= g_reps; ++rep) {
        for (const char* arm : {"OFF", "A", "B"}) {
            RunRec r = run_one(arm, rep, net, ds);
            // 首跑初始化失败 = 环境阻塞（G-2 口径：后端不可用不判代码失败）
            if (!r.ok && recs.empty() &&
                r.err.rfind("GPU 上下文初始化失败", 0) == 0) {
                env_blocked = true;
                std::printf("[P6-AB] 后端不可用（显示/驱动环境阻塞，不判代码失败）：%s\n",
                            r.err.c_str());
                break;
            }
            // 控制台 [P6-AB] 结构化行
            const double smed = median_of(r.step_steady);
            const double sme = mean_of(r.step_steady);
            double smin = -1, smax = -1;
            if (!r.step_steady.empty()) {
                auto srt = r.step_steady;
                std::sort(srt.begin(), srt.end());
                smin = srt.front(); smax = srt.back();
            }
            int h_on = 0, h_all = 0;
            for (const auto& hs : r.hook) { ++h_all; if (hs.fp16_flag) ++h_on; }
            std::printf(
                "[P6-AB] RUN arm=%s rep=%d ok=%d legacy=%d native=%d "
                "spe=%d epochs=%d steps=%d "
                "step_med=%.3f mean=%.3f min=%.3f max=%.3f n=%zu warm=%zu ovf=%d "
                "vram_pre=%.1f peak=%.1f(%.0f%%) post=%.1f "
                "up=%.0fB down=%.0fB up_step=%.3fMB down_step=%.3fMB "
                "batch_io_ev=%llu fence=%llu/%llu fb_delta=%llu "
                "fp16_hook=%d/%d parse_fail=%d loss=%.4f total_s=%.1f\n",
                r.arm, r.rep, r.ok ? 1 : 0, r.legacy_pinned ? 1 : 0,
                r.native_avail ? 1 : 0,
                r.steps_per_epoch, r.epochs_done,
                r.total_steps, smed, sme, smin, smax, r.step_steady.size(),
                r.step_warmup.size(), r.window_overflow,
                r.pre.used_mb, r.vram_peak_mb, static_cast<double>(r.vram_peak_pct),
                r.post.used_mb, static_cast<double>(r.bytes_up),
                static_cast<double>(r.bytes_down),
                r.total_steps > 0 ? mb(r.bytes_up) / r.total_steps : -1.0,
                r.total_steps > 0 ? mb(r.bytes_down) / r.total_steps : -1.0,
                static_cast<unsigned long long>(r.batch_io_count),
                static_cast<unsigned long long>(r.fence_total),
                static_cast<unsigned long long>(r.fence_bt),
                static_cast<unsigned long long>(r.fallback_delta),
                h_on, h_all, r.log_parse_fail, r.final_loss, r.run_total_s);
            // 分段行
            double segs[kNSeg];
            for (int i = 0; i < kNSeg; ++i) {
                segs[i] = r.total_steps > 0
                    ? static_cast<double>(r.seg_ms[i]) / r.total_steps : -1.0;
            }
            std::printf(
                "[P6-AB] SEG arm=%s rep=%d per-step_ms: prologue=%.1f compute=%.1f "
                "close_drain=%.1f terminal_dl=%.1f grad_epi=%.1f taa_loss=%.1f opt=%.1f "
                "| seg_sum_all=%.1f (nkeys=%zu, 全键表见 md)\n",
                r.arm, r.rep, segs[0], segs[1], segs[2], segs[3], segs[4], segs[5],
                segs[6],
                r.total_steps > 0
                    ? static_cast<double>(r.seg_sum_all_ms) / r.total_steps : -1.0,
                r.seg_all.size());
            if (!r.err.empty())
                std::printf("[P6-AB] RUN-ERR arm=%s rep=%d %s\n", r.arm, r.rep,
                            r.err.c_str());
            std::fflush(stdout);   // 中途崩溃（fence 超时/设备移除已知风险）不丢已打印行
            recs.push_back(std::move(r));
            // 每 rep 落盘（中途崩溃保留已完成数据）
            const ArmAgg tmp_off = aggregate(recs, "OFF");
            const ArmAgg tmp_a = aggregate(recs, "A");
            const ArmAgg tmp_b = aggregate(recs, "B");
            write_report(recs, tmp_off, tmp_a, tmp_b, ds_info);
        }
        if (env_blocked) break;
    }

    if (env_blocked || recs.empty()) {
        DEBUG_EXPECT_TRUE(true);   // G-2 环境阻塞口径：绿
        return;
    }

    const ArmAgg off = aggregate(recs, "OFF");
    const ArmAgg arm_a = aggregate(recs, "A");
    const ArmAgg arm_b = aggregate(recs, "B");

    // ── 结构断言（不断言性能方向）──
    size_t n_ok = 0;
    for (const auto& r : recs) {
        if (r.ok) ++n_ok;
        if (!r.ok) print(MES::_err, "[P6-AB] rep 未成功: arm={} rep={} err={}",
                         r.arm, r.rep, r.err);
        if (!r.ok) continue;
        // 计时窗样本非空（批 W+1..W+M 必须存在）+ 暖机批样本非空（批 1..W）
        DEBUG_EXPECT_GT(r.step_steady.size(), static_cast<size_t>(0));
        if (g_warmup_batches > 0) {
            DEBUG_EXPECT_GT(r.step_warmup.size(), static_cast<size_t>(0));
        }
        // 窗外批=0（epochs=1 强制下 W+M 整批恰为全轮）
        DEBUG_EXPECT_TRUE(r.window_overflow == 0);
        // GPU 确在提交（fence>0）
        DEBUG_EXPECT_GT(r.fence_total, static_cast<uint64_t>(0));
        // OFF 纯度：任何钩子采样都不得见 fp16_storage()==true
        if (std::string(r.arm) == "OFF") {
            for (const auto& hs : r.hook) {
                if (hs.fp16_flag) {
                    std::printf("[P6-AB] OFF 纯度破绽: epoch=%d fp16_storage=1\n", hs.epoch);
                }
                DEBUG_EXPECT_TRUE(!hs.fp16_flag);
            }
        } else {
            // A/B 有效性：至少一个钩子采样 fp16_storage()==true（否则测的不是 ON 语义）
            bool any_on = false;
            for (const auto& hs : r.hook) if (hs.fp16_flag) any_on = true;
            if (!any_on) {
                std::printf("[P6-AB] 臂未生效: arm=%s 全部钩子 fp16_storage=0（autocast 未接入？）\n",
                            r.arm);
            }
            DEBUG_EXPECT_TRUE(any_on);
            // 臂 A 必须 LEGACY pin=true；臂 B 必须 pin=false（结构断言，防 pin 失灵）
            if (std::string(r.arm) == "A") {
                DEBUG_EXPECT_TRUE(r.legacy_pinned);
            } else {
                DEBUG_EXPECT_TRUE(!r.legacy_pinned);
            }
        }
        // loss 有限
        DEBUG_EXPECT_TRUE(std::isfinite(r.final_loss));
    }
    DEBUG_EXPECT_TRUE(n_ok == recs.size());   // 全部 rep 跑通

    // 三臂聚合行 + 汇总
    for (const auto* name : {"OFF", "A", "B"}) {
        const ArmAgg& ag = (std::string(name) == "OFF") ? off
                          : (std::string(name) == "A") ? arm_a : arm_b;
        std::printf("[P6-AB] ARM arm=%-3s reps_ok=%d step_med=%.3f epoch_step=%.3f "
                    "vram_peak_med=%.1f io_step_med=%.3fMB batch_io_ev=%llu\n",
                    name, ag.reps_ok, ag.step_med, ag.epoch_step_med, ag.vram_peak_med,
                    ag.io_step_med,
                    static_cast<unsigned long long>(ag.batch_io_events));
    }
    print_summary(off, arm_a, arm_b);
    write_report(recs, off, arm_a, arm_b, ds_info);
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "run" || a == "ab") {
            g_run = true;
        } else if (a == "probe-md") {
            g_probe_md = true;
        } else if (a.rfind("batch=", 0) == 0) {
            g_batch = static_cast<size_t>(std::strtoul(a.c_str() + 6, nullptr, 10));
        } else if (a.rfind("epochs=", 0) == 0) {
            // 固定窗口口径：epochs 恒 1（单轮跑完即窗口）——解析但忽略，ENV 行打印实际值
        } else if (a.rfind("reps=", 0) == 0) {
            g_reps = static_cast<int>(std::strtol(a.c_str() + 5, nullptr, 10));
        } else if (a.rfind("win=", 0) == 0) {
            // win=W:M 暖机批数:测量批数（固定批数窗口口径）
            const char* p = a.c_str() + 4;
            char* endp = nullptr;
            const long w = std::strtol(p, &endp, 10);
            if (endp && *endp == ':') {
                const long m = std::strtol(endp + 1, nullptr, 10);
                if (w >= 0 && m >= 1) {
                    g_warmup_batches = static_cast<int>(w);
                    g_measure_batches = static_cast<int>(m);
                }
            }
        } else if (a.rfind("backend=", 0) == 0) {
            const std::string v = a.substr(8);
            if (v == "gl" || v == "opengl") {
                g_be = rhi::backend_type::opengl;
                g_be_short = "gl";
                g_be_name = "opengl";
            } else {
                g_be = rhi::backend_type::directx12;
                g_be_short = "dx12";
                g_be_name = "directx12";
            }
        }
    }
    {
        // exe 目录保持 path（宽字符）；g_exe_dir 仅日志显示用（UTF-8 字节）
        std::error_code ec;
        auto exe = std::filesystem::absolute(
            std::filesystem::path(argv[0]), ec);
        g_exe_path_dir = ec ? std::filesystem::current_path() : exe.parent_path();
        g_exe_dir = path_u8(g_exe_path_dir);
    }
    g_epochs = 1;                       // 固定批数窗口口径（见头注）
    if (g_batch == 0) g_batch = 8;      // batch20 本机 device removed 已取证（attempt1）
    if (g_reps < 1) g_reps = 1;
    if (g_warmup_batches < 0) g_warmup_batches = 0;
    if (g_measure_batches < 1) g_measure_batches = 1;
    // train 子采样 = (W+M)×batch ⇒ 恰好 W+M 整批（超过实际 train 数则自动取全）
    g_train_n = static_cast<size_t>(g_warmup_batches + g_measure_batches) * g_batch;
    return debug::test::run_all_tests(config);
}
