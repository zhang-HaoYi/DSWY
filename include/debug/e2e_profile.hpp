// e2e_profile.hpp - 端到端分段计时（编译期开关 DSWY_V3_E2E_PROFILE）
//
// 三段结构：头文件声明区 -> 变量别名向后兼容区 -> 正文要求合规区。
//
// 本头提供 scope 计时器与 CSV 落盘器（C stdio，UTF-8 源码、ASCII 标识符）：
//   · CSV 字段固定为 frame,segment,wall_us,thread_hint（首行是表头）；
//   · 逐条即刷，退出期汇总一行打到 stderr（不经过 iostream）。
// 段名是调用方给的 ASCII 字符串，规范段名见下方正文区注释。
//
// 为什么不用 iostream / 不用静态对象：库内已有教训，profile 层禁用 iostream
//（退出期静态析构竞态），这里同样只用 C stdio；recorder 单例用 new 分配、
// 从不析构（堆上的对象不参与静态析构），退出期走 std::atexit 收尾。
//
// 关闭态零成本（硬性）：DSWY_V3_E2E_PROFILE 缺省 0，且不随 _DEBUG 派生 ——
// 端到端计时是显式的取证行为，不该被构型静默打开。关闭态下本头只展开成
// 4 个空宏（do{}while(0)），不含命名空间、不含类型、不含函数、不包含任何
// 标准库头，产物零符号、零字符串；宏参数在关闭态不被求值。
//
// 打开方式（只该给探针 target 用，不要开在默认产物上）：
// CMake：target_compile_definitions(<probe> PRIVATE DSWY_V3_E2E_PROFILE=1)
// 旧开关 MYLIB_V3_E2E_PROFILE=1 仍由别名区兼容；默认 Release 产物必须保持 0。

#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与 dswy::e2e_profile 类型声明）
// ==============================================================================

#ifndef DSWY_V3_E2E_PROFILE
#  ifdef MYLIB_V3_E2E_PROFILE
#    define DSWY_V3_E2E_PROFILE MYLIB_V3_E2E_PROFILE
#  else
#    define DSWY_V3_E2E_PROFILE 0
#  endif
#endif

