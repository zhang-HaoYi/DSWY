// ==============================================================================
// engine/asset/model/model_dispatcher.cpp —— 模型分发器实现（engine 模型层 T4）
//
// 落地 include/engine/asset/model/model_dispatcher.h 与计划（2026-10-23）
// §5.1–§5.8 的全部语义：
//   · §5.1 key 规范化三步（`\`→`/`、lexically_normal、相对路径经 file/path.hpp
//     口径基于 cwd 现场绝对化）；路径大小写不归一；unknown 推断后的格式即 key
//     格式半区；key 以 acquire 入参（推断后）为准。UTF-8 ↔ fs::path 经
//     std::u8string 中转（中文路径安全，obj/gltf/pmx 同款口径）。
//   · §5.2 懒加载时序：命中 borrow++/hits++/touch LRU→返回前 enforce_budget()；
//     未命中 misses++→锁内 loader→成功入表 loads++/borrow++/enforce_budget()，
//     失败 load_failures++、不入缓存、不执行 enforce_budget。
//   · §5.3/§5.7 借出与失效：borrow 条目级、配对契约、最后一次 release 归零即失效；
//     release(nullptr)→null_pointer；反查无条目/borrow==0→not_found（**只反查表
//     不解引用**，未知指针另打 _war）；unload/clear/析构对 borrow>0 强制移除 + _war；
//     clear 返回移除条数。
//   · §5.4 enforce_budget 两检查点；从 LRU 尾淘汰 borrow==0 直至 ≤budget；
//     无可淘汰 → 保留超预算 + _war（不阻断）；budget==0 不限制。
//   · §5.5 单 mutex 锁内含加载；计数器 std::atomic<uint64_t>（relaxed）；
//     stats() 弱一致（计数无锁读 + 表项锁内读）。
//   · §5.6 错误检查顺序六级逐级短路（fbx/dae 先于任何文件系统检查）；
//     pmx 特例：存在性检查接受目录（目录→parse_pmx_group、文件→parse_pmx；
//     目录不存在→not_found；空目录/全失败→unavailable 原样透传 D14）。
//   · §5.8 异常安全：acquire 锁内 try/catch 转 unavailable，异常不外泄；
//     release/clear 成功路径无分配（例外：unload 成功路径必经 key 规范化分配，
//     加锁前执行、异常经兜底 catch 转 unavailable——q4 Q4-2 披露，手册 §5.8
//     为准）；noexcept 成员按 terminate 口径。
//   · D7 路由表编译期固定（load_model 内 switch）；gltf/glb → parse_gltf、
//     obj → parse_obj、pmx → parse_pmx / parse_pmx_group、stl → parse_stl
//     （2 期 T1）；fbx/dae 无 loader（§5.6 第 4 级已挡）。
// 线程口径：查表/改表/记账/触碰/加载全在单 mutex 锁内（D9）；stats 弱一致。
// 错误日志：print(MES::_war/_err, ...)（仅本 TU，模型层其余 TU 不打日志）。
// ==============================================================================

#include "engine/asset/model/model_dispatcher.h"

#include "engine/asset/model/gltf_model.h"
#include "engine/asset/model/model.h"
#include "engine/asset/model/model_format.h"
#include "engine/asset/model/obj_model.h"
#include "engine/asset/model/pmx_model.h"
#include "engine/asset/model/stl_model.h"

#include "file/path.hpp"
#include "message/print.hpp"

#include <exception>
#include <filesystem>
#include <system_error>
#include <type_traits>
#include <utility>

