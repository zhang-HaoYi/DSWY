// test_yolov8_wgeo_monitor_probe.cpp - w_geo 死正样本假说分桶验证探针（apple 短训）
//
// ── 目的 ──
//   「多图不学」排查的病根假说：CQGLW_TAA 分配器的中心距权重
//   w_geo = clamp(1−ρ²/gt_diag², 0, 1)（src/AI/neural_network/training/
//   cqglw_taa_assigner.cpp）在密集小 GT 图（nGT≥5，apple 数据集 GT 对角线小）
//   下 kill 半径过小，产生大量「死正样本」（w_geo≈0：占 topk 槽但梯度被门控
//   压零）；单框图（nGT=1，GT 大）不受影响。用 monitor_interval 零成本验证：
//   短训 apple 抓 [CQGLW-TAA] MONITOR 行，按样本 num_gt 分桶对比
//   正样本 w_geo 均值。
//   并行假说②（topk 固定值正样本洪泛，用户已裁决为主线）：CQGLW_TAA 的 topk=13
//   固定值在小 GT 密集场景过度分配正样本——单 GT 时 13 个质量可控，12 GT×13=156
//   时小 GT 周围高 IoU 锚本就少，强取拉入大量 IoU<0.2 垃圾锚。GT 尺度判据：
//   按 GT 对角线分三桶（小<50px / 中50-150px / 大>150px diag），每桶统计
//   {正样本数, IoU<0.2 废框占比, t均}——小 GT 桶 waste 率显著高于大 GT 桶 →
//   坐实，接近 → 降权（[TOPK-VERDICT] 行）。w_geo 假说历史说明保留在上（已定案=
//   降权），本探针双轴并行、互不覆盖。
//   并行假说③（尺度失配，本轮主验证对象）：train GT median diag 241.5px、
//   小 GT(34-50px) 仅 1.6% → 预测被大目标主导 → 小 GT 周围预测框普遍过大 →
//   IoU<0.2 洪泛。验证字段 = MONITOR 行 pgrs/pgrh[sml]（pred/GT 面积比：正样本锚
//   预测框面积 / 所分配 GT 面积，按 GT 尺度桶聚合）——[SCALE-VERDICT] 行判读。
//
// ── 假说与判据（分桶均值；数据侧结论由人读 [WGEO-VERDICT] 行，探针只输出统计）──
//   坐实：nGT≥5 桶 w_geo均 显著低于 nGT=1 桶（量级如 0.3 vs 0.8）；
//   降权：两桶接近（同量级无明显差）。
//   死锚佐证字段：wgeo<0.25=low/n（w_geo<0.25 = 回拉梯度不足满值四分之一，
//   视作死正样本），按桶输出死锚占比均值。
//   尺度失配判据（[SCALE-VERDICT]）：面积比 6 箱箱界 [1,2,3,5,10)（含 <1 与 ≥10
//   两开放箱）；小桶面积比中位箱 ≥3（即落 [3,5) 或更高）且三 epoch 同向 →
//   尺度失配坐实、分配器方向到头；中位箱 ≤2 → 尺度失配降权、回批内相对剥夺——
//   数据侧结论由人读。
//
// ── 三臂对照（WGEO_PROBE_ARM）──
//   臂表（env 未设置 = base；非法值 _war 按 base）：
//     base —— 无注入（缺省行为）；
//     a2   —— tc.assigner_params["stage_a_score_ema"]=0.9（double）；
//     both —— a2 两键再加 tc.assigner_params["min_pos_iou"]=0.2。
//   tag=臂名（base/a2/both），产物 _wgeo_monitor_console_arm<tag>.txt、
//   RUN_BEGIN marker [arm=<tag>]、生效配置行 arm=<tag> stage_a_score_ema=<v|none>
//   min_pos_iou=<v|none>（两键同打，臂间自证）三处 tag 一致——三臂由父侧三次
//   独立进程调用完成，臂隔离天然靠独立进程，跨臂串数据不可能。
//
// ── 机制 ──
//   生产侧：cqglw_taa_assigner 的 MONITOR 行新增 num_gt（分桶用）、
//   wgeo<0.25={}/{}（死锚计数/聚合正样本数）、gt_diag（该样本全部 GT 对角线
//   min/med/max px）与 gts/gtm/gtl（小<50/中50-150/大>150 三 GT 尺寸桶的
//   {GT数, 正样本总数, 废框数(iou<0.2), t和}——topk 假说分桶字段）与
//   fbk={}/{}/{}（三桶贪心兜底补入 GT 数，本窗口——兜底率=Σfbk/Σgt数，
//   三臂判据树第三要素，识别「min_pos_iou 过滤后小 GT 全靠兜底补入」）与
//   pgrs={}/{}/{}（三桶 pred/GT 面积比和）、pgrh[sml]=6 箱直方（箱序
//   [<1,1-2,2-3,3-5,5-10,≥10]——尺度失配证据），全部纯诊断不碰数值路径。
//   本探针：tc.assigner_params["monitor_interval"]=1 注入（白名单既有键，
//   不动 yolov8_presets.h）——interval=1 全量 assign 覆盖 11/11 小GT图，
//   日志量 ~1MB 可接受。分臂经环境变量 WGEO_PROBE_ARM（见上方三臂表）。
//   控制台捕获双保险（照 test_yolov8_t_monitor_probe
//   产物名先例，进程内完成）：
//     ① MES::set_log_enable(true) + MES::set_output_callback 把每条控制台行
//        追加写入 build/_wgeo_monitor_console_arm<tag>.txt（MONITOR 是 _log 级——
//        print.cpp make_print_string 在 log_enable=false 时把 _log 控制台串
//        置空，必须开启才上控制台）；
//     ② _log 恒落盘：若捕获文件解析 MONITOR 行数为 0，回退扫日志目录
//        （LogFileManager::get_log_dir，flush 后读取）挑 MONITOR 行；
//        回退语义 = 只可能命中本运行数据（双层门：层① 文件 mtime ≥ 起始-2s，
//        层② 文件内须含本运行唯一 RUN_BEGIN 标记且只取其后的行——历史轮
//        [CQGLW-TAA] MONITOR 行在标记之前全部排除）；命中 0 行则诚实走
//        断言红，假绿路径已堵死。
//   训练后正则解析全集，按 num_gt 分三桶（1 / 2-4 / ≥5）统计：行数、
//   w_geo均 的均值、死锚占比均值；打印分桶对照表 + [WGEO-VERDICT] 定案行。
//
// ── 训练条件（忠实 demo 默认 run，照 test_yolov8_train_attrib_probe 数据/配置）──
//   apple-forked-on-8-25-2026coco（build/bin/Release/yolov8_demo/res/datasets/，
//   741 = 511 train / 75 val / 155 test，split 在图内字段）/
//   DetectDataset 4 参构造（coco + images，img_size 640 / cache 32）/
//   YOLOV8N_JSON 预设 + operator_fusion=false（demo GPU 分支）/
//   epochs=3、batch=16、device=RHI（DX12，初始化失败响亮红不回退）/
//   sgd lr=0.01 wd=0.0005、cosine + warmup 3（0.001→0.0001）/
//   val_interval=1（每 epoch 触发 val，抓 [VAL-VIS] summary meanBestIoU——
//   val_samples 默认 4 不动）/ seed=42 /
//   test_on_finish=false / model_name="wgeo_monitor_probe"（防路径互写）/
//   assigner="cqglw_taa" + monitor_interval=1。
//   期望行数：每样本恰 1 次 assign、511 train 图/epoch、interval=1 全量 →
//   三 epoch 训练行 ≈1533（空 GT 训练样本缺号则再减）；val_interval=1 的 eval
//   侧 MONITOR 行由去重 pass 丢弃（val_rows_dropped 打印可见，量级 ≈Σk，
//   每 epoch ≤4 条）；epoch 换算 (assign_no-1)/511+1 仅对去重后保留行成立
//   （日志量 ~1MB 可接受；覆盖 11/11 小GT图）。
//
// ── 解析与输出（本探针新增）──
//   MonRow.assign_no（正则 第(\d+)次）→ epoch=(assign_no-1)/511+1
//   （kTrainPerEpoch=511），供小桶分 epoch 三行（e1/e2/e3：gr均/中位箱/n）；
//   pgrs/pgrh[sml] 解析入 ScaleBucket（pgr_sum/pgr_n/hist[6]）→ 桶表行
//   gr均 + 中位箱（累计≥50% 的箱）+ P25/P75 箱；
//   [VAL-VIS] summary 正则从捕获文本提取 samples/gtBoxes/meanBestIoU
//   （stof 包 try/catch，解析失败计 val_bad 不入 bad——格式宽严不混），
//   逐条打印 [VALSUM] epoch=? meanBestIoU=..（epoch 按 summary 出现顺序
//   =epoch 1..N 推定），断言 summary 条数 ≥1（val_interval=1 后 3 轮必有）。
//
// ── 断言（结构性、从宽；统计型诊断不设金标手算，输出必须真实无编造）──
//   数据集构造非空 + split 结构（741/511）/ build+run 成功 / loss 全有限 /
//   MONITOR 行数>0 / 解析格式错误=0 / nGT=1 桶非空 / [VAL-VIS] summary ≥1 条；
//   其余桶（2-4、≥5）为空只打告警不判失败（apple 训练集密集图采样可能不足）。
//   行级不变式（GT 尺寸新字段与生产同二进制必有，违反=bad，不入 rows）：
//   Σ三尺寸桶 GT 数==num_gt、Σ三尺寸桶 pos==n（既有 dead 正则的分母=mon_n）、
//   每桶 gt_waste≤gt_pos、每桶 fb≤gt_n（兜底率分子不超分母——每 GT 每次
//   assign 至多兜底 1 次，须在 n/gt_n 就位后判）；
//   面积比新字段同理：每桶 Σ6箱 ≤ 该桶正样本数 gt_pos[k]（每箱计数=1 个正锚、
//   与 gt_pos 同刻递增，退化 GT 跳过故 ≤——⚠ 规格 (c) 原写 gt_n[k] 上界，但
//   生产注释 (a) 写「直方总数 ≤ 该桶 pos」且 topk=13 下 pos≫gt_n 是常规，
//   按 gt_n 判会让健康行大面积计 bad，故取 pos 语义，冲突已上报）、
//   pgrs[k] ≥ 0 失败即 bad（均在 gt_n/n 就位后判）；
//   GT 尺度小/大桶至少一桶 pos>0，
//   否则只打告警不判失败（apple 覆盖不足时诚实告警）。
//
// ── 已知风险（仅记录，不改框架）──
//   MES::set_output_callback 置换未持锁为 message 框架既有缺陷（同
//   test_message_comprehensive 同款用法）；本探针在 fixture set_up/tear_down
//   单点安装与恢复，测试进程内无并发置换，不改框架。

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include "debug/test.hpp"
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/registry/dataset_registry.h"
#include "AI/neural_network/registry/assigner_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
// 注意顺序坑：registry 头必须在 dag_builder.h 之前 include（同 train_side 探针）
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/data/detect_dataset.h"
#include "AI/neural_network/compute/compute_context.h"

