// ==============================================================================
// engine/ecs/storage.cpp —— 组件存储核心实现（r5.1，非模板逻辑全落本文件）
//
// 落地 include/engine/ecs/storage.h 的设计：
//   · 组件类型登记簿：ID 计数（0 保留无效）+ 列操作表（unique_ptr 存表使
//     componentTypeOps 地址恒稳——chunk/archetype 长期持有该指针，登记只
//     增不改、互斥锁保护并发注册/查询，登记幂等、首登记为准）；
//   · chunk：512 行 SoA 列存储，行 swap-remove 回填所需的 move/destroy 全
//     经类型擦除函数表；本文件不感知任何具体组件类型；
//   · archetype：桶尾行回填 + 尾行分配（除尾块外各块恒满——回填只从桶尾
//     取行，洞只可能出现在末尾非空块）；
//   · archetypeStore：签名→桶映射（完整列表比对消解哈希碰撞）+ 迁移原子
//     性——先查/建目标桶、先分配目标行，逐列 move 中途异常则逆序析构已构造
//     目标列并回退目标行（目标行回滚完备；源行已 move 列呈 moved-from、
//     值丢失——详注见 archetypeStore::add/remove_component）。
// ==============================================================================

#include "engine/ecs/storage.h"

#include <algorithm>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>