#if DSWY_V3_E2E_PROFILE

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace dswy {
namespace e2e_profile {

// 规范段名（调用点传字面量，不要在这里取常量）
// letterbox    预处理：图片 -> 1x3x640x640 张量
// decode_nms   det-only 路径：decode_detections（内含 nms_per_class + DFL 逆映射）
// det_decode   det-only 路径：v3_decode_det_only 整段（make_head + 解码）
// pose_crop    pose 路径：v3pp::run_postprocess 四步裁剪链
// merge_raw    两条路径共有：merge_det_kpt（原始输出拼接）
// post_total   整段后处理：v3_build_outcome（含上面各段 + 标签/自检）
// 其它段名照写即可，聚合时进 "other" 桶。

// scope_timer 的帧号哨兵：表示「用 recorder 里记着的当前帧号」。
inline constexpr std::uint64_t k_frame_hint = ~static_cast<std::uint64_t>(0);

// recorder：CSV 落盘 + 分段聚合
class recorder {
public:
    // 单例：堆上分配、从不析构（不参与静态析构期竞态），首次构造时挂 atexit 收尾。
    static recorder& instance() noexcept {
        static recorder* r = make();
        return *r;
    }

    // 打开 CSV。显式路径优先；未调用则首次计时惰性打开当前工作目录的
    // "v3_e2e_profile.csv"。重复调用只生效第一次（返回后即可开始计时）。
    void open_file(const wchar_t* path) noexcept {   // Windows：宽字符，支持中文目录
        std::lock_guard<std::mutex> lk(mu_);
        open_locked(path);
    }
    void open_file(const char* path) noexcept {      // 非 Windows / ASCII 路径
        std::lock_guard<std::mutex> lk(mu_);
        open_locked_ansi(path);
    }

    // 当前帧号（给没有帧号参数的调用点用 DSWY_E2E_SCOPE）。
    void set_frame(std::uint64_t f) noexcept { frame_.store(f, std::memory_order_relaxed); }
    std::uint64_t frame() const noexcept { return frame_.load(std::memory_order_relaxed); }

    // 记一条原始记录：ns 是这段 wall 的纳秒数。
    // 聚合走 std::atomic（多线程并发累加不丢计数、不竞写）；CSV 写走互斥量。
    void record(const char* segment, std::uint64_t ns, std::uint64_t frame_no) noexcept {
        const std::size_t slot = slot_index(segment);
        slot_ns_[slot].fetch_add(ns, std::memory_order_relaxed);
        slot_hits_[slot].fetch_add(1, std::memory_order_relaxed);
        rows_.fetch_add(1, std::memory_order_relaxed);
        const int hint = thread_hint();
        // 每条即刷：demo 有多条早点 return 的失败路径，未走到 DSWY_E2E_CLOSE()
        // 时已记录的行也不会丢。一次 fprintf+fflush 约十微秒，对毫秒级段可忽略。
        std::lock_guard<std::mutex> lk(mu_);
        if (!file_ && !open_tried_) open_locked_default();
        if (!file_) return;
        std::fprintf(file_, "%llu,%s,%llu,%d\n",
                     static_cast<unsigned long long>(frame_no),
                     segment,
                     static_cast<unsigned long long>(ns / 1000u),   // wall_us
                     hint);
        std::fflush(file_);
    }

    // 线程提示：本线程首次记录时分配一个递增小整数（0,1,2…），用于事后分辨
    // 「这条是工作线程记的」还是主线程记的。不参与任何控制流。
    int thread_hint() noexcept {
        static thread_local int hint = -1;
        if (hint < 0) hint = next_hint_.fetch_add(1, std::memory_order_relaxed);
        return hint;
    }

    // 收尾：刷盘、关文件、把分段汇总打到 stderr。幂等。
    void close() noexcept {
        std::lock_guard<std::mutex> lk(mu_);
        if (file_) {
            std::fflush(file_);
            std::fclose(file_);
            file_ = nullptr;
        }
        if (closed_) return;
        closed_ = true;
        std::fprintf(stderr, "[e2e] rows=%llu",
                     static_cast<unsigned long long>(rows_.load(std::memory_order_relaxed)));
        for (std::size_t i = 0; i < k_slot_count; ++i) {
            const unsigned long long n =
                static_cast<unsigned long long>(slot_hits_[i].load(std::memory_order_relaxed));
            if (n == 0) continue;
            std::fprintf(stderr, " | %s us=%llu n=%llu",
                         k_slot_names[i],
                         static_cast<unsigned long long>(
                             slot_ns_[i].load(std::memory_order_relaxed) / 1000u),
                         n);
        }
        std::fprintf(stderr, "\n");
        std::fflush(stderr);
    }

    // 非拷贝
    recorder(const recorder&) = delete;
    recorder& operator=(const recorder&) = delete;

private:
    // 聚合桶：规范段名固定占前 7 个，其余段名归 "other"。
    static constexpr std::size_t k_slot_count = 8;
    static constexpr const char* k_slot_names[k_slot_count] = {
        "letterbox", "decode_nms", "det_decode", "pose_crop",
        "merge_raw", "post_total", "nms", "other"};

    static std::size_t slot_index(const char* segment) noexcept {
        for (std::size_t i = 0; i + 1 < k_slot_count; ++i) {
            if (segment != nullptr && std::strcmp(k_slot_names[i], segment) == 0) return i;
        }
        return k_slot_count - 1;
    }

    static recorder* make() noexcept {
        recorder* r = new recorder();
        // atexit：堆对象不在静态析构表里，这里只是挂一个普通函数，退出期安全。
        std::atexit(&recorder::atexit_close);
        return r;
    }
    static void atexit_close() noexcept { instance().close(); }

    recorder() noexcept {
        for (std::size_t i = 0; i < k_slot_count; ++i) {
            slot_ns_[i].store(0, std::memory_order_relaxed);
            slot_hits_[i].store(0, std::memory_order_relaxed);
        }
        frame_.store(0, std::memory_order_relaxed);
        rows_.store(0, std::memory_order_relaxed);
        next_hint_.store(0, std::memory_order_relaxed);
    }

    void write_header_locked() noexcept {
        if (file_) std::fprintf(file_, "frame,segment,wall_us,thread_hint\n");
    }
    void open_locked(const wchar_t* path) noexcept {
        if (open_tried_) return;
        open_tried_ = true;
        if (path == nullptr) return;
#ifdef _WIN32
        file_ = ::_wfopen(path, L"wb");   // 宽字符路径：中文目录不做 8.3/ANSI 折损
#else
        (void)path;                        // 非 Windows 不提供宽字符入口
#endif
        write_header_locked();
    }
    void open_locked_ansi(const char* path) noexcept {
        if (open_tried_) return;
        open_tried_ = true;
        if (path == nullptr) return;
        file_ = ::fopen(path, "wb");
        write_header_locked();
    }
    void open_locked_default() noexcept {
        open_tried_ = true;
        file_ = ::fopen("v3_e2e_profile.csv", "wb");
        write_header_locked();
    }

    std::mutex mu_;
    std::FILE* file_ = nullptr;
    bool open_tried_ = false;
    bool closed_ = false;
    std::atomic<std::uint64_t> frame_;
    std::atomic<std::uint64_t> rows_;
    std::atomic<int> next_hint_;
    std::atomic<std::uint64_t> slot_ns_[k_slot_count];
    std::atomic<std::uint64_t> slot_hits_[k_slot_count];
};

// scope_timer：进入记 t0，离开记一段
class scope_timer {
public:
    scope_timer(const char* segment, std::uint64_t frame_no) noexcept
        : segment_(segment),
          frame_((frame_no == k_frame_hint) ? recorder::instance().frame() : frame_no),
          t0_(clock::now()) {}

    // 显式收尾。跨 statements 用计时靠它：C9 要求关闭态下被插桩的语句本身一字不改
    //（不用 lambda/变量重构去挤出一对花括号），于是计时器只能声明在外层，用 stop()
    // 在目标语句之后截断。重复调用只生效第一次。
    void stop() noexcept {
        if (stopped_) return;
        stopped_ = true;
        const auto ns = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now() - t0_).count());
        recorder::instance().record(segment_, ns, frame_);
    }

    // 兜底：早退路径没走到 stop() 时按析构点截断（关闭态无此对象）。
    ~scope_timer() { stop(); }

    scope_timer(const scope_timer&) = delete;
    scope_timer& operator=(const scope_timer&) = delete;

private:
    using clock = std::chrono::steady_clock;
    const char* segment_;
    std::uint64_t frame_;
    clock::time_point t0_;
    bool stopped_ = false;
};

}  // namespace e2e_profile
}  // namespace dswy