#include "rhi/force_register_all.h"
#include "message/print.hpp"
#include "thread/pool.hpp"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <regex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::training;

namespace {

constexpr int kEpochs = 3;              // 短训 3 epoch（三臂同轮次；尺度失配需分 epoch 看稳定性）
constexpr int kMonitorInterval = 1;     // 分配聚合监控节流（生产键 monitor_interval）——
                                        // interval=1 全量 assign：覆盖 11/11 小GT图，
                                        // 日志量 ~1MB 可接受
constexpr int kTrainPerEpoch = 511;     // apple train split 图数（assign_no → epoch 换算用）
constexpr int kBatchSize = 16;          // demo 默认 batch（同 attrib 探针）
constexpr unsigned kSeed = 42;          // demo TrainConfig 默认 seed

// 数据集根目录（同 test_yolov8_train_attrib_probe：SOURCE_DIR 下 build 产物内的
// 用户可用 COCO 目录）
std::string dataset_root() {
    return std::string(SOURCE_DIR) +
           "/build/bin/Release/yolov8_demo/res/datasets/"
           "apple-forked-on-8-25-2026coco";
}
std::string coco_path() { return dataset_root() + "/annotations/instances.json"; }
std::string images_dir() { return dataset_root() + "/images"; }

// ── 三臂对照分臂（WGEO_PROBE_ARM ∈ {base, a2, both}）──
//   臂表（见头注释）：base=无注入；a2=stage_a_score_ema=0.9；both=a2 两键再加
//   min_pos_iou=0.2。未设置 = base（缺省行为）；非法值响亮 _war 按 base
//   （臂由父侧控制，不红不断言）。三臂由父侧三次独立进程调用完成——不加
//   epochs 参数化、不做多臂单进程循环，臂隔离天然靠独立进程。
//   分臂目的：产物文件名与 RUN_BEGIN 标记都带臂标签，三臂产物互不覆盖、
//   回退日志双门的唯一标记天然分臂——跨臂串数据不可能。
struct ArmConfig {
    std::string tag = "base";   // 臂名（base/a2/both）：产物/marker/配置行三处同源
    bool inject_a2 = false;     // a2/both：注入 stage_a_score_ema
    bool inject_mpi = false;    // both：注入 min_pos_iou
    // 生效值展示串（配置行用；未注入显示 none）
    std::string a2_str = "none";
    std::string mpi_str = "none";
};
ArmConfig g_arm;   // 全局缓存：set_up 先解析（open capture 前必须就位），测试体只读

// 解析臂 env：WGEO_PROBE_ARM 严格匹配 base/a2/both；未设置（nullptr）= base；
// 其余值响亮 _war 按 base（臂环境由父侧控制，不红不断言）。
void parse_arm_env() {
    const char* envv = std::getenv("WGEO_PROBE_ARM");
    if (!envv) return;   // 未设置 = base（g_arm 初值即 base 无注入）
    const std::string raw(envv);
    // 首尾空白裁剪（防 "a2 " 使标签带空格失配）
    size_t b = 0, e = raw.size();
    while (b < e && (raw[b] == ' ' || raw[b] == '\t' || raw[b] == '\r' || raw[b] == '\n')) ++b;
    while (e > b && (raw[e - 1] == ' ' || raw[e - 1] == '\t' || raw[e - 1] == '\r' ||
                     raw[e - 1] == '\n')) --e;
    const std::string trimmed = raw.substr(b, e - b);
    if (trimmed == "base") return;   // 显式 base = 缺省行为
    if (trimmed == "a2") {
        g_arm.tag = "a2";
        g_arm.inject_a2 = true;
        g_arm.a2_str = "0.9";
        return;
    }
    if (trimmed == "both") {
        g_arm.tag = "both";
        g_arm.inject_a2 = true;
        g_arm.inject_mpi = true;
        g_arm.a2_str = "0.9";
        g_arm.mpi_str = "0.2";
        return;
    }
    print(MES::_war,
          "[wgeo-probe] WGEO_PROBE_ARM 非法: \"{}\""
          "（合法值 base/a2/both）——按 base 处理（无注入）",
          raw);
}

// 捕获产物（先例同款命名风格：build/_xxx_console.txt；进程内写入，外部亦可读）——
// 分臂：恒带 _arm<tag> 后缀（未设置/非法按 base 时 tag="base"、产物 _armbase，
// 三臂产物恒为 _armbase/_arma2/_armboth，统一规则避免历史固定名文件
// 与新臂产物混入同一文件造成跨臂串数据）
std::string capture_path() {
    return std::string(SOURCE_DIR) + "/build/_wgeo_monitor_console_arm" +
           g_arm.tag + ".txt";
}

// ── 控制台捕获（进程内双保险①：output_callback 逐行落捕获文件 + 内存缓冲）──
//   print() 在持 console 互斥锁下回调（print.cpp），回调内不再调 print 防重入；
//   测试进程无既有回调，捕获时直接替换、tear_down 恢复 nullptr。
std::mutex g_cap_mtx;
std::vector<std::string> g_cap_lines;
std::ofstream g_cap_file;
bool g_prev_log_enable = false;

// 回退扫描（日志目录）的本运行双层门状态：
//   g_ft_cutoff   层①：set_up 时刻 -2s（文件 mtime 早于此 → 非本运行写入，跳过；
//                 2s 容差防时钟抖动）；
//   g_run_marker  层②：训练前打印的本运行唯一 RUN_BEGIN 标记（_log 级，与
//                 MONITOR 同通道同文件落盘）——只取文件中该标记之后的行，
//                 历史轮（含其他探针的 [CQGLW-TAA] MONITOR）在标记前全排除。
std::filesystem::file_time_type g_ft_cutoff;
std::string g_run_marker;

// GPU 后端初始化结果（fixture set_up 写入，测试体断言；失败禁止静默走 CPU——
// 同 attrib 探针）
bool g_gpu_ok = false;
std::string g_gpu_error;
std::string g_gpu_backend_name;

// ── MONITOR 行解析（正则与生产 print 串字段对齐；中文「均」字以 [^=]* 泛化，
//    避免多字节字面量在正则里的可移植性风险）──
//   行样例（截字段段）：
//     [CQGLW-TAA] MONITOR: 第N次 assign, phase=A, num_pos=13, iou均=..., ...,
//     废框数(iou<0.2)=3, num_gt=5, wgeo<0.25=7/13, gt_diag=48.2/120.0/455.3,
//     gts=2/1/1/0.123456, gtm=2/8/4/1.234567, gtl=1/4/0/0.500000, fbk=1/0/0,
//     锚点前5=[...]
struct MonRow {
    int num_gt = 0;
    float wgeo_mean = 0.0f;   // 该次 assign 窗口的 w_geo 均值
    int low = 0;              // w_geo<0.25 死锚计数
    int n = 0;                // 聚合正样本数（wgeo<0.25 的分母）
    int assign_no = 0;        // 第N次 assign（epoch = (assign_no-1)/511+1，
                              // kTrainPerEpoch=511——小桶分 epoch 用）
    // GT 尺度三桶（0=小<50px diag、1=中50-150、2=大>150；与生产 gts/gtm/gtl 对齐）
    int gt_n[3] = {0, 0, 0};        // 各桶 GT 数
    int gt_pos[3] = {0, 0, 0};      // 各桶正样本总数
    int gt_waste[3] = {0, 0, 0};    // 各桶废框数（iou<0.2）
    double gt_tsum[3] = {0.0, 0.0, 0.0};   // 各桶 t 和
    int fb[3] = {0, 0, 0};   // 各桶兜底补入 GT 数（fbk；兜底率=Σfb/Σgt_n 判据要素）
    float d_min = 0.0f, d_med = 0.0f, d_max = 0.0f;   // GT 对角线 min/med/max px
    // pred/GT 面积比（尺度失配证据）：pgrs=各桶面积比和；pgrh=各桶 6 箱直方
    // （箱序 [<1,1-2,2-3,3-5,5-10,≥10]，与生产 pgrh[sml] 逐字对齐）
    double pgr_sum[3] = {0.0, 0.0, 0.0};
    int pgr_hist[3][6] = {{0, 0, 0, 0, 0, 0},
                          {0, 0, 0, 0, 0, 0},
                          {0, 0, 0, 0, 0, 0}};
};

struct ParseResult {
    int mon_lines = 0;   // 含 [CQGLW-TAA] MONITOR 的行总数
    int bad = 0;         // 有 MONITOR 标记但字段正则缺失/异常的行数
    int n0 = 0;          // 生产侧 mon_n=0（打印 wgeo<0.25=0/0）跳过的行数——
                         // 均值无意义但非格式错误，不入 bad（仅计数呈现）
    std::vector<MonRow> rows;
};

ParseResult parse_monitor_text(const std::string& text) {
    ParseResult pr;
    static const std::regex re_num_gt(R"(num_gt=(\d+))");
    static const std::regex re_wgeo(R"(w_geo[^=]*=([-+0-9.eE]+))");
    static const std::regex re_dead(R"(wgeo<0\.25=(\d+)/(\d+))");
    // GT 尺度新字段（与生产打印串逐字对齐；与 num_gt=、w_geo[^=]*= 无前缀冲突）
    static const std::regex re_gt_diag(R"(gt_diag=([-+0-9.eE]+)/([-+0-9.eE]+)/([-+0-9.eE]+))");
    static const std::regex re_bs(R"(gts=(\d+)/(\d+)/(\d+)/([-+0-9.eE]+))");
    static const std::regex re_bm(R"(gtm=(\d+)/(\d+)/(\d+)/([-+0-9.eE]+))");
    static const std::regex re_bl(R"(gtl=(\d+)/(\d+)/(\d+)/([-+0-9.eE]+))");
    // 兜底补入三桶（fbk；与生产打印串逐字对齐，与 gts=/gtm=/gtl= 无前缀冲突）
    static const std::regex re_fb(R"(fbk=(\d+)/(\d+)/(\d+))");
    // 面积比新字段（尺度失配）：第N次 assign 序号 + 三桶面积比和 + 三桶 6 箱直方
    // 注：本正则字面含中文「第…次」，与上文「中文以泛化规避」的约定相冲突——
    // 刻意保留：依赖生产侧 print 与本探针同仓同编码（UTF-8），按字节面匹配，
    // 无跨编码移植需求；不改正则本体（改了反而失配生产串）。
    static const std::regex re_no(R"(第(\d+)次)");
    static const std::regex re_pgrs(
        R"(pgrs=([-+0-9.eE]+)/([-+0-9.eE]+)/([-+0-9.eE]+))");
    static const std::regex re_pgrhs(
        R"(pgrhs=(\d+)/(\d+)/(\d+)/(\d+)/(\d+)/(\d+))");
    static const std::regex re_pgrhm(
        R"(pgrhm=(\d+)/(\d+)/(\d+)/(\d+)/(\d+)/(\d+))");
    static const std::regex re_pgrhl(
        R"(pgrhl=(\d+)/(\d+)/(\d+)/(\d+)/(\d+)/(\d+))");
    std::istringstream ss(text);
    std::string line;
    while (std::getline(ss, line)) {
        if (line.find("[CQGLW-TAA] MONITOR") == std::string::npos) continue;
        ++pr.mon_lines;
        std::smatch m_gt, m_wg, m_dead;
        std::smatch m_diag, m_bs, m_bm, m_bl, m_fb;
        std::smatch m_no, m_pgs, m_ph_s, m_ph_m, m_ph_l;
        if (!std::regex_search(line, m_gt, re_num_gt) ||
            !std::regex_search(line, m_wg, re_wgeo) ||
            !std::regex_search(line, m_dead, re_dead) ||
            !std::regex_search(line, m_diag, re_gt_diag) ||
            !std::regex_search(line, m_bs, re_bs) ||
            !std::regex_search(line, m_bm, re_bm) ||
            !std::regex_search(line, m_bl, re_bl) ||
            !std::regex_search(line, m_fb, re_fb) ||
            !std::regex_search(line, m_no, re_no) ||
            !std::regex_search(line, m_pgs, re_pgrs) ||
            !std::regex_search(line, m_ph_s, re_pgrhs) ||
            !std::regex_search(line, m_ph_m, re_pgrhm) ||
            !std::regex_search(line, m_ph_l, re_pgrhl)) {
            // 新字段与生产同二进制必有；回退扫描受 RUN_BEGIN 门只取本运行行，
            // 无旧行兼容问题——任一正则缺失即格式错误
            ++pr.bad;
            continue;
        }
        MonRow r;
        r.num_gt = std::stoi(m_gt[1].str());
        r.wgeo_mean = std::stof(m_wg[1].str());
        r.low = std::stoi(m_dead[1].str());
        r.n = std::stoi(m_dead[2].str());
        r.d_min = std::stof(m_diag[1].str());
        r.d_med = std::stof(m_diag[2].str());
        r.d_max = std::stof(m_diag[3].str());
        r.assign_no = std::stoi(m_no[1].str());
        const std::smatch* bms[3] = {&m_bs, &m_bm, &m_bl};
        for (int k = 0; k < 3; ++k) {
            r.gt_n[k] = std::stoi((*bms[k])[1].str());
            r.gt_pos[k] = std::stoi((*bms[k])[2].str());
            r.gt_waste[k] = std::stoi((*bms[k])[3].str());
            r.gt_tsum[k] = std::stod((*bms[k])[4].str());
        }
        // 兜底补入三桶（桶序与 gts/gtm/gtl 一致：0=小 1=中 2=大）
        r.fb[0] = std::stoi(m_fb[1].str());
        r.fb[1] = std::stoi(m_fb[2].str());
        r.fb[2] = std::stoi(m_fb[3].str());
        // 面积比和三桶（桶序同上）
        r.pgr_sum[0] = std::stod(m_pgs[1].str());
        r.pgr_sum[1] = std::stod(m_pgs[2].str());
        r.pgr_sum[2] = std::stod(m_pgs[3].str());
        // 6 箱直方三桶（pgrhs=小/0、pgrhm=中/1、pgrhl=大/2；箱序 [<1,1-2,2-3,3-5,5-10,≥10]）
        const std::smatch* phs[3] = {&m_ph_s, &m_ph_m, &m_ph_l};
        for (int k = 0; k < 3; ++k) {
            for (int hb = 0; hb < 6; ++hb) {
                r.pgr_hist[k][hb] = std::stoi((*phs[k])[hb + 1].str());
            }
        }
        if (r.num_gt <= 0) {   // 空 GT 不产 MONITOR，出现即格式异常
            ++pr.bad;
            continue;
        }
        // 行级不变式（生产与本探针同二进制必有；违反=格式/语义异常，不入 rows）：
        // Σ三尺寸桶 GT==num_gt、Σ桶 pos==n（dead 正则分母=mon_n，n 此时已就位）、
        // 每桶废框≤该桶正样本、每桶兜底补入≤该桶 GT 数（兜底率分子≤分母——
        // 每 GT 每次 assign 至多兜底 1 次；在 n/gt_n 就位后判）
        if (r.gt_n[0] + r.gt_n[1] + r.gt_n[2] != r.num_gt ||
            r.gt_pos[0] + r.gt_pos[1] + r.gt_pos[2] != r.n ||
            r.gt_waste[0] > r.gt_pos[0] || r.gt_waste[1] > r.gt_pos[1] ||
            r.gt_waste[2] > r.gt_pos[2] ||
            r.fb[0] > r.gt_n[0] || r.fb[1] > r.gt_n[1] || r.fb[2] > r.gt_n[2]) {
            ++pr.bad;
            continue;
        }
        // 面积比不变式（在 gt_n/n 就位后判）：每桶 Σ6箱 ≤ 该桶正样本数
        // （每箱计数=1 个正锚、与 gt_pos 同刻递增，退化 GT 跳过故 ≤；
        //   规格原写 gt_n 上界与生产注释「直方总数 ≤ 该桶 pos」及 topk=13
        //   正常数据冲突——gt_n 会被常规 pos≫gt_n 大面积误伤，取 pos 语义）；
        // pgrs[k] ≥ 0（面积比和非负）
        long long hist_sum[3] = {0, 0, 0};
        for (int k = 0; k < 3; ++k) {
            for (int hb = 0; hb < 6; ++hb) hist_sum[k] += r.pgr_hist[k][hb];
        }
        if (hist_sum[0] > r.gt_pos[0] || hist_sum[1] > r.gt_pos[1] ||
            hist_sum[2] > r.gt_pos[2] ||
            r.pgr_sum[0] < 0.0 || r.pgr_sum[1] < 0.0 || r.pgr_sum[2] < 0.0) {
            ++pr.bad;
            continue;
        }
        if (r.low < 0 || r.low > r.n) {   // 计数自洽护栏
            ++pr.bad;
            continue;
        }
        if (r.n == 0) {        // mon_n=0 行（0/0）：跳过不入 bad，仅计数
            ++pr.n0;
            continue;
        }
        pr.rows.push_back(r);
    }
    return pr;
}

// 双保险②：捕获解析为 0 行时回退扫日志目录（_log 恒落盘），只挑 MONITOR 行。
// ⚠ 改口（2026-10）：本回退只回捞 [CQGLW-TAA] MONITOR 行、不捞 [VAL-VIS]
//   summary ⇒ 走回退路径时 cap_text 无 VAL-VIS、val_sums 可能为 0（此为回退
//   路径的正常现象，非训练缺 val）；正常走捕获文件时不受影响。不改逻辑。
// 回退语义 = 只可能命中本运行数据（双层门，缺一不取）：
//   层① 文件 mtime ≥ g_ft_cutoff（set_up-2s）——非本运行期间写入的文件跳过；
//   层② 文件内容含本运行唯一 g_run_marker——只取该标记行之后的 MONITOR 行，
//        标记缺失（历史文件/他探针文件）或标记后无行 → 整文件 0 行贡献。
// 命中 0 行由调用方走断言红（假绿已堵死）。
std::string scan_monitor_from_log_dir() {
    std::string out;
    if (g_run_marker.empty()) return out;   // 未布标记（理论不可达）→ 保守 0 行
    try {
        auto& mgr = MES::get_log_file_manager();
        mgr.flush();   // 异步写线程排空（保证 RUN_BEGIN/MONITOR 已落盘）
        const std::string dir = mgr.get_log_dir();
        if (dir.empty()) return out;
        for (const auto& entry : std::filesystem::directory_iterator(dir)) {
            if (!entry.is_regular_file()) continue;
            const auto ext = entry.path().extension().string();
            if (ext == ".gz" || ext == ".zip" || ext == ".7z") continue;   // 归档压缩件跳过
            // 层①：mtime 门（读取出错按非本运行保守跳过）
            std::error_code m_ec;
            const auto mt = std::filesystem::last_write_time(entry.path(), m_ec);
            if (m_ec || mt < g_ft_cutoff) continue;
            std::ifstream ifs(entry.path(), std::ios::binary);
            if (!ifs.is_open()) continue;
            std::string content((std::istreambuf_iterator<char>(ifs)),
                                std::istreambuf_iterator<char>());
            // 层②：行级切口——最后一条 RUN_BEGIN 标记之后才属本运行
            const size_t mk = content.rfind(g_run_marker);
            if (mk == std::string::npos) continue;
            size_t scan_from = content.find('\n', mk);
            scan_from = (scan_from == std::string::npos) ? content.size() : scan_from + 1;
            std::istringstream ss(content.substr(scan_from));
            std::string line;
            while (std::getline(ss, line)) {
                if (line.find("[CQGLW-TAA] MONITOR") != std::string::npos) {
                    out += line;
                    out += '\n';
                }
            }
        }
    } catch (...) {
        // 日志目录不可读不致命——由调用方按 0 行处理并响亮红
    }
    return out;
}

// nGT 分桶统计（1 / 2-4 / ≥5）：行数、w_geo均 的均值、死锚占比均值
struct Bucket {
    int lines = 0;
    double wgeo_sum = 0.0;
    int dead_ratio_lines = 0;
    double dead_ratio_sum = 0.0;
};
struct BucketSet {
    Bucket b[3];   // 0=nGT1, 1=nGT2-4, 2=nGT≥5
};

int bucket_index(int num_gt) {
    if (num_gt == 1) return 0;
    if (num_gt <= 4) return 1;
    return 2;
}

void accumulate(BucketSet& bs, const std::vector<MonRow>& rows) {
    for (const auto& r : rows) {
        Bucket& b = bs.b[bucket_index(r.num_gt)];
        ++b.lines;
        b.wgeo_sum += static_cast<double>(r.wgeo_mean);
        if (r.n > 0) {
            ++b.dead_ratio_lines;
            b.dead_ratio_sum += static_cast<double>(r.low) / static_cast<double>(r.n);
        }
    }
}

class wgeo_monitor_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        // 臂标签必须先于 capture_path() 首次使用（open capture 与测试体读取
        // 依赖同一 g_arm.tag——全局缓存在此一次解析，之后只读）
        parse_arm_env();
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) pool.init();
        ensure_built_in_registered();

        // ── GPU 后端初始化（照 train_yolov8.cpp:536-555 的 demo 块，同 attrib 探针；
        //    失败只记录、测试体响亮红，禁止静默改 CPU）──
        rhi::force_register_all();
        auto& ctx = compute::compute_context::instance();
        if (ctx.available()) {
            g_gpu_ok = true;
            g_gpu_backend_name = (ctx.backend() == rhi::backend_type::directx12)
                ? "directx12" : "other";
        } else if (ctx.initialize(rhi::backend_type::directx12)) {
            g_gpu_ok = true;
            g_gpu_backend_name = (ctx.backend() == rhi::backend_type::directx12)
                ? "directx12" : "other";
        } else {
            g_gpu_ok = false;
            g_gpu_error = ctx.last_error();
        }

        // ── 控制台捕获安装（MONITOR=_log 级；log_enable=false 时 _log 不上控制台，
        //    开启保证捕获；_inf/_war 落盘与否不影响本探针——MONITOR 恒落盘另有双保险②）──
        g_prev_log_enable = MES::get_log_enable();
        MES::set_log_enable(true);
        // 回退扫描层① mtime 截止点（set_up 时刻 -2s 容差，防时钟抖动）
        g_ft_cutoff = std::filesystem::file_time_type::clock::now() - std::chrono::seconds(2);
        std::error_code ec;
        std::filesystem::create_directories(std::string(SOURCE_DIR) + "/build", ec);
        g_cap_file.open(capture_path(), std::ios::out | std::ios::trunc);
        MES::set_output_callback([](MES::print_type, const std::string& msg) {
            std::lock_guard<std::mutex> lk(g_cap_mtx);
            g_cap_lines.push_back(msg);
            if (g_cap_file.is_open()) {
                g_cap_file << msg << '\n';
                g_cap_file.flush();   // 逐行落盘，训练中途崩溃也留证据
            }
            // 不转发既有回调：回调在 console 互斥锁内执行，转发可能重入打印死锁
        });
    }
    void tear_down() override {
        MES::set_output_callback(nullptr);
        {
            std::lock_guard<std::mutex> lk(g_cap_mtx);
            if (g_cap_file.is_open()) g_cap_file.close();
        }
        MES::set_log_enable(g_prev_log_enable);
    }
};