namespace engine::ecs {
namespace {

/// 进程级组件类型登记簿（函数局部单例，首次调用初始化）
/// · next_id：component_type_of<T>() 首次实例化时取号（0 保留无效）；
/// · ops：下标 = 类型 ID，unique_ptr 存放保证 componentTypeOps 地址恒稳
///   （列函数表被 chunk/archetype 长期持有，vector 扩容不得使其悬空）。
struct componentTypeRegistry {
    std::mutex mutex;
    component_type_id next_id = 1;  ///< 0 保留为无效
    std::vector<std::unique_ptr<componentTypeOps>> ops;
};

componentTypeRegistry& registry() {
    static componentTypeRegistry instance;
    return instance;
}

} // namespace

// ==============================================================================
// 组件类型 ID 分配 + 操作表登记（component_type_of<T>() 的非模板后端）
// ==============================================================================
namespace detail {

component_type_id next_component_type_id() {
    componentTypeRegistry& r = registry();
    std::lock_guard<std::mutex> lock(r.mutex);
    if (r.next_id == 0) {
        return 0;  ///< ID 用尽（2^32-1 之后）：返回无效 ID，调用方建桶时即失败
    }
    return r.next_id++;
}

void register_component_type_ops(component_type_id id, const componentTypeOps& table) {
    if (id == 0 || table.stride == 0) {
        return;  ///< 0 号保留；stride==0 视为无效表
    }
    componentTypeRegistry& r = registry();
    std::lock_guard<std::mutex> lock(r.mutex);
    if (r.ops.size() <= static_cast<size_t>(id)) {
        r.ops.resize(static_cast<size_t>(id) + 1);  ///< 留洞容纳乱序登记
    }
    if (r.ops[id]) {
        return;  ///< 幂等：同一 id 首登记为准，不覆盖
    }
    r.ops[id] = std::make_unique<componentTypeOps>(table);
}

const componentTypeOps* component_type_ops(component_type_id id) noexcept {
    if (id == 0) {
        return nullptr;
    }
    componentTypeRegistry& r = registry();
    std::lock_guard<std::mutex> lock(r.mutex);
    if (static_cast<size_t>(id) >= r.ops.size() || !r.ops[id]) {
        return nullptr;
    }
    return r.ops[id].get();
}

} // namespace detail

// ==============================================================================
// 组件签名：相等 / 包含 / 哈希 / 加减组件
// ==============================================================================
bool componentSignature::operator==(const componentSignature& other) const {
    return ids == other.ids;  ///< 完整 sorted id 列表逐个比对（哈希碰撞桶内消解）
}

bool componentSignature::contains(component_type_id id) const {
    return std::binary_search(ids.begin(), ids.end(), id);  ///< 签名升序
}

size_t componentSignatureHash::operator()(const componentSignature& sig) const noexcept {
    // FNV-1a 风格（顺序敏感；32/64 位 size_t 均为良定义截断）
    size_t h = static_cast<size_t>(1469598103934665603ULL);
    for (component_type_id id : sig.ids) {
        h ^= static_cast<size_t>(id);
        h *= static_cast<size_t>(1099511628211ULL);
    }
    return h;
}

componentSignature signature_with_added(const componentSignature& sig, component_type_id id) {
    componentSignature out = sig;
    auto it = std::lower_bound(out.ids.begin(), out.ids.end(), id);
    if (it == out.ids.end() || *it != id) {
        out.ids.insert(it, id);  ///< 升序插入，保持签名规范形
    }
    return out;
}

componentSignature signature_with_removed(const componentSignature& sig, component_type_id id) {
    componentSignature out = sig;
    auto it = std::lower_bound(out.ids.begin(), out.ids.end(), id);
    if (it != out.ids.end() && *it == id) {
        out.ids.erase(it);
    }
    return out;
}

// ==============================================================================
// chunk —— 512 行 SoA 列存储
// ==============================================================================
chunk::chunk(const componentSignature& sig, const std::vector<const componentTypeOps*>& ops)
    : sig_(sig) {
    columns_.reserve(sig.ids.size());
    entities_.reserve(kRows);  ///< 行句柄预留满额，reserve_row 后续不再分配
    for (size_t i = 0; i < sig.ids.size(); ++i) {
        columnStorage col;
        col.type = sig.ids[i];
        col.ops = (i < ops.size()) ? ops[i] : nullptr;
        if (col.ops == nullptr) {
            throw std::invalid_argument("chunk: 列操作表缺失（archetype 建桶前须预检）");
        }
        col.bytes.resize(kRows * col.ops->stride);  ///< 固定 512 行原始字节（SoA 列）
        columns_.push_back(std::move(col));
    }
}

chunk::~chunk() {
    // world/桶销毁时级联析构全部在用行的组件对象（未构造的行不存在：
    // 迁移中的目标行要么回填完成、要么已被回退）
    for (size_t row = 0; row < row_count_; ++row) {
        for (auto& col : columns_) {
            col.ops->destroy(col.bytes.data() + row * col.ops->stride);
        }
    }
}

size_t chunk::row_count() const noexcept {
    return row_count_;
}

size_t chunk::column_count() const noexcept {
    return columns_.size();
}

bool chunk::has_room() const noexcept {
    return row_count_ < kRows;
}

bool chunk::reserve_row(entity e, size_t& out_row) {
    if (row_count_ >= kRows) {
        return false;
    }
    out_row = row_count_;
    entities_.push_back(e);  ///< 构造期已 reserve(kRows)：不分配、不抛
    ++row_count_;
    return true;  ///< 组件对象此时尚未构造（迁移先分配行、后逐列 move）
}

const entity& chunk::entity_at(size_t row) const {
    static const entity k_none{};
    if (row >= row_count_) {
        return k_none;  ///< 防御：越界返回空实体
    }
    return entities_[row];
}

void* chunk::column_data(size_t column_index, size_t row) {
    if (column_index >= columns_.size() || row >= kRows) {
        return nullptr;  ///< 防御
    }
    auto& col = columns_[column_index];
    return col.bytes.data() + row * col.ops->stride;
}

const void* chunk::column_data(size_t column_index, size_t row) const {
    if (column_index >= columns_.size() || row >= kRows) {
        return nullptr;  ///< 防御
    }
    const auto& col = columns_[column_index];
    return col.bytes.data() + row * col.ops->stride;
}

void chunk::destroy_row_components(size_t row) {
    if (row >= row_count_) {
        return;  ///< 防御
    }
    for (auto& col : columns_) {
        col.ops->destroy(col.bytes.data() + row * col.ops->stride);
    }
}

entity chunk::move_row_from(chunk& src, size_t src_row, size_t dst_row) {
    // 前置：&src 与本块同 archetype（同签名同列序）；dst_row 为原始字节；
    // 两行均有效。逐列移动构造后析构源对象（移动后状态）。
    // 不可回滚路径：move 构造中途抛出即破坏行内一致性（已 move 列的源对象
    // 已析构、行未出栈），依赖组件 nothrow move / POD-ish 约定，无运行时防护。
    entity moved = src.entities_[src_row];
    entities_[dst_row] = moved;
    for (size_t i = 0; i < columns_.size(); ++i) {
        auto& dst_col = columns_[i];
        auto& src_col = src.columns_[i];
        const size_t stride = src_col.ops->stride;
        void* dst_slot = dst_col.bytes.data() + dst_row * stride;
        void* src_slot = src_col.bytes.data() + src_row * stride;
        dst_col.ops->move(dst_slot, src_slot);
        src_col.ops->destroy(src_slot);
    }
    return moved;
}

void chunk::pop_row() {
    if (row_count_ == 0) {
        return;  ///< 防御
    }
    entities_.pop_back();
    --row_count_;
}

// ==============================================================================
// archetype —— 桶：签名 → chunk 链
// ==============================================================================
archetype::archetype(componentSignature sig, std::vector<const componentTypeOps*> ops)
    : sig_(std::move(sig)), ops_(std::move(ops)) {}

const componentSignature& archetype::signature() const noexcept {
    return sig_;
}

size_t archetype::entity_count() const noexcept {
    return total_rows_;
}

bool archetype::has_component(component_type_id id) const noexcept {
    return sig_.contains(id);
}

size_t archetype::column_of(component_type_id id) const noexcept {
    const auto& v = sig_.ids;
    auto it = std::lower_bound(v.begin(), v.end(), id);
    if (it == v.end() || *it != id) {
        return kInvalidColumn;
    }
    return static_cast<size_t>(it - v.begin());
}

const std::vector<std::unique_ptr<chunk>>& archetype::chunks() const noexcept {
    return chunks_;  ///< 【view 入口（r5.2 起消费）】view 逐块扫描入口
}

chunk* archetype::tail_chunk() const noexcept {
    // 桶尾 = 末尾非空块（swap-remove 回填只从桶尾取行；除末尾非空块外
    // 各块恒满——尾行出栈只发生在桶尾）
    for (auto it = chunks_.rbegin(); it != chunks_.rend(); ++it) {
        if ((*it)->row_count() > 0) {
            return it->get();
        }
    }
    return nullptr;
}

mylib::result<rowLocation> archetype::allocate_row(entity e) {
    try {
        chunk* target = nullptr;
        if (!chunks_.empty() && chunks_.back()->has_room()) {
            target = chunks_.back().get();  ///< 末块有空行（含空块复用）
        } else {
            chunks_.push_back(std::make_unique<chunk>(sig_, ops_));
            target = chunks_.back().get();
        }
        size_t row = 0;
        if (!target->reserve_row(e, row)) {
            return mylib::result<rowLocation>::failure(
                mylib::error_code::internal_error, "allocate_row: chunk 行满（不应发生）");
        }
        ++total_rows_;
        return mylib::result<rowLocation>::success(rowLocation{this, target, row});
    } catch (const std::bad_alloc&) {
        return mylib::result<rowLocation>::failure(
            mylib::error_code::internal_error, "allocate_row: chunk 分配失败（内存不足）");
    } catch (const std::exception& ex) {
        // chunk 构建失败（如列操作表缺失的防御路径）：不留下半成型块之外的行
        return mylib::result<rowLocation>::failure(
            mylib::error_code::internal_error, std::string("allocate_row: chunk 构建失败：") + ex.what());
    }
}

mylib::result<void> archetype::release_row(const rowLocation& at, rowRelease& out) {
    out = rowRelease{};
    if (at.arch != this || at.in_chunk == nullptr || at.row >= at.in_chunk->row_count()) {
        return mylib::result<void>::failure(mylib::error_code::not_found,
                                            "release_row: 行定位无效");
    }
    // 先定位桶尾再动状态：失败路径不改任何数据
    chunk* tail = tail_chunk();
    if (tail == nullptr) {
        return mylib::result<void>::failure(mylib::error_code::internal_error,
                                            "release_row: 桶行计数不一致（防御，不可达）");
    }
    chunk* c = at.in_chunk;
    const size_t tail_row = tail->row_count() - 1;
    const bool is_last_row = (tail == c && tail_row == at.row);

    c->destroy_row_components(at.row);  ///< 析构被删行全部组件列
    if (is_last_row) {
        c->pop_row();  ///< 桶尾行：直接出栈，无回填
    } else {
        // swap-remove：桶尾行（实体 + 全列）移动进空位，行保持紧凑
        const entity moved = c->move_row_from(*tail, tail_row, at.row);
        tail->pop_row();
        out.backfilled = true;
        out.backfill_entity = moved;
        out.backfill_location = rowLocation{this, c, at.row};
    }
    --total_rows_;
    return mylib::result<void>::success();
}

void archetype::discard_last_row(const rowLocation& at) {
    // 仅回退「刚分配、未使用」的桶尾行；不析构组件（调用方已回滚已构造列）
    if (at.in_chunk == nullptr) {
        return;
    }
    chunk* tail = tail_chunk();
    if (tail == at.in_chunk && tail->row_count() == at.row + 1) {
        tail->pop_row();
        if (total_rows_ > 0) {
            --total_rows_;
        }
    }
}

// ==============================================================================
// archetypeStore —— 签名 → 桶映射 + 迁移
// ==============================================================================
mylib::result<archetype*> archetypeStore::find_or_create(const componentSignature& sig) {
    auto it = archetypes_.find(sig);
    if (it != archetypes_.end()) {
        return mylib::result<archetype*>::success(&it->second);
    }
    // 建桶前预检全部列操作表：任一未登记则不建桶（防御：id 必先经 component_type_of）
    std::vector<const componentTypeOps*> ops;
    ops.reserve(sig.ids.size());
    for (component_type_id id : sig.ids) {
        const componentTypeOps* table = detail::component_type_ops(id);
        if (table == nullptr) {
            return mylib::result<archetype*>::failure(
                mylib::error_code::internal_error,
                "find_or_create: 组件类型未登记操作表（id=" + std::to_string(id) + "）");
        }
        ops.push_back(table);
    }
    try {
        // try_emplace 原位构造（archetype 非拷贝非移动）；元素节点恒稳，
        // 返回的指针跨后续插入/重哈希有效
        auto inserted = archetypes_.try_emplace(sig, sig, std::move(ops));
        return mylib::result<archetype*>::success(&inserted.first->second);
    } catch (const std::bad_alloc&) {
        return mylib::result<archetype*>::failure(mylib::error_code::internal_error,
                                                  "find_or_create: archetype 分配失败（内存不足）");
    }
}

mylib::result<migrationOutcome> archetypeStore::add_component(entity e,
                                                              const rowLocation& from,
                                                              component_type_id added,
                                                              void* value) {
    if (value == nullptr) {
        return mylib::result<migrationOutcome>::failure(
            mylib::error_code::invalid_argument, "add_component: 组件值为空");
    }
    if (from.arch == nullptr || from.in_chunk == nullptr) {
        return mylib::result<migrationOutcome>::failure(mylib::error_code::not_found,
                                                        "add_component: 源行定位无效");
    }
    const componentSignature& src_sig = from.arch->signature();
    if (src_sig.contains(added)) {
        return mylib::result<migrationOutcome>::failure(mylib::error_code::already_exists,
                                                        "add_component: 组件已存在（防御，world 应先行判重）");
    }
    const componentTypeOps* add_ops = detail::component_type_ops(added);
    if (add_ops == nullptr) {
        return mylib::result<migrationOutcome>::failure(
            mylib::error_code::internal_error, "add_component: 组件类型未登记（防御）");
    }
    // 共享列操作表必然在位：源桶建桶时已逐 id 预检，且登记只增不改。

    // ── 1) 查/建目标桶：失败则源行未动 ───────────────────────────────────
    auto target = find_or_create(signature_with_added(src_sig, added));
    if (!target.ok()) {
        return mylib::result<migrationOutcome>::failure(target.error(), target.message());
    }
    archetype* dst = target.value();

    // ── 2) 先分配目标行：失败则源行未动（目标桶可能留空块，无害）──────────
    auto allocated = dst->allocate_row(e);
    if (!allocated.ok()) {
        return mylib::result<migrationOutcome>::failure(allocated.error(), allocated.message());
    }
    const rowLocation dst_loc = allocated.value();
    chunk* src_chunk = from.in_chunk;
    chunk* dst_chunk = dst_loc.in_chunk;

    // ── 3) 逐列 move 共享列 + 构造新列；任一异常 → 逆序析构已构造目标列 +
    //       回退目标行：目标行回滚完备、行结构与定位表不动；但源行中已 move
    //       的列呈 moved-from（值丢失），非「原样不动」────────────────────
    const auto& src_ids = src_sig.ids;
    size_t shared_done = 0;
    bool added_built = false;
    try {
        for (size_t i = 0; i < src_ids.size(); ++i) {
            const component_type_id t = src_ids[i];
            const size_t j = dst->column_of(t);  ///< 目标签名 = 源签名 + added，必命中
            const componentTypeOps* op = detail::component_type_ops(t);
            op->move(dst_chunk->column_data(j, dst_loc.row), src_chunk->column_data(i, from.row));
            ++shared_done;
        }
        const size_t added_col = dst->column_of(added);
        add_ops->move(dst_chunk->column_data(added_col, dst_loc.row), value);
        added_built = true;
    } catch (...) {
        if (added_built) {
            const size_t added_col = dst->column_of(added);
            add_ops->destroy(dst_chunk->column_data(added_col, dst_loc.row));
        }
        // 回滚范围仅限目标行（逆序析构已构造列 + 退回目标行）；源行中已 move
        // 的列不回滚，呈 moved-from 状态、值丢失
        for (size_t i = shared_done; i-- > 0;) {  ///< 逆序析构已 move 的共享列
            const component_type_id t = src_ids[i];
            const size_t j = dst->column_of(t);
            detail::component_type_ops(t)->destroy(dst_chunk->column_data(j, dst_loc.row));
        }
        dst->discard_last_row(dst_loc);
        return mylib::result<migrationOutcome>::failure(
            mylib::error_code::internal_error,
            "add_component: 组件移动构造抛出，已回退目标行（源行未动）");
    }

    // ── 4) 源行 swap-remove（定位有效、组件全构造，已不可失败）────────────
    rowRelease rel;
    auto released = from.arch->release_row(from, rel);
    if (!released.ok()) {
        return mylib::result<migrationOutcome>::failure(
            mylib::error_code::internal_error,
            "add_component: 迁移后源行释放失败（防御，不可达）：" + released.message());
    }
    migrationOutcome outcome;
    outcome.location = dst_loc;
    outcome.release = rel;
    return mylib::result<migrationOutcome>::success(std::move(outcome));
}

mylib::result<migrationOutcome> archetypeStore::remove_component(entity e,
                                                                  const rowLocation& from,
                                                                  component_type_id removed) {
    if (from.arch == nullptr || from.in_chunk == nullptr) {
        return mylib::result<migrationOutcome>::failure(mylib::error_code::not_found,
                                                        "remove_component: 源行定位无效");
    }
    const componentSignature& src_sig = from.arch->signature();
    if (!src_sig.contains(removed)) {
        return mylib::result<migrationOutcome>::failure(mylib::error_code::not_found,
                                                        "remove_component: 组件不存在（防御，world 应先行判定）");
    }

    // ── 1) 查/建目标桶（removed ∈ 源签名 ⇒ 目标签名 ≠ 源签名）：失败则源行未动 ─
    auto target = find_or_create(signature_with_removed(src_sig, removed));
    if (!target.ok()) {
        return mylib::result<migrationOutcome>::failure(target.error(), target.message());
    }
    archetype* dst = target.value();

    // ── 2) 先分配目标行：失败则源行未动 ───────────────────────────────────
    auto allocated = dst->allocate_row(e);
    if (!allocated.ok()) {
        return mylib::result<migrationOutcome>::failure(allocated.error(), allocated.message());
    }
    const rowLocation dst_loc = allocated.value();
    chunk* src_chunk = from.in_chunk;
    chunk* dst_chunk = dst_loc.in_chunk;

    // ── 3) 逐列 move 共享列（源全列 - removed）；异常则回滚目标行（行结构/
    //       定位表不动；源行已 move 列呈 moved-from，值丢失）──────────────
    const auto& src_ids = src_sig.ids;
    size_t moved_count = 0;
    try {
        for (size_t i = 0; i < src_ids.size(); ++i) {
            if (src_ids[i] == removed) {
                continue;  ///< removed 列不迁移：随源行析构
            }
            const component_type_id t = src_ids[i];
            const size_t j = dst->column_of(t);
            const componentTypeOps* op = detail::component_type_ops(t);
            op->move(dst_chunk->column_data(j, dst_loc.row), src_chunk->column_data(i, from.row));
            ++moved_count;
        }
    } catch (...) {
        // 析构已 move 的前 moved_count 个共享列（同一遍历序；各列相互独立，
        // 析构顺序不影响正确性）→ 回退目标行（目标行回滚完备；源行已 move
        // 列呈 moved-from、值丢失）
        size_t undone = 0;
        for (size_t i = 0; i < src_ids.size() && undone < moved_count; ++i) {
            if (src_ids[i] == removed) {
                continue;
            }
            const component_type_id t = src_ids[i];
            const size_t j = dst->column_of(t);
            detail::component_type_ops(t)->destroy(dst_chunk->column_data(j, dst_loc.row));
            ++undone;
        }
        dst->discard_last_row(dst_loc);
        return mylib::result<migrationOutcome>::failure(
            mylib::error_code::internal_error,
            "remove_component: 组件移动构造抛出，已回退目标行（源行未动）");
    }

    // ── 4) 源行 swap-remove：全列析构（含 removed 原值与 moved-from 共享列）──
    rowRelease rel;
    auto released = from.arch->release_row(from, rel);
    if (!released.ok()) {
        return mylib::result<migrationOutcome>::failure(
            mylib::error_code::internal_error,
            "remove_component: 迁移后源行释放失败（防御，不可达）：" + released.message());
    }
    migrationOutcome outcome;
    outcome.location = dst_loc;
    outcome.release = rel;
    return mylib::result<migrationOutcome>::success(std::move(outcome));
}

size_t archetypeStore::size() const noexcept {
    return archetypes_.size();
}

const archetype_map& archetypeStore::archetypes() const noexcept {
    return archetypes_;  ///< 【view 入口（r5.2 起消费）】桶集只读遍历入口
}

} // namespace engine::ecs