#endif  // DSWY_V3_E2E_PROFILE

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 宏与 mylib::e2e_profile 命名空间别名）
// ==============================================================================

#ifndef MYLIB_V3_E2E_PROFILE
#  define MYLIB_V3_E2E_PROFILE DSWY_V3_E2E_PROFILE
#endif

#ifndef MYLIB_E2E_FRAME
#  define MYLIB_E2E_FRAME(f) DSWY_E2E_FRAME(f)
#endif
#ifndef MYLIB_E2E_SCOPE
#  define MYLIB_E2E_SCOPE(seg) DSWY_E2E_SCOPE(seg)
#endif
#ifndef MYLIB_E2E_SCOPE_F
#  define MYLIB_E2E_SCOPE_F(seg, f) DSWY_E2E_SCOPE_F(seg, f)
#endif
#ifndef MYLIB_E2E_CLOSE
#  define MYLIB_E2E_CLOSE() DSWY_E2E_CLOSE()
#endif

#if DSWY_V3_E2E_PROFILE
namespace mylib {
namespace e2e_profile = ::dswy::e2e_profile;
}  // namespace mylib
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================

#define DSWY_E2E_PROFILE_LOADED 1

#if DSWY_V3_E2E_PROFILE != 0 && DSWY_V3_E2E_PROFILE != 1
#  error "DSWY_V3_E2E_PROFILE 只允许 0（关闭）或 1（开启）"
#endif

#if !DSWY_V3_E2E_PROFILE

// DSWY_E2E_FRAME(f)          设定「当前帧号」（无显式帧号可传的调用点用）
// DSWY_E2E_SCOPE(seg)        取当前帧号，计一段 wall
// DSWY_E2E_SCOPE_F(seg, f)   显式给帧号，计一段 wall
// DSWY_E2E_CLOSE()           收尾（刷盘 + 汇总）；不调用则由 atexit 兜底
#define DSWY_E2E_FRAME(f)            do { } while (0)
#define DSWY_E2E_SCOPE(seg)          do { } while (0)
#define DSWY_E2E_SCOPE_F(seg, f)     do { } while (0)
#define DSWY_E2E_CLOSE()             do { } while (0)

#else  // DSWY_V3_E2E_PROFILE

// 变量名用 __LINE__ 拼，避免同一作用域内两处计时撞名。
#define DSWY_E2E_DETAIL_CAT_(a, b) a##b
#define DSWY_E2E_DETAIL_CAT(a, b) DSWY_E2E_DETAIL_CAT_(a, b)

#define DSWY_E2E_FRAME(f) \
    ::dswy::e2e_profile::recorder::instance().set_frame(static_cast<std::uint64_t>(f))

#define DSWY_E2E_SCOPE(seg) \
    ::dswy::e2e_profile::scope_timer DSWY_E2E_DETAIL_CAT(dswy_e2e_scope_, __LINE__)( \
        (seg), ::dswy::e2e_profile::k_frame_hint)

#define DSWY_E2E_SCOPE_F(seg, f) \
    ::dswy::e2e_profile::scope_timer DSWY_E2E_DETAIL_CAT(dswy_e2e_scope_, __LINE__)( \
        (seg), static_cast<std::uint64_t>(f))

#define DSWY_E2E_CLOSE() ::dswy::e2e_profile::recorder::instance().close()

#endif  // DSWY_V3_E2E_PROFILE