DEBUG_TEST_F(wgeo_monitor_fixture, wgeo_bucket_probe) {
    // ── 0) GPU 后端生效断言（DX12 初始化失败 ⇒ 响亮红并停下，不跑训练）──
    DEBUG_EXPECT_TRUE(g_gpu_ok);
    if (!g_gpu_ok) {
        print(MES::_err, "[wgeo-probe] GPU 后端初始化失败（device=RHI 复现关键，"
              "禁止静默走 CPU）：{}", g_gpu_error);
        return;
    }
    print(MES::_inf, "[wgeo-probe] GPU 后端生效：backend={}", g_gpu_backend_name);
    DEBUG_EXPECT_STREQ(g_gpu_backend_name.c_str(), "directx12");

    // ── 0b) 名→类映射自检（同 t_monitor 探针）──
    {
        auto created = registry::AssignerRegistry::create("cqglw_taa");
        DEBUG_EXPECT_TRUE(created.ok());
        if (created.ok()) {
            DEBUG_EXPECT_STREQ(created.value()->type().c_str(), "cqglw_taa");
        }
    }

    // ── 1) 数据集构造 + split 结构断言（同 attrib 探针的 apple 先例）──
    data::DetectDataset ds(coco_path(), images_dir(),
                           static_cast<size_t>(640), static_cast<size_t>(32));
    DEBUG_EXPECT_GT(ds.size(), static_cast<size_t>(0));
    const auto counts = ds.split_counts();
    DEBUG_EXPECT_EQ(ds.size(), static_cast<size_t>(741));
    DEBUG_EXPECT_EQ(counts.count("train") ? counts.at("train") : 0,
                    static_cast<size_t>(511));
    print(MES::_inf, "[wgeo-probe] 数据集：总={} train={} val={} test={}",
          ds.size(),
          counts.count("train") ? counts.at("train") : 0,
          counts.count("val") ? counts.at("val") : 0,
          counts.count("test") ? counts.at("test") : 0);

    // ── 2) 网络 + 训练配置（照 demo build_train_config / attrib 探针）──
    auto cfg_res = ConfigParser::parse_json(yolov8::presets::YOLOV8N_JSON);
    DEBUG_ASSERT_TRUE(cfg_res.ok());
    if (!cfg_res.ok()) {
        print(MES::_err, "[wgeo-probe] 预设解析失败: {}", cfg_res.message());
        return;
    }
    NetworkConfig net = cfg_res.value();
    net.operator_fusion = false;   // demo GPU 分支（train_yolov8.cpp:605-607）

    DAGTrainer trainer;
    auto built = trainer.build(net, &ds);
    DEBUG_ASSERT_TRUE(built.ok());
    if (!built.ok()) {
        print(MES::_err, "[wgeo-probe] build 失败: {}", built.message());
        return;
    }

    TrainConfig tc;
    tc.epochs = kEpochs;
    tc.batch_size = kBatchSize;
    tc.device = compute::compute_device::RHI;   // DX12（复现关键，不回退）
    tc.log_every = 1;
    tc.learning_rate = 0.01f;
    tc.weight_decay = 0.0005f;
    tc.optimizer = "sgd";
    tc.seed = kSeed;
    tc.lr_scheduler_type = "cosine";
    tc.warmup_epochs = 3;
    tc.warmup_lr = 0.001f;
    tc.final_lr = 0.0001f;
    tc.val_interval = 1;            // 每 epoch 触发 val → 抓 [VAL-VIS] summary
                                    // meanBestIoU（VALSUM 判据来源；val_samples 默认 4 不动）
    tc.visualize = false;
    tc.vis_cfg.enabled = false;
    tc.test_on_finish = false;
    tc.model_name = "wgeo_monitor_probe";   // 防 ModelManager 路径互写
    tc.assigner = "cqglw_taa";
    tc.assigner_params["monitor_interval"] = kMonitorInterval;
    // 三臂注入（WGEO_PROBE_ARM 见头注释臂表）：两键均为白名单既有键、
    // configure read_float 首跳 double 同型直通；base 不注入 = 缺省行为
    if (g_arm.inject_a2) tc.assigner_params["stage_a_score_ema"] = 0.9;
    if (g_arm.inject_mpi) tc.assigner_params["min_pos_iou"] = 0.2;

    // 生效配置行：两键同打（未注入打 none）——臂间自证「该臂注了什么」
    print(MES::_inf,
          "[wgeo-probe] 生效配置：epochs={} batch={} device=RHI lr={} opt={} "
          "sched={} warmup={} val_interval={} seed={} model_name={} assigner={} "
          "monitor_interval={} arm={} stage_a_score_ema={} min_pos_iou={}",
          tc.epochs, tc.batch_size, tc.learning_rate, tc.optimizer,
          tc.lr_scheduler_type, tc.warmup_epochs, tc.val_interval, tc.seed,
          tc.model_name, *tc.assigner,
          std::any_cast<int>(tc.assigner_params["monitor_interval"]),
          g_arm.tag, g_arm.a2_str, g_arm.mpi_str);

    // ── 3) 训练 run（先布本运行唯一 RUN_BEGIN 标记：_log 级与 MONITOR 同通道
    //    同文件落盘，供日志目录回退的行级切口只取本运行数据；[arm=...] 段
    //    使标记按臂唯一——回退双门的行级切口天然分臂，跨臂串数据不可能）──
    g_run_marker = "[wgeo-probe] RUN_BEGIN " +
                   std::to_string(std::chrono::system_clock::now()
                                      .time_since_epoch().count()) +
                   " [arm=" + g_arm.tag + "]";
    print(MES::_log, "{}", g_run_marker);
    print(MES::_inf, "[wgeo-probe] ==================== 训练开始 ====================");
    auto r = trainer.run(ds, tc);
    DEBUG_ASSERT_TRUE(r.ok());
    if (!r.ok()) {
        print(MES::_err, "[wgeo-probe] 训练失败: {}", r.message());
        return;
    }
    DEBUG_ASSERT_TRUE(r.value().ok);
    if (!r.value().ok) {
        print(MES::_err, "[wgeo-probe] 训练未成功: {}", r.value().message);
        return;
    }
    for (size_t i = 0; i < r.value().losses.size(); ++i) {
        DEBUG_EXPECT_TRUE(std::isfinite(r.value().losses[i]));
    }
    print(MES::_inf, "[wgeo-probe] 训练完成：epochs_recorded={} final_loss={:.6f}",
          r.value().losses.size(),
          r.value().losses.empty() ? -1.0f : r.value().losses.back());

    // ── 4) 解析捕获文本中的 MONITOR 行（捕获文件为主，内存缓冲/日志目录回退）──
    ParseResult pr;
    std::string cap_text;   // 实际被解析的捕获文本（[VAL-VIS] summary 解析同源复用）
    {
        std::lock_guard<std::mutex> lk(g_cap_mtx);
        if (g_cap_file.is_open()) g_cap_file.flush();
    }
    {
        std::ifstream ifs(capture_path(), std::ios::binary);
        if (ifs.is_open()) {
            cap_text.assign((std::istreambuf_iterator<char>(ifs)),
                            std::istreambuf_iterator<char>());
            pr = parse_monitor_text(cap_text);
        }
    }
    if (pr.mon_lines == 0) {
        std::string mem_text;
        {
            std::lock_guard<std::mutex> lk(g_cap_mtx);
            for (const auto& l : g_cap_lines) {
                mem_text += l;
                mem_text += '\n';
            }
        }
        pr = parse_monitor_text(mem_text);
        if (pr.mon_lines == 0) {
            cap_text = scan_monitor_from_log_dir();   // 回退源同步换（VALSUM 同源；
                                                      // 回退只含 MONITOR 行、无
                                                      // [VAL-VIS] ⇒ val_sums 可能 0）
            pr = parse_monitor_text(cap_text);
            print(MES::_war, "[wgeo-probe] 捕获文件无 MONITOR 行，已回退日志目录扫描");
        } else {
            cap_text = std::move(mem_text);
        }
    }
    print(MES::_inf,
          "[wgeo-probe] 捕获解析：MONITOR 行={} 可解析={} 格式错误={} n0跳过={} 捕获文件={}",
          pr.mon_lines, static_cast<int>(pr.rows.size()), pr.bad, pr.n0,
          capture_path());

    // 断言：MONITOR 行数>0 + 解析无格式错误（从宽：只判结构性）
    DEBUG_EXPECT_GT(pr.mon_lines, 0);
    DEBUG_EXPECT_EQ(pr.bad, 0);

    // ── 4b) [VAL-VIS] summary 捕获解析（尺度失配任务侧佐证 meanBestIoU 走势）──
    //    正则从同一捕获文本提取 samples/gtBoxes/meanBestIoU；stof 包 try/catch，
    //    解析失败计 val_bad 不入 bad——MONITOR 格式严判与 VAL-VIS 宽判分离，
    //    VAL-VIS 格式漂移不误伤 MONITOR 的 bad==0 断言。epoch 按 summary 行
    //    出现顺序推定（val_interval=1 → 每 epoch 末 1 条，顺序即 1..N）。
    struct ValSum { int epoch = 0; double mean_best_iou = 0.0; };
    std::vector<ValSum> val_sums;
    int val_bad = 0;   // VAL-VIS 解析失败计数（独立于 bad——格式宽严不混）
    {
        static const std::regex re_valvis(
            R"(\[VAL-VIS\] summary samples=(\d+) gtBoxes=(\d+) meanBestIoU=([-+0-9.eE]+))");
        std::istringstream vss(cap_text);
        std::string vline;
        while (std::getline(vss, vline)) {
            if (vline.find("[VAL-VIS] summary") == std::string::npos) continue;
            std::smatch vm;
            if (!std::regex_search(vline, vm, re_valvis)) { ++val_bad; continue; }
            try {
                ValSum vs;
                vs.epoch = static_cast<int>(val_sums.size()) + 1;   // 出现顺序=epoch 序
                vs.mean_best_iou = std::stof(vm[3].str());   // stof 与生产 {:.6f} 同精度
                val_sums.push_back(vs);
            } catch (...) {
                ++val_bad;   // 数值串异常（理论正则已挡）——计数不入 bad
            }
        }
    }
    for (const auto& vs : val_sums) {
        print(MES::_inf, "[VALSUM] epoch={} meanBestIoU={:.6f}",
              vs.epoch, vs.mean_best_iou);
    }
    if (val_bad > 0) {
        print(MES::_war, "[wgeo-probe] [VAL-VIS] summary 解析失败={}（计 val_bad 不入 bad）",
              val_bad);
    }
    // 断言：summary 条数 ≥1（val_interval=1 后 3 轮必有；0 → 响亮红）
    DEBUG_EXPECT_GT(static_cast<int>(val_sums.size()), 0);
    if (val_sums.empty()) {
        print(MES::_err, "[wgeo-probe] [VAL-VIS] summary 0 条——val_interval=1 "
              "应每 epoch 触发，判读缺任务侧佐证（epoch 按捕获顺序推定）");
    }

    // ── 4c) MONITOR 去重 pass（eval 侧污染剔除；质量门 4.4 规则，插在解析完成
    //    之后、一切聚合之前——nGT 桶 accumulate / ScaleBucket / 小桶分epoch /
    //    三个 VERDICT 全部只吃 pass2 保留行）──
    //   污染机制：val_interval=1 时 evaluate_loss→assign_readonly 的浅拷贝
    //   **每 val 样本新建**，各从真计数起打**同一个号** ⇒ 同号 val 行 ×k（每
    //   epoch ≤4=k1/k2/k3），且 **val 恒在同号训练行之前打印**（e1 train 打
    //   1..511 → e1 val 全打 512 ×k1 → e2 train 打 512..1022 → e2 val 全打
    //   1023 ×k2 → e3 train 打 1023..1533 → e3 val 全打 1534 ×k3 全 >1533）。
    //   重复号仅 512/1023（各 k+1 次，val 在前、train 在后）；空 GT 训练样本
    //   缺号（计数连续但不打印）。
    //   规则（按解析行序两遍）：
    //     pass1：count[assign_no]++；last_line[assign_no] = 本行序号
    //     pass2：保留 ⇔ assign_no ≤ kEpochs*kTrainPerEpoch(=1533)
    //            且（count[n]==1 或 本行序号 == last_line[n]）
    //            ——重复号只保留最后一次出现（末次=训练行；val 恒在同号训练行之前打印）
    //   期望量级：丢弃 N≈Σk（每 epoch ≤4，k 依赖运行**不做断言**）；保留行
    //   ≈1533−空GT缺号。val 行的解析与行级不变式仍在 parse 阶段照做（bad 照计），
    //   去重只影响统计归属。
    {
        // pass1（按解析行序）：count / last_line
        std::unordered_map<int, int> cnt;
        std::unordered_map<int, int> last_line;
        for (int i = 0; i < static_cast<int>(pr.rows.size()); ++i) {
            const int no = pr.rows[i].assign_no;
            ++cnt[no];
            last_line[no] = i;
        }
        // pass2：保留 ⇔ no≤1533 且（count==1 或 本行==末次出现行号）
        const int keep_max = kEpochs * kTrainPerEpoch;   // 1533
        std::vector<MonRow> kept;
        kept.reserve(pr.rows.size());
        for (int i = 0; i < static_cast<int>(pr.rows.size()); ++i) {
            const MonRow& r = pr.rows[i];
            if (r.assign_no > keep_max) continue;   // e3 val 全打 1534：恒丢
            if (cnt[r.assign_no] == 1 || last_line[r.assign_no] == i) {
                kept.push_back(r);
            }
        }
        const int dropped = static_cast<int>(pr.rows.size()) -
                            static_cast<int>(kept.size());
        pr.rows.swap(kept);   // 原地过滤：后续全部统计消费点只吃保留行
        print(MES::_inf, "[wgeo-probe] val_rows_dropped={} 保留行={}",
              dropped, static_cast<int>(pr.rows.size()));

        // 残余歧义诊断（不断言）：边界号 n=k*511+1（k=1..kEpochs-1，即 512/1023）
        for (int k = 1; k < kEpochs; ++k) {
            const int bn = k * kTrainPerEpoch + 1;
            const int c = cnt[bn];
            if (c == 1) {
                // count==1：无法区分「val 全空/全败（该唯一行是 train）」与
                // 「train 空GT缺号（该唯一行是 val）」——单行按规则保留，仅打标；
                // 典型反例 k1=1 且 train 缺号 → 走本诊断口，不误删不断言
                print(MES::_war,
                      "[wgeo-probe] 边界号 n={} count=1 → val_ambiguous=1"
                      "（无法区分 val 全空/全败与 train 空GT缺号）", bn);
            }
            bool in_kept = false;
            for (const auto& kr : pr.rows) {
                if (kr.assign_no == bn) { in_kept = true; break; }
            }
            if (!in_kept) {
                print(MES::_war,
                      "[wgeo-probe] 边界号 n={} 在保留集中缺失（边界号缺行）", bn);
            }
        }
    }

    // ── 5) 分桶统计 + 对照表 ──
    BucketSet bs;
    accumulate(bs, pr.rows);
    const char* names[3] = {"nGT=1  ", "nGT=2-4", "nGT>=5 "};
    for (int i = 0; i < 3; ++i) {
        const Bucket& b = bs.b[i];
        if (b.lines == 0) {
            // 空桶只告警不判失败（apple 训练集密集图采样可能不足；nGT=1 桶见下方断言）
            print(MES::_war,
                  "[wgeo-probe] 桶 {}：行数=0（无样本，不判失败）", names[i]);
            continue;
        }
        const double wgeo_avg = b.wgeo_sum / static_cast<double>(b.lines);
        const double dead_avg = b.dead_ratio_lines > 0
            ? b.dead_ratio_sum / static_cast<double>(b.dead_ratio_lines) : 0.0;
        print(MES::_inf,
              "[wgeo-probe] 桶 {}：行数={} w_geo均均值={:.4f} 死锚占比均值={:.4f}",
              names[i], b.lines, wgeo_avg, dead_avg);
    }

    // 断言：至少 nGT=1 桶非空（单框样本在 apple 训练集中占多数，必有）
    DEBUG_EXPECT_GT(bs.b[0].lines, 0);
    if (bs.b[1].lines == 0) {
        print(MES::_war, "[wgeo-probe] nGT 2-4 桶为空——对照表不完整，判读需谨慎");
    }
    if (bs.b[2].lines == 0) {
        print(MES::_war, "[wgeo-probe] nGT≥5 桶为空——密集桶无数据，"
              "假说无法在本次采样上坐实/证伪（不判失败）");
    }

    // ── 5b) GT 尺度三桶聚合（topk=13 假说轴；跨行累加 per-GT 桶字段）──
    //    0=小<50px diag、1=中50-150、2=大>150（与生产 gts/gtm/gtl 同口径）
    //    pgr_sum/pgr_n/hist[6]：pred/GT 面积比（尺度失配轴）——pgr_n=参与统计的
    //    面积比个数（Σ6箱，退化 GT 跳过故 ≤ pos）；hist 箱序 [<1,1-2,2-3,3-5,5-10,≥10]
    struct ScaleBucket {
        long long gt_inst = 0, pos = 0, waste = 0, fb = 0; double tsum = 0.0;
        double pgr_sum = 0.0;              // 三桶面积比和（pgrs 跨行累加）
        long long pgr_n = 0;               // 面积比个数（=Σ6箱）
        long long hist[6] = {0, 0, 0, 0, 0, 0};   // 6 箱直方（跨行累加）
    };
    ScaleBucket sb[3];
    // 小桶分 epoch 聚合（e1/e2/e3，kTrainPerEpoch 换算 assign_no→epoch）
    struct EpSmall { double pgr_sum = 0.0; long long pgr_n = 0; long long hist[6] = {0,0,0,0,0,0}; };
    EpSmall ep_small[kEpochs];
    int ep_out_of_range = 0;   // assign_no 换算 epoch 超 3 轮的行数（异常计数，仅告警）
    for (const auto& r : pr.rows) {
        for (int k = 0; k < 3; ++k) {
            sb[k].gt_inst += r.gt_n[k];
            sb[k].pos += r.gt_pos[k];
            sb[k].waste += r.gt_waste[k];
            sb[k].tsum += r.gt_tsum[k];
            sb[k].fb += r.fb[k];   // 兜底补入（fbk）按桶累加
            sb[k].pgr_sum += r.pgr_sum[k];
            for (int hb = 0; hb < 6; ++hb) {
                sb[k].hist[hb] += r.pgr_hist[k][hb];
                sb[k].pgr_n += r.pgr_hist[k][hb];
            }
        }
        // 小桶（尺度桶 0）分 epoch——尺度失配需跨 epoch 看中位箱稳定性
        const int ep = (r.assign_no - 1) / kTrainPerEpoch + 1;
        if (ep >= 1 && ep <= kEpochs) {
            EpSmall& es = ep_small[ep - 1];
            es.pgr_sum += r.pgr_sum[0];
            for (int hb = 0; hb < 6; ++hb) {
                es.hist[hb] += r.pgr_hist[0][hb];
                es.pgr_n += r.pgr_hist[0][hb];
            }
        } else {
            ++ep_out_of_range;
        }
    }
    // 累计箱占比 ≥frac 的最小箱（中位箱/P25/P75）；pgr_n==0 → -1（打印 "-"/0 由调用方处理）
    auto bin_at = [](const long long h[6], long long total, double frac) -> int {
        if (total <= 0) return -1;
        long long cum = 0;
        for (int hb = 0; hb < 6; ++hb) {
            cum += h[hb];
            if (static_cast<double>(cum) >= frac * static_cast<double>(total)) return hb;
        }
        return 5;   // 浮点边界兜底（cum==total 必在循环内命中，理论不可达）
    };
    const char* scale_names[3] = {"小(<50px)", "中(50-150px)", "大(>150px)"};
    for (int k = 0; k < 3; ++k) {
        const ScaleBucket& s = sb[k];
        // 分母 0 时对应均值按 0 计（下方单独注明），不产 NaN 不编数
        const double waste_rate = s.pos > 0
            ? static_cast<double>(s.waste) / static_cast<double>(s.pos) : 0.0;
        const double t_avg = s.pos > 0 ? s.tsum / static_cast<double>(s.pos) : 0.0;
        const double pos_per_gt = s.gt_inst > 0
            ? static_cast<double>(s.pos) / static_cast<double>(s.gt_inst) : 0.0;
        // 兜底率=兜底补入数/GT 实例数（gt_inst==0 按 0 计）——判据树第三要素
        const double fb_rate = s.gt_inst > 0
            ? static_cast<double>(s.fb) / static_cast<double>(s.gt_inst) : 0.0;
        // 面积比：gr均=pgr_sum/pgr_n（pgr_n==0 打 0）；中位箱/P25/P75=累计占比
        // ≥50%/25%/75% 的最小箱（箱序 [<1,1-2,2-3,3-5,5-10,≥10]；pgr_n==0 打 -）
        const double pgr_avg = s.pgr_n > 0 ? s.pgr_sum / static_cast<double>(s.pgr_n) : 0.0;
        const int b_med = bin_at(s.hist, s.pgr_n, 0.50);
        const int b_p25 = bin_at(s.hist, s.pgr_n, 0.25);
        const int b_p75 = bin_at(s.hist, s.pgr_n, 0.75);
        print(MES::_inf,
              "[wgeo-probe] GT尺度桶 {}：gt实例={} pos={} waste占比={:.4f} "
              "t均={:.4f} pos每GT={:.4f} 兜底率={:.4f} "
              "gr均={:.4f} 中位箱={} P25箱={} P75箱={}",
              scale_names[k], s.gt_inst, s.pos, waste_rate, t_avg, pos_per_gt,
              fb_rate, pgr_avg,
              b_med >= 0 ? std::to_string(b_med) : std::string("-"),
              b_p25 >= 0 ? std::to_string(b_p25) : std::string("-"),
              b_p75 >= 0 ? std::to_string(b_p75) : std::string("-"));
        if (s.pos == 0 || s.gt_inst == 0) {
            print(MES::_war,
                  "[wgeo-probe] GT尺度桶 {}：分母为 0（pos==0 或 gt实例==0），"
                  "对应均值按 0 计", scale_names[k]);
        }
    }
    // 结构性断言（从宽）：小/大至少一桶有正样本，否则本次采样覆盖不足——
    // 诚实告警不判失败（数据侧结论由人读）
    if (sb[0].pos == 0 && sb[2].pos == 0) {
        print(MES::_war, "[wgeo-probe] GT 尺度小/大桶 pos 均为 0——覆盖不足，"
              "topk 假说对照不可用（不判失败）");
    }

    // ── 5c) 小桶分 epoch 三行（尺度失配跨 epoch 稳定性：e1/e2/e3 各打一行）──
    for (int e = 0; e < kEpochs; ++e) {
        const EpSmall& es = ep_small[e];
        const double avg = es.pgr_n > 0
            ? es.pgr_sum / static_cast<double>(es.pgr_n) : 0.0;
        const int b_med = bin_at(es.hist, es.pgr_n, 0.50);
        print(MES::_inf,
              "[wgeo-probe] 小桶分epoch e{}：gr均={:.4f} 中位箱={} n={}",
              e + 1, avg,
              b_med >= 0 ? std::to_string(b_med) : std::string("-"),
              es.pgr_n);
    }
    if (ep_out_of_range > 0) {
        print(MES::_war, "[wgeo-probe] assign_no 换算 epoch 超出 1..{} 的行数={}（异常计数，不判失败）",
              kEpochs, ep_out_of_range);
    }

    // ── 6) 定案行（只忠实输出统计；数据侧结论由人读）──
    auto bucket_str = [&](int i) -> std::string {
        const Bucket& b = bs.b[i];
        if (b.lines == 0) return std::string(names[i]) + ": 无数据";
        std::ostringstream oss;
        oss << names[i] << ": 行数=" << b.lines
            << " wgeo均=" << (b.wgeo_sum / static_cast<double>(b.lines))
            << " dead=" << (b.dead_ratio_lines > 0
                ? b.dead_ratio_sum / static_cast<double>(b.dead_ratio_lines) : 0.0);
        return oss.str();
    };
    print(MES::_inf,
          "[WGEO-VERDICT] rows={} bad={} | {} | {} | {} | 判读：nGT≥5 桶 w_geo均 "
          "显著低于 nGT=1 桶（量级如 0.3 vs 0.8）→ 坐实 w_geo 死正样本假说；"
          "接近 → 降权（数据侧结论由人读，本探针只输出统计）",
          pr.mon_lines, pr.bad, bucket_str(0), bucket_str(1), bucket_str(2));

    // ── topk=13 固定值假说定案行（同风格：只输出统计+判读指引，不下结论）──
    //   三桶兜底率随行输出（三臂判据树第三要素）；尾部判读改为三要素三分支指引
    //   （pos/GT、waste、兜底率——验收看分配器行为，数据侧结论由人读）
    double sv_waste_rate[3], sv_t_avg[3], sv_fb_rate[3];   // 三尺度桶 waste 率 / t 均 / 兜底率（分母 0 按 0 计）
    for (int k = 0; k < 3; ++k) {
        sv_waste_rate[k] = sb[k].pos > 0
            ? static_cast<double>(sb[k].waste) / static_cast<double>(sb[k].pos) : 0.0;
        sv_t_avg[k] = sb[k].pos > 0
            ? sb[k].tsum / static_cast<double>(sb[k].pos) : 0.0;
        sv_fb_rate[k] = sb[k].gt_inst > 0
            ? static_cast<double>(sb[k].fb) / static_cast<double>(sb[k].gt_inst) : 0.0;
    }
    print(MES::_inf,
          "[TOPK-VERDICT] rows={} bad={} | 小: gt={} pos={} waste率={:.4f} t均={:.4f} | "
          "中: gt={} pos={} waste率={:.4f} t均={:.4f} | 大: gt={} pos={} waste率={:.4f} t均={:.4f} | "
          "兜底率: 小={:.4f} 中={:.4f} 大={:.4f} | "
          "判读（三臂 min_pos_iou 对照，要素=pos/GT、waste、兜底率，只输出统计不下结论）："
          "①小桶 pos/GT 显著降+waste 显著降+兜底率<50% → 有效可长跑；"
          "②pos/GT 降+waste 降+兜底率>80% → 13换1不够；"
          "③pos/GT 没降 → 查注入"
          "（数据侧结论由人读，本探针只输出统计）",
          pr.mon_lines, pr.bad,
          sb[0].gt_inst, sb[0].pos, sv_waste_rate[0], sv_t_avg[0],
          sb[1].gt_inst, sb[1].pos, sv_waste_rate[1], sv_t_avg[1],
          sb[2].gt_inst, sb[2].pos, sv_waste_rate[2], sv_t_avg[2],
          sv_fb_rate[0], sv_fb_rate[1], sv_fb_rate[2]);

    // ── 尺度失配假说定案行（同风格：只输出统计+判读指引，不下结论）──
    //   三桶 gr均/中位箱/P25..P75 + 分 epoch 小桶中位箱 + [VALSUM] 已单列
    //   （val_interval=1 的 meanBestIoU 逐 epoch 打印在 [VALSUM] 行）
    {
        const double gr_avg[3] = {
            sb[0].pgr_n > 0 ? sb[0].pgr_sum / static_cast<double>(sb[0].pgr_n) : 0.0,
            sb[1].pgr_n > 0 ? sb[1].pgr_sum / static_cast<double>(sb[1].pgr_n) : 0.0,
            sb[2].pgr_n > 0 ? sb[2].pgr_sum / static_cast<double>(sb[2].pgr_n) : 0.0};
        int b_med[3], b_p25[3], b_p75[3];
        for (int k = 0; k < 3; ++k) {
            b_med[k] = bin_at(sb[k].hist, sb[k].pgr_n, 0.50);
            b_p25[k] = bin_at(sb[k].hist, sb[k].pgr_n, 0.25);
            b_p75[k] = bin_at(sb[k].hist, sb[k].pgr_n, 0.75);
        }
        int ep_med[3];
        for (int e = 0; e < kEpochs; ++e) {
            ep_med[e] = bin_at(ep_small[e].hist, ep_small[e].pgr_n, 0.50);
        }
        auto med_str = [](int b) -> std::string {
            return b >= 0 ? std::to_string(b) : std::string("-");
        };
        print(MES::_inf,
              "[SCALE-VERDICT] rows={} bad={} | 小: gr均={:.4f} 中位箱={} P25={} P75={} | "
              "中: gr均={:.4f} 中位箱={} P25={} P75={} | "
              "大: gr均={:.4f} 中位箱={} P25={} P75={} | "
              "分epoch小桶中位箱: e1={} e2={} e3={} | [VALSUM] 已单列（{}条）| "
              "判读（箱序 [<1,1-2,2-3,3-5,5-10,≥10]）：小桶中位箱 ≥3（即 [3,5) 或更高）"
              "且三 epoch 同向 → 尺度失配坐实、分配器方向到头；中位箱 ≤2 → 尺度失配降权、"
              "回批内相对剥夺（数据侧结论由人读，本探针只输出统计）",
              pr.mon_lines, pr.bad,
              gr_avg[0], med_str(b_med[0]), med_str(b_p25[0]), med_str(b_p75[0]),
              gr_avg[1], med_str(b_med[1]), med_str(b_p25[1]), med_str(b_p75[1]),
              gr_avg[2], med_str(b_med[2]), med_str(b_p25[2]), med_str(b_p75[2]),
              med_str(ep_med[0]), med_str(ep_med[1]), med_str(ep_med[2]),
              static_cast<int>(val_sums.size()));
    }
    print(MES::_inf, "[wgeo-probe] ==================== 探针结束 ====================");
}

} // namespace

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