namespace engine::asset {

namespace {

namespace fs = std::filesystem;

/// UTF-8 字节串 → fs::path（宽路径；不走 ACP 窄转换，中文路径安全——
/// 与 obj/gltf/pmx 解析 TU 的 std::u8string 中转口径一致）
fs::path to_fs_path(const std::string& utf8) {
    std::u8string u8(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size());
    return fs::path(std::move(u8));
}

/// fs::path → UTF-8 字节串（u8string() 保证往返无损，不走 generic_string 的窄转换）
std::string to_utf8(const fs::path& p) {
    std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

// ------------------------------------------------------------------------------
// §5.1 路径规范化三步（缓存 key 的路径半区）：
//   ① 通用分隔符归一 `\` → `/`（字节级，UTF-8 安全）；
//   ② lexically_normal() 消 `.`/`..`/重复分隔符；
//   ③ 相对路径基于**当前工作目录**绝对化（file/path.hpp 的 get_current_path 口径）。
// 每次 acquire/unload 现场计算，不缓存 cwd 快照；路径大小写不归一（§5.1）。
// ------------------------------------------------------------------------------
std::string normalize_cache_path(std::string_view raw) {
    std::string unified(raw);
    for (char& c : unified) {
        if (c == '\\') c = '/';
    }
    fs::path p = to_fs_path(unified).lexically_normal();
    if (!p.is_absolute()) {
        // file::get_current_path() → std::filesystem::current_path()（§5.1「经
        // file/path.hpp 口径」）；相对路径每次现场基于 cwd 绝对化。
        p = (file::get_current_path() / p).lexically_normal();
    }
    return to_utf8(p);
}

/// 失败映射（§5.6 第 6 级）：解析失败 → unavailable，解析器错误详情进 message
mylib::result<std::unique_ptr<model>> parse_failed(const std::string& path,
                                                   const std::string& detail) {
    return mylib::result<std::unique_ptr<model>>::failure(
        mylib::error_code::unavailable, "模型解析失败：" + path + "（" + detail + "）");
}

// ------------------------------------------------------------------------------
// D7 内部路由表：modelFormat → loader（编译期固定 switch，不用注册宏/注册表）。
// 调用前提：§5.6 1–4 级已通过（path 非空、格式合法非 unknown、非 fbx/dae）、
// 文件（或 pmx 目录）存在性已确认。loader 禁回调 modelDispatcher 公开接口。
// ------------------------------------------------------------------------------
mylib::result<std::unique_ptr<model>> load_model(const std::string& path, modelFormat fmt) {
    switch (fmt) {
        case modelFormat::gltf:
        case modelFormat::glb: {  // gltf/glb 同一条解析通路（格式维度独立进 key）
            auto parsed = parse_gltf(path);
            if (!parsed) return parse_failed(path, parsed.message());
            return mylib::result<std::unique_ptr<model>>::success(
                std::make_unique<gltfModel>(path, std::move(parsed).value()));
        }
        case modelFormat::obj: {
            auto parsed = parse_obj(path);
            if (!parsed) return parse_failed(path, parsed.message());
            return mylib::result<std::unique_ptr<model>>::success(
                std::make_unique<objModel>(path, std::move(parsed).value()));
        }
        case modelFormat::pmx: {  // D14：文件=单模型；目录=模型组（组是一个缓存条目）
            std::error_code ec;
            const bool is_dir = fs::is_directory(to_fs_path(path), ec);
            if (is_dir) {
                auto group = parse_pmx_group(path);
                if (!group) {
                    // 空目录/全部成员失败 → unavailable 原样透传（D14；message 保留解析层详情）
                    return mylib::result<std::unique_ptr<model>>::failure(
                        mylib::error_code::unavailable, group.message());
                }
                std::unique_ptr<pmxGroupModel> g = std::move(group).value();
                return mylib::result<std::unique_ptr<model>>::success(
                    std::unique_ptr<model>(std::move(g)));  // model 禁移动 ⇒ 只能经 unique_ptr 上转
            }
            auto parsed = parse_pmx(path);
            if (!parsed) return parse_failed(path, parsed.message());
            return mylib::result<std::unique_ptr<model>>::success(
                std::make_unique<pmxModel>(path, std::move(parsed).value()));
        }
        case modelFormat::stl: {
            auto parsed = parse_stl(path);
            if (!parsed) return parse_failed(path, parsed.message());
            return mylib::result<std::unique_ptr<model>>::success(
                std::make_unique<stlModel>(path, std::move(parsed).value()));
        }
        case modelFormat::fbx:
        case modelFormat::dae:
        default:
            // 不可达（§5.6 第 4 级已在路由前挡下）；防御分支如实返回 unsupported
            return mylib::result<std::unique_ptr<model>>::failure(
                mylib::error_code::unsupported,
                "该格式为 r2 扩展点，当前版本未实现：" + std::string(to_string(fmt)));
    }
}

} // namespace

// ------------------------------------------------------------------------------
// cacheKeyHash（key 散列：路径字符串散列 ⊕ 格式散列）
// ------------------------------------------------------------------------------
size_t modelDispatcher::cacheKeyHash::operator()(const cacheKey& key) const noexcept {
    return std::hash<std::string>{}(key.path) ^
           (static_cast<size_t>(key.format) * 0x9e3779b97f4a7c15ull >> 1);
}

// ------------------------------------------------------------------------------
// 构造 / 析构
// ------------------------------------------------------------------------------
modelDispatcher::modelDispatcher(size_t budget_bytes)
    : budget_(budget_bytes), total_bytes_(0) {}

modelDispatcher::~modelDispatcher() {
    // 析构在本 TU（model 完整定义后）：unique_ptr<model> 逐条析构内容。
    // §5.3 事件 2：析构强制移除全部条目（含 borrow>0，打 _war 提示越界借出），
    // 所有已发指针立即失效。锁保护仅防御并发误用（正常用法：析构前无其他线程）。
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& [key, entry] : table_) {
        if (entry.borrow > 0) {
            print(MES::_war,
                  "<modelDispatcher> 析构：条目仍在借出（borrow=" +
                      std::to_string(entry.borrow) + "）被强制移除，已发指针立即失效：" +
                      entry.path);
        }
    }
    // table_/lru_ 随成员析构清空（model 完整，unique_ptr<model> 可安全析构）
}

// ------------------------------------------------------------------------------
// acquire（§5.2 时序 + §5.6 错误检查顺序 + §5.8 异常安全）
// ------------------------------------------------------------------------------
mylib::result<model*> modelDispatcher::acquire(std::string_view path, modelFormat format) {
    // 外层兜底：公开接口不外泄异常（§5.8；正常路径的解析异常由内层捕获转失败值）
    try {
        // ── §5.6 第 1 级：path 为空 ──
        if (path.empty()) {
            return mylib::result<model*>::failure(mylib::error_code::invalid_argument,
                                                  "模型路径为空");
        }
        // ── §5.6 第 2 级：format 超出枚举范围 ──
        // 上限恒等于**枚举末位**（2 期 T1 起为 stl；新增格式值必须同步本处，
        // 否则新格式会被误判 unsupported，方案 §5 风险项）
        using ut_t = std::underlying_type_t<modelFormat>;
        const auto raw = static_cast<ut_t>(format);
        if (raw > static_cast<ut_t>(modelFormat::stl)) {
            return mylib::result<model*>::failure(
                mylib::error_code::unsupported,
                "无法识别模型格式（format 值超出枚举范围）：" + std::to_string(raw));
        }
        // ── §5.6 第 3 级：unknown → 扩展名推断；推断结果即 key 的格式半区 ──
        if (format == modelFormat::unknown) {
            format = from_extension(to_fs_path(std::string(path)).extension().string());
            if (format == modelFormat::unknown) {
                return mylib::result<model*>::failure(
                    mylib::error_code::unsupported,
                    "无法识别模型格式（扩展名：" +
                        to_fs_path(std::string(path)).extension().string() + "）");
            }
        }
        // ── §5.6 第 4 级：fbx/dae（r1 占位）→ unsupported，先于任何文件系统检查 ──
        if (format == modelFormat::fbx || format == modelFormat::dae) {
            return mylib::result<model*>::failure(
                mylib::error_code::unsupported,
                "该格式为 r2 扩展点，当前版本未实现：" + std::string(to_string(format)));
        }

        // §5.1 规范化（现场计算，不缓存 cwd 快照）
        const std::string key_path = normalize_cache_path(path);

        // D9：查表 / 记账 / 触碰 / 加载全部锁内
        std::lock_guard<std::mutex> lock(mutex_);

        // ── 命中（§5.2 第 1 条）：borrow++、hits++、touch LRU → 返回前 enforce_budget() ──
        const cacheKey key{key_path, format};
        auto it = table_.find(key);
        if (it != table_.end()) {
            it->second.borrow += 1;
            hits_.fetch_add(1, std::memory_order_relaxed);
            lru_.splice(lru_.begin(), lru_, it->second.lru_it);  // touch：移到 front（O(1) 无分配）
            enforce_budget();
            return mylib::result<model*>::success(it->second.content.get());
        }

        // ── 未命中：misses++ → 路由 loader（§5.2 第 2 条）──
        misses_.fetch_add(1, std::memory_order_relaxed);

        // §5.6 第 5 级：文件不存在 → not_found（pmx 特例：接受目录，D14）
        std::error_code ec;
        const bool exists = fs::exists(to_fs_path(key_path), ec);
        if (!exists) {
            return mylib::result<model*>::failure(mylib::error_code::not_found,
                                                  "模型文件不存在：" + key_path);
        }

        // §5.6 第 6 级 + §5.8：锁内加载整体 try/catch，异常不外泄
        std::unique_ptr<model> loaded;
        try {
            auto result = load_model(key_path, format);
            if (!result) {
                load_failures_.fetch_add(1, std::memory_order_relaxed);
                print(MES::_err, "<modelDispatcher> " + result.message());
                return mylib::result<model*>::failure(result.error(), result.message());
            }
            loaded = std::move(result).value();
        } catch (const std::exception& e) {
            load_failures_.fetch_add(1, std::memory_order_relaxed);
            print(MES::_err,
                  std::string("<modelDispatcher> 模型解析发生异常：") + e.what());
            return mylib::result<model*>::failure(mylib::error_code::unavailable, e.what());
        } catch (...) {
            load_failures_.fetch_add(1, std::memory_order_relaxed);
            print(MES::_err, "<modelDispatcher> 模型解析发生未知异常");
            return mylib::result<model*>::failure(mylib::error_code::unavailable,
                                                  "模型解析发生未知异常");
        }

        // 成功：入表（内容唯一 owner）、loads++、borrow++ → enforce_budget() → 返回裸指针
        // 入表顺序（q4 Q4-3 收口）：**先 emplace 表项，再触碰 LRU / 记字节账**——
        // emplace 若强异常（bad_alloc），此时尚未动 lru_/total_bytes_，表/LRU/字节账
        // 三者均未变更，不留孤儿键、不虚高字节；push_front 若强异常则回滚刚入的表项。
        // 计数器递增点、enforce_budget 调用点与锁范围均不变（§5.2 时序语义不变）。
        cacheEntry entry;
        entry.content = std::move(loaded);
        entry.path = key_path;
        entry.format = format;
        entry.borrow = 1;  // 本次 acquire 即借出
        auto [pos, inserted] = table_.emplace(key, std::move(entry));
        (void)inserted;
        try {
            lru_.push_front(key);  // 新条目进 MRU 端
            pos->second.lru_it = lru_.begin();
            total_bytes_ += pos->second.content->byte_size();  // §5.4：stats.bytes = Σ byte_size()
        } catch (...) {
            table_.erase(pos);  // 回滚：LRU/字节账失败不留半登记条目（内容随条目析构）
            throw;
        }
        loads_.fetch_add(1, std::memory_order_relaxed);
        enforce_budget();  // 检查点 ①：acquire 成功返回前（本条目 borrow==1，不会被自身淘汰）
        return mylib::result<model*>::success(pos->second.content.get());
    } catch (const std::exception& e) {
        return mylib::result<model*>::failure(mylib::error_code::unavailable, e.what());
    } catch (...) {
        return mylib::result<model*>::failure(mylib::error_code::unavailable,
                                              "模型解析发生未知异常");
    }
}

// ------------------------------------------------------------------------------
// release（§5.3 配对契约 + §5.7 边界：只反查表，不解引用）
// ------------------------------------------------------------------------------
mylib::result<void> modelDispatcher::release(model* m) {
    if (m == nullptr) {
        return mylib::result<void>::failure(mylib::error_code::null_pointer,
                                            "归还的模型指针为空");
    }
    std::lock_guard<std::mutex> lock(mutex_);
    // 按裸指针**身份比对**反查条目（不校验调用方身份；全程不解引用 m）
    for (auto it = table_.begin(); it != table_.end(); ++it) {
        if (it->second.content.get() == m) {
            if (it->second.borrow == 0) {
                print(MES::_war,
                      "<modelDispatcher> release：条目无未归还借出（重复 release）：" +
                          it->second.path);
                return mylib::result<void>::failure(mylib::error_code::not_found,
                                                    "无未归还借出");
            }
            it->second.borrow -= 1;  // 归零即 §5.3 事件 1：已发指针失效
            return mylib::result<void>::success();
        }
    }
    // 未知指针（条目已移除/从未属于本分发器）：not_found + _war，只反查表不解引用
    print(MES::_war, "<modelDispatcher> release：指针无对应缓存条目（已失效或未知指针）");
    return mylib::result<void>::failure(mylib::error_code::not_found, "指针无对应缓存条目");
}

// ------------------------------------------------------------------------------
// unload（§5.3 事件 2：无视借出强制移除；borrow>0 打 _war）
// ------------------------------------------------------------------------------
mylib::result<void> modelDispatcher::unload(std::string_view path, modelFormat format) {
    try {
        // 参数校验同 acquire 的 §5.6 1–4 级（空路径/非法格式/unknown 推断失败/fbx·dae）
        if (path.empty()) {
            return mylib::result<void>::failure(mylib::error_code::invalid_argument,
                                                "模型路径为空");
        }
        using ut_t = std::underlying_type_t<modelFormat>;
        const auto raw = static_cast<ut_t>(format);
        // 上限同 acquire 的第 2 级：恒等于枚举末位（2 期 T1 起为 stl）
        if (raw > static_cast<ut_t>(modelFormat::stl)) {
            return mylib::result<void>::failure(
                mylib::error_code::unsupported,
                "无法识别模型格式（format 值超出枚举范围）：" + std::to_string(raw));
        }
        if (format == modelFormat::unknown) {
            format = from_extension(to_fs_path(std::string(path)).extension().string());
            if (format == modelFormat::unknown) {
                return mylib::result<void>::failure(
                    mylib::error_code::unsupported,
                    "无法识别模型格式（扩展名：" +
                        to_fs_path(std::string(path)).extension().string() + "）");
            }
        }
        if (format == modelFormat::fbx || format == modelFormat::dae) {
            return mylib::result<void>::failure(
                mylib::error_code::unsupported,
                "该格式为 r2 扩展点，当前版本未实现：" + std::string(to_string(format)));
        }

        const std::string key_path = normalize_cache_path(path);
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = table_.find(cacheKey{key_path, format});
        if (it == table_.end()) {
            return mylib::result<void>::failure(mylib::error_code::not_found,
                                                "目标模型不在缓存");
        }
        if (it->second.borrow > 0) {
            print(MES::_war,
                  "<modelDispatcher> unload：条目仍在借出（borrow=" +
                      std::to_string(it->second.borrow) + "）被强制移除，已发指针立即失效：" +
                      it->second.path);
        }
        erase_entry(it);  // 移除条目 + 同步 LRU 链与字节总量
        evictions_explicit_.fetch_add(1, std::memory_order_relaxed);
        return mylib::result<void>::success();
    } catch (const std::exception& e) {
        return mylib::result<void>::failure(mylib::error_code::unavailable, e.what());
    } catch (...) {
        return mylib::result<void>::failure(mylib::error_code::unavailable,
                                            "卸载过程发生未知异常");
    }
}

// ------------------------------------------------------------------------------
// clear（§5.3 事件 2 + §4.4：返回移除条目数）
// ------------------------------------------------------------------------------
size_t modelDispatcher::clear() noexcept {
    // noexcept terminate 口径（§5.8）：std::mutex::lock 理论可抛 system_error，接受 terminate
    std::lock_guard<std::mutex> lock(mutex_);
    const size_t removed = table_.size();
    for (const auto& [key, entry] : table_) {
        if (entry.borrow > 0) {
            print(MES::_war,
                  "<modelDispatcher> clear：条目仍在借出（borrow=" +
                      std::to_string(entry.borrow) + "）被强制移除，已发指针立即失效：" +
                      entry.path);
        }
    }
    lru_.clear();
    table_.clear();  // 各条目 unique_ptr 析构内容（STL 析构，天然 noexcept）
    total_bytes_ = 0;
    if (removed > 0) {
        evictions_explicit_.fetch_add(removed, std::memory_order_relaxed);
    }
    return removed;
}

// ------------------------------------------------------------------------------
// set_budget（§5.4 检查点 ②：缩小立即 enforce_budget；扩大无动作）
// ------------------------------------------------------------------------------
void modelDispatcher::set_budget(size_t budget_bytes) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    // 0 = 不限制：从「不限制」切到有限预算属「缩小」语义，同样立即 enforce（§5.4 检查点②）
    const bool shrunk = (budget_ == 0) ? (budget_bytes != 0) : (budget_bytes < budget_);
    budget_ = budget_bytes;
    if (shrunk) {
        enforce_budget();  // 立即淘汰 borrow==0 的超额项；全为借出中则保留超预算 + _war
    }
}

// ------------------------------------------------------------------------------
// stats（§5.5 弱一致观测面：计数器无锁读 + 表项锁内读）
// ------------------------------------------------------------------------------
modelCacheStats modelDispatcher::stats() const noexcept {
    modelCacheStats s{};
    s.hits = hits_.load(std::memory_order_relaxed);
    s.misses = misses_.load(std::memory_order_relaxed);
    s.loads = loads_.load(std::memory_order_relaxed);
    s.load_failures = load_failures_.load(std::memory_order_relaxed);
    s.evictions_lru = evictions_lru_.load(std::memory_order_relaxed);
    s.evictions_explicit = evictions_explicit_.load(std::memory_order_relaxed);
    // 表项锁内读（与计数器可能来自不同时刻 → 弱一致，只用于观测/趋势断言）
    std::lock_guard<std::mutex> lock(mutex_);
    s.entries = table_.size();
    s.bytes = total_bytes_;  // 维护性总量恒等于 Σ 各条目 byte_size()（内容构造后只读）
    size_t borrowed = 0;
    for (const auto& [key, entry] : table_) {
        if (entry.borrow > 0) ++borrowed;
    }
    s.borrowed = borrowed;
    return s;
}

// ------------------------------------------------------------------------------
// enforce_budget（§5.4：LRU 尾部淘汰 borrow==0 直至 ≤budget；budget==0 不限制）
// ------------------------------------------------------------------------------
void modelDispatcher::enforce_budget() noexcept {
    if (budget_ == 0) return;  // 0 = 不限制
    while (total_bytes_ > budget_ && !lru_.empty()) {
        auto it = table_.find(lru_.back());  // LRU 尾 = 最久未用
        if (it == table_.end()) {            // 防御：链与表不应失步，失步则修剪链
            lru_.pop_back();
            continue;
        }
        if (it->second.borrow > 0) {
            // 无可淘汰条目：保留超预算状态并 _war（不阻断，§5.4）
            print(MES::_war,
                  "<modelDispatcher> 预算 " + std::to_string(budget_) +
                      " 字节已超（当前 " + std::to_string(total_bytes_) +
                      "）且 LRU 尾部条目均在借出，保留超预算状态：" + it->second.path);
            break;
        }
        erase_entry(it);
        evictions_lru_.fetch_add(1, std::memory_order_relaxed);
    }
}

// ------------------------------------------------------------------------------
// erase_entry：表 + LRU 链 + 字节总量三处同步移除（调用方必须已持锁）
// ------------------------------------------------------------------------------
void modelDispatcher::erase_entry(
    std::unordered_map<cacheKey, cacheEntry, cacheKeyHash>::iterator it) noexcept {
    total_bytes_ -= it->second.content->byte_size();  // byte_size() noexcept，与入表时对称
    lru_.erase(it->second.lru_it);
    table_.erase(it);  // unique_ptr 析构内容（STL 析构，noexcept）
}

} // namespace engine::asset
