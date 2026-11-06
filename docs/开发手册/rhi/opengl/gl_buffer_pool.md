# gl_buffer_pool

> 模块文件：`include/rhi/opengl/gl_buffer_pool.h`（声明） / 无独立 `.cpp`
> 职责：定义 gl_buffer_pool、pending_entry 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/opengl/gl_buffer_pool.h` 的职责是：定义 gl_buffer_pool、pending_entry 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `gl_buffer_pool` | OpenGL 显存缓冲池 | 具体后端或调用方按接口使用 |
| `pending_entry` | pending 延迟退役队列：release_seq 为归还时的提交序号 | 具体后端或调用方按接口使用 |

设计要点：

- `gl_buffer_pool`：OpenGL 显存缓冲池
- `pending_entry`：pending 延迟退役队列：release_seq 为归还时的提交序号

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/opengl/gl_buffer_pool.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../buffer_pool.h` | 由源码声明引入 |
| `#include` | `gl_resources.h` | 由源码声明引入 |
| `#include` | `gl_vram_monitor.h` | 由源码声明引入 |
| `#include` | `deque` | 由源码声明引入 |
| `#include` | `unordered_map` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `algorithm` | 由源码声明引入 |
| `#include` | `cstdint` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class gl_buffer_pool`

OpenGL 显存缓冲池

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `oldest_use` | `uint64_t` | `UINT64_MAX` | 未提供说明 |
| `resident` | `--` | `见定义` | 未提供说明 |

### `struct pending_entry`

pending 延迟退役队列：release_seq 为归还时的提交序号

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `buf` | `rhi::buffer*` | `见定义` | 未提供说明 |
| `release_seq` | `uint64_t` | `见定义` | 未提供说明 |

## 4. API 参考

### `gl_buffer_pool`

继承关系：`public rhi::buffer_pool, public std::enable_shared_from_this<gl_buffer_pool>`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~gl_buffer_pool() override` | 无 | `析构` | 未提供说明 |
| `AI::network::gpu::gpu_tensor acquire(size_t size_bytes) override` | size_bytes: size_t | `AI::network::gpu::gpu_tensor` | ---- rhi::buffer_pool 接口实现 ---- |
| `size_t retire_until(uint64_t submit_seq) override { size_t retired = 0; while (!m_pending.empty() && m_pending.front().release_seq <= submit_seq) { rhi::buffer* buf = m_pending.front().buf; m_pending.pop_front(); ++retired; size_t key = bucket_key(buf->get_size()); auto& free_list = m_free[key]; if (buf->is_overflow()) { buf->release_storage(); } free_list.push_back(buf); const size_t cap = max_resident_for_bucket(key); size_t resident = 0; for (auto* b : free_list) if (!b->is_storage_released()) ++resident` | resident: uint64_t submit_seq) override { size_t retired = 0; while (!m_pending.empty() && m_pending.front().release_seq <= submit_seq) { rhi::buffer* buf = m_pending.front().buf; m_pending.pop_front(); ++retired; size_t key = bucket_key(buf->get_size()); auto& free_list = m_free[key]; if (buf->is_overflow()) { buf->release_storage(); } free_list.push_back(buf); const size_t cap = max_resident_for_bucket(key); size_t = 0; for (auto* b : free_list) if (!b->is_storage_released() | `size_t` | 未提供说明 |
| `while (resident > cap) { rhi::buffer* oldest = nullptr` | cap: resident > | `构造` | 未提供说明 |
| `for (auto* b : free_list)` | free_list: auto* b : | `构造` | 池销毁：物理回收全部未归还缓冲（glDeleteBuffers 由 gl_buffer 析构完成） |
| `if (!oldest) break; oldest->release_storage()` | !oldest) break; oldest->release_storage(: !oldest) break; oldest->release_storage( | `构造` | 未提供说明 |
| `} if (free_count() > m_max_total_free)` | m_max_total_free: free_count() > | `}` | 未提供说明 |
| `public: gl_buffer_pool() = default` | 无 | `public:` | 未提供说明 |
| `m_free.clear()` | 无 | `m_free.` | 未提供说明 |
| `AI::network::gpu::gpu_tensor acquire(size_t size_bytes) override { AI::network::gpu::gpu_tensor t; t.element_count = size_bytes / sizeof(float); t.host_data.resize(t.element_count, 0.0f); rhi::buffer* raw = obtain_raw(size_bytes); if (!raw) { print(MES::_war, "<GL_Buffer_Pool> acquire 失败：{} 字节显存分配 OOM，返回空 buffer", size_bytes); return t; } std::shared_ptr<gl_buffer_pool> self = shared_from_this(); t.buffer = std::shared_ptr<rhi::buffer>(raw, [self](rhi::buffer* b) { self->retire_raw(b); }); return t; }` | element_count: size_t size_bytes) override { AI::network::gpu::gpu_tensor t; t. = size_bytes / sizeof(float); t.host_data.resize(t.element_count, raw: 0.0f); rhi::buffer* = obtain_raw(size_bytes); if (!raw) { print(MES::_war, "<GL_Buffer_Pool> acquire 失败：{} 字节显存分配 OOM，返回空 buffer": "<GL_Buffer_Pool> acquire 失败：{} 字节显存分配 OOM，返回空 buffer", buffer: size_bytes); return t; } std::shared_ptr<gl_buffer_pool> self = shared_from_this(); t. = std::shared_ptr<rhi::buffer>(raw, [self](rhi::buffer* b) { self->retire_raw(b); }: [self](rhi::buffer* b) { self->retire_raw(b); } | `AI::network::gpu::gpu_tensor` | ---- rhi::buffer_pool 接口实现 ---- |
| `t.host_data.resize(t.element_count, 0.0f)` | element_count: t., f: 0.0 | `t.host_data.` | 未提供说明 |
| `rhi::buffer* raw = obtain_raw(size_bytes)` | size_bytes: size_bytes | `rhi::buffer* raw =` | 未提供说明 |
| `print(MES::_war, "<GL_Buffer_Pool> acquire 失败：{} 字节显存分配 OOM，返回空 buffer", size_bytes)` | _war: MES::, "<GL_Buffer_Pool> acquire 失败：{} 字节显存分配 OOM，返回空 buffer": "<GL_Buffer_Pool> acquire 失败：{} 字节显存分配 OOM，返回空 buffer", size_bytes: size_bytes | `构造` | 显存分配失败（GL_OUT_OF_MEMORY）：返回空 buffer 并显式告警，不得静默继续 |
| `std::shared_ptr<gl_buffer_pool> self = shared_from_this()` | 无 | `std::shared_ptr<gl_buffer_pool> self =` | 自定义删除器：最后引用析构时归还池（进 pending），而非 glDeleteBuffers 捕获 shared_ptr 保证池生命周期不短于任何在途缓冲 |
| `self->retire_raw(b)` | b: b | `self->` | 未提供说明 |
| `void release(AI::network::gpu::gpu_tensor buf) override { if (buf.buffer) { buf.buffer.reset(); } }` | AI::network::gpu::gpu_tensor buf) override { if (buf.buffer) { buf.buffer.reset(: AI::network::gpu::gpu_tensor buf) override { if (buf.buffer) { buf.buffer.reset( | `void` | 未提供说明 |
| `buf.buffer.reset()` | 无 | `buf.buffer.` | 未提供说明 |
| `size_t retire_until(uint64_t submit_seq) override { size_t retired = 0; while (!m_pending.empty() && m_pending.front().release_seq <= submit_seq) { rhi::buffer* buf = m_pending.front().buf; m_pending.pop_front(); ++retired; size_t key = bucket_key(buf->get_size()); auto& free_list = m_free[key]; if (buf->is_overflow()) { buf->release_storage(); } free_list.push_back(buf); const size_t cap = max_resident_for_bucket(key); size_t resident = 0; for (auto* b : free_list) if (!b->is_storage_released()) ++resident; while (resident > cap) { rhi::buffer* oldest = nullptr; uint64_t oldest_use = UINT64_MAX; for (auto* b : free_list) { if (b->is_storage_released()) continue; auto it = m_last_use.find(b); const uint64_t u = (it == m_last_use.end()) ? 0 : it->second; if (u < oldest_use) { oldest_use = u; oldest = b; } } if (!oldest) break; oldest->release_storage(); --resident; } if (free_count() > m_max_total_free) { rhi::buffer* victim = free_list.back(); free_list.pop_back(); victim->release_storage(); m_generation.erase(victim); m_last_use.erase(victim); delete victim; } } return retired; }` | victim: uint64_t submit_seq) override { size_t retired = 0; while (!m_pending.empty() && m_pending.front().release_seq <= submit_seq) { rhi::buffer* buf = m_pending.front().buf; m_pending.pop_front(); ++retired; size_t key = bucket_key(buf->get_size()); auto& free_list = m_free[key]; if (buf->is_overflow()) { buf->release_storage(); } free_list.push_back(buf); const size_t cap = max_resident_for_bucket(key); size_t resident = 0; for (auto* b : free_list) if (!b->is_storage_released()) ++resident; while (resident > cap) { rhi::buffer* oldest = nullptr; uint64_t oldest_use = UINT64_MAX; for (auto* b : free_list) { if (b->is_storage_released()) continue; auto it = m_last_use.find(b); const uint64_t u = (it == m_last_use.end()) ? 0 : it->second; if (u < oldest_use) { oldest_use = u; oldest = b; } } if (!oldest) break; oldest->release_storage(); --resident; } if (free_count() > m_max_total_free) { rhi::buffer* = free_list.back(); free_list.pop_back(); victim->release_storage(); m_generation.erase(victim); m_last_use.erase(victim | `size_t` | 未提供说明 |
| `m_pending.pop_front()` | 无 | `m_pending.` | 未提供说明 |
| `size_t key = bucket_key(buf->get_size())` | buf->get_size(): buf->get_size() | `size_t key =` | 未提供说明 |
| `buf->release_storage()` | 无 | `buf->` | 未提供说明 |
| `free_list.push_back(buf)` | buf: buf | `free_list.` | 未提供说明 |
| `const size_t cap = max_resident_for_bucket(key)` | key: key | `const size_t cap =` | LRU 卸载（驻留预算控制）：该桶「有 VRAM」的空闲数超预算时，释放最久 未用的（保留 GL 句柄，数据以 host_data 为准）——热缓冲保留 VRAM 复用 零替换（消除存储替换残留），冷缓冲卸载不占显存 |
| `auto it = m_last_use.find(b)` | b: b | `auto it = m_last_use.` | 未提供说明 |
| `rhi::buffer* victim = free_list.back()` | 无 | `rhi::buffer* victim = free_list.` | 未提供说明 |
| `free_list.pop_back()` | 无 | `free_list.` | 未提供说明 |
| `m_generation.erase(victim)` | victim: victim | `m_generation.` | 未提供说明 |
| `uint64_t current_submit_seq() const override { return m_submit_seq; }` | 无 | `uint64_t` | 未提供说明 |
| `void reset() { for (auto& [key, list] : m_free) { for (rhi::buffer* b : list) delete b; } for (auto& e : m_pending) { delete e.buf; } m_free.clear(); m_pending.clear(); m_generation.clear(); m_last_use.clear(); m_held_per_bucket.clear(); m_created_count = 0; m_reused_count = 0; m_submit_seq = 0; m_use_seq = 0; m_overflow_active = false; m_last_log_pct = -1; }` | ) { for (auto& [key, list] : m_free) { for (rhi::buffer* b : list) delete b; } for (auto& e : m_pending) { delete e.buf; } m_free.clear(); m_pending.clear(); m_generation.clear(); m_last_use.clear(); m_held_per_bucket.clear(: ) { for (auto& [key, list] : m_free) { for (rhi::buffer* b : list) delete b; } for (auto& e : m_pending) { delete e.buf; } m_free.clear(); m_pending.clear(); m_generation.clear(); m_last_use.clear(); m_held_per_bucket.clear( | `void` | 清空池内全部缓冲并复位统计（测试隔离 / 重建用） 注：仍在用户侧存活的缓冲不受影响（其删除器持有池 shared_ptr，归还时正常入队） |
| `size_t created_count() const { return m_created_count; }` | 无 | `size_t` | 累计新建的 GL 缓冲对象数（池空时通过 glGenBuffers+glBufferData 创建） |
| `size_t reused_count() const { return m_reused_count; }` | 无 | `size_t` | 累计命中空闲表复用的次数 |
| `size_t free_count() const { size_t n = 0; for (auto& [key, list] : m_free) n += list.size(); return n; }` | ) const { size_t n = 0; for (auto& [key, list] : m_free) n +: ) const { size_t n = 0; for (auto& [key, list] : m_free) n + = list.size( | `size_t` | 当前空闲表缓冲总数（可复用） |
| `for (auto& [key, list] : m_free) n += list.size()` | auto& [key, list] : m_free) n +: auto& [key, list] : m_free) n + = list.size( | `构造` | 未提供说明 |
| `size_t pending_count() const { return m_pending.size(); }` | ) const { return m_pending.size(: ) const { return m_pending.size( | `size_t` | 当前 pending 延迟退役队列长度（未确认，不可复用） |
| `return m_pending.size()` | 无 | `return m_pending.` | 当前 pending 延迟退役队列长度（未确认，不可复用） |
| `uint32_t get_generation(const rhi::buffer* buf) const { auto it = m_generation.find(buf); return it == m_generation.end() ? 0u : it->second; }` | const rhi::buffer* buf) const { auto it = m_generation.find(buf); return it =: const rhi::buffer* buf) const { auto it = m_generation.find(buf); return it = = m_generation.end( | `uint32_t` | 查询缓冲代次（未池化的缓冲返回 0） |
| `auto it = m_generation.find(buf)` | buf: buf | `auto it = m_generation.` | 未提供说明 |
| `void dump_stats(const std::string& label) { std::string buckets; for (const auto& [key, list] : m_free) { if (!list.empty()) buckets += std::to_string(key / 1024) + "K:" + std::to_string(list.size()) + " "; } std::string held; for (const auto& [key, n] : m_held_per_bucket) { if (n > 0) held += std::to_string(key / 1024) + "K:" + std::to_string(n) + " "; } size_t total = 0, used = 0; int pct = -1; if (m_vram.query_usage(total, used) && total > 0) { pct = static_cast<int>((used > total ? total : used) * 100 / total); } print(MES::_inf, "[POOL-DUMP][{}] created={} reused={} pending={} free={} \| buckets[{}] \| held[{}] \| vram={}% (used {}MB/total {}MB)", label, m_created_count, m_reused_count, m_pending.size(), free_count(), buckets, held, pct, used >> 20, total >> 20); }` | pct: const std::string& label) { std::string buckets; for (const auto& [key, list] : m_free) { if (!list.empty()) buckets += std::to_string(key / 1024) + "K:" + std::to_string(list.size()) + " "; } std::string held; for (const auto& [key, n] : m_held_per_bucket) { if (n > 0) held += std::to_string(key / 1024) + "K:" + std::to_string(n) + " "; } size_t total = 0, used = 0; int = -1; if (m_vram.query_usage(total, vram: used) && total > 0) { pct = static_cast<int>((used > total ? total : used) * 100 / total); } print(MES::_inf, "[POOL-DUMP][{}] created={} reused={} pending={} free={} \| buckets[{}] \| held[{}] \| = {}% (used {}MB/total {}MB)", label, m_created_count, m_reused_count, m_pending.size(), free_count(), buckets, held, pct, used >> 20, total >> 20 | `void` | [临时诊断] 打印缓冲池统计：累计 created/reused、pending/free 队列长度、 各桶空闲 buffer 数、显存使用率（NVX/DXGI 查询） |
| `print(MES::_inf, "[POOL-DUMP][{}] created={} reused={} pending={} free={} \| buckets[{}] \| held[{}] \| vram={}% (used {}MB/total {}MB)", label, m_created_count, m_reused_count, m_pending.size(), free_count(), buckets, held, pct, used >> 20, total >> 20)` | _inf: MES::, vram: "[POOL-DUMP][{}] created={} reused={} pending={} free={} \| buckets[{}] \| held[{}] \| = {}% (used {}MB/total {}MB)", label: label, m_created_count: m_created_count, m_reused_count: m_reused_count, m_pending.size(): m_pending.size(), free_count(): free_count(), buckets: buckets, held: held, pct: pct, used >> 20, total >> 20: used >> 20, total >> 20 | `构造` | 未提供说明 |
| `std::string stats_summary() override { size_t total = 0, used = 0; int pct = -1; if (m_vram.query_usage(total, used) && total > 0) { pct = static_cast<int>((used > total ? total : used) * 100 / total); } std::string s = "created=" + std::to_string(m_created_count) + " reused=" + std::to_string(m_reused_count) + " pending=" + std::to_string(m_pending.size()) + " free=" + std::to_string(free_count()); if (pct >= 0) s += " vram=" + std::to_string(pct) + "%"; return s; }` | vram: ) override { size_t total = 0, used = 0; int pct = -1; if (m_vram.query_usage(total, used) && total > 0) { pct = static_cast<int>((used > total ? total : used) * 100 / total); } std::string s = "created=" + std::to_string(m_created_count) + " reused=" + std::to_string(m_reused_count) + " pending=" + std::to_string(m_pending.size()) + " free=" + std::to_string(free_count()); if (pct >= 0) s += " = " + std::to_string(pct | `std::string` | 紧凑统计摘要（供训练每 epoch 健康输出融合）：created/reused/pending/free + 显存使用率 |
| `std::string s = "created=" + std::to_string(m_created_count) + " reused=" + std::to_string(m_reused_count) + " pending=" + std::to_string(m_pending.size()) + " free=" + std::to_string(free_count())` | free: m_created_count) + " reused=" + std::to_string(m_reused_count) + " pending=" + std::to_string(m_pending.size()) + " = " + std::to_string(free_count() | `std::string s = "created=" +` | 未提供说明 |
| `private: static size_t bucket_key(size_t size_bytes) { size_t key = 1024; while (key < size_bytes) key <<= 1; return key; }` | key: size_t size_bytes) { size_t = 1024; while (key < size_bytes | `private: static size_t` | 2 幂分桶：返回 >= size_bytes 的最小 2 幂（最小桶 1KB） |
| `rhi::buffer* obtain_raw(size_t size_bytes) { update_overflow_state(); size_t key = bucket_key(size_bytes); auto& free_list = m_free[key]; if (!free_list.empty()) { auto it = free_list.end(); for (auto i = free_list.begin(); i != free_list.end(); ++i) { if (!(*i)->is_storage_released()) { it = i; break; } } rhi::buffer* buf = (it != free_list.end()) ? *it : free_list.back(); if (it != free_list.end()) free_list.erase(it); else free_list.pop_back(); ++m_generation[buf]; ++m_reused_count; ++m_use_seq; m_last_use[buf] = m_use_seq; buf->set_overflow(m_overflow_active); if (!buf->is_overflow() && buf->is_storage_released()) { if (!buf->ensure_storage()) { print(MES::_err, "<GL_Buffer_Pool> 复用缓冲重新分配显存失败: " "GL_OUT_OF_MEMORY (桶 {} 字节)", key); free_list.push_back(buf); return nullptr; } } ++m_held_per_bucket[key]; return buf; } while (glGetError() != GL_NO_ERROR) {} auto* buf = new gl_buffer(key, rhi::buffer_type::storage, rhi::buffer_usage::storage_buffer, rhi::memory_property::host_visible); if (glGetError() == GL_OUT_OF_MEMORY) { print(MES::_err, "<GL_Buffer_Pool> glBufferData 显存分配失败: GL_OUT_OF_MEMORY " "(请求 {} 字节, 桶 {} 字节)", size_bytes, key); delete buf; return nullptr; } m_generation[buf] = 1; ++m_created_count; ++m_use_seq; m_last_use[buf] = m_use_seq; ++m_held_per_bucket[key]; if (m_overflow_active) { buf->set_overflow(true); buf->release_storage(); } return buf; }` | m_last_use: size_t size_bytes) { update_overflow_state(); size_t key = bucket_key(size_bytes); auto& free_list = m_free[key]; if (!free_list.empty()) { auto it = free_list.end(); for (auto i = free_list.begin(); i != free_list.end(); ++i) { if (!(*i)->is_storage_released()) { it = i; break; } } rhi::buffer* buf = (it != free_list.end()) ? *it : free_list.back(); if (it != free_list.end()) free_list.erase(it); else free_list.pop_back(); ++m_generation[buf]; ++m_reused_count; ++m_use_seq; m_last_use[buf] = m_use_seq; buf->set_overflow(m_overflow_active); if (!buf->is_overflow() && buf->is_storage_released()) { if (!buf->ensure_storage()) { print(MES::_err, "<GL_Buffer_Pool> 复用缓冲重新分配显存失败: " "GL_OUT_OF_MEMORY (桶 {} 字节)", key); free_list.push_back(buf); return nullptr; } } ++m_held_per_bucket[key]; return buf; } while (glGetError() != GL_NO_ERROR) {} auto* buf = new gl_buffer(key, rhi::buffer_type::storage, rhi::buffer_usage::storage_buffer, rhi::memory_property::host_visible); if (glGetError() == GL_OUT_OF_MEMORY) { print(MES::_err, "<GL_Buffer_Pool> glBufferData 显存分配失败: GL_OUT_OF_MEMORY " "(请求 {} 字节, 桶 {} 字节)", size_bytes, key); delete buf; return nullptr; } m_generation[buf] = 1; ++m_created_count; ++m_use_seq; m_last_use[buf] = m_use_seq; ++m_held_per_bucket[key]; if (m_overflow_active) { buf->set_overflow(true); buf->release_storage( | `rhi::buffer*` | 池内取缓冲：空闲表命中则复用（代次 +1），否则新建 gl_buffer |
| `update_overflow_state()` | 无 | `构造` | 溢出模式检查：显存使用率接近爆时，本次获取的缓冲进入溢出模式 （进入/退出/进行中的告警日志在 update_overflow_state 内节流输出） |
| `size_t key = bucket_key(size_bytes)` | size_bytes: size_bytes | `size_t key =` | 未提供说明 |
| `auto it = free_list.end()` | 无 | `auto it = free_list.` | 热优先：优先复用「有 VRAM」的缓冲（零替换，消除存储替换残留） |
| `for (auto i = free_list.begin()` | i: auto = free_list.begin( | `构造` | 未提供说明 |
| `rhi::buffer* buf = (it != free_list.end()) ? *it : free_list.back()` | )) ? *it : free_list.back(: )) ? *it : free_list.back( | `rhi::buffer* buf = (it != free_list.` | 未提供说明 |
| `if (it != free_list.end()) free_list.erase(it)` | it !: it ! = free_list.end()) free_list.erase(it | `构造` | 未提供说明 |
| `buf->set_overflow(m_overflow_active)` | m_overflow_active: m_overflow_active | `buf->` | 溢出模式下复用缓冲同样标记溢出（回池时释放 VRAM） |
| `print(MES::_err, "<GL_Buffer_Pool> 复用缓冲重新分配显存失败: " "GL_OUT_OF_MEMORY (桶 {} 字节)", key)` | _err: MES::, "<GL_Buffer_Pool> 复用缓冲重新分配显存失败: " "GL_OUT_OF_MEMORY (桶 {} 字节)": "<GL_Buffer_Pool> 复用缓冲重新分配显存失败: " "GL_OUT_OF_MEMORY (桶 {} 字节)", key: key | `构造` | 未提供说明 |
| `auto* buf = new gl_buffer(key, rhi::buffer_type::storage, rhi::buffer_usage::storage_buffer, rhi::memory_property::host_visible)` | key: key, storage: rhi::buffer_type::, storage_buffer: rhi::buffer_usage::, host_visible: rhi::memory_property:: | `auto* buf = new` | 未提供说明 |
| `print(MES::_err, "<GL_Buffer_Pool> glBufferData 显存分配失败: GL_OUT_OF_MEMORY " "(请求 {} 字节, 桶 {} 字节)", size_bytes, key)` | _err: MES::, "<GL_Buffer_Pool> glBufferData 显存分配失败: GL_OUT_OF_MEMORY " "(请求 {} 字节, 桶 {} 字节)": "<GL_Buffer_Pool> glBufferData 显存分配失败: GL_OUT_OF_MEMORY " "(请求 {} 字节, 桶 {} 字节)", size_bytes: size_bytes, key: key | `构造` | 未提供说明 |
| `buf->set_overflow(true)` | true: true | `buf->` | 未提供说明 |
| `void retire_raw(rhi::buffer* raw) { m_pending.push_back({raw, m_submit_seq}); --m_held_per_bucket[bucket_key(raw->get_size())]; }` | raw: rhi::buffer* raw) { m_pending.push_back({, m_submit_seq}); --m_held_per_bucket[bucket_key(raw->get_size(): m_submit_seq}); --m_held_per_bucket[bucket_key(raw->get_size() | `void` | 归还底层缓冲到 pending 延迟退役队列（标记当前提交序号） |
| `m_pending.push_back({raw, m_submit_seq})` | raw: {, m_submit_seq}: m_submit_seq} | `m_pending.` | 未提供说明 |
| `int vram_usage_pct() { size_t total = 0, used = 0; if (!m_vram.query_usage(total, used) \|\| total == 0) return -1; const size_t u = (used > total) ? total : used; return static_cast<int>(u * 100 / total); }` | u: ) { size_t total = 0, used = 0; if (!m_vram.query_usage(total, used) \|\| total == 0) return -1; const size_t = (used > total) ? total : used; return static_cast<int>(u * 100 / total | `int` | 查询当前显存使用率（0-100 整数百分比） |
| `virtual void update_overflow_state() { const int pct = vram_usage_pct(); if (pct < 0) return; if (!m_overflow_active) { if (pct >= k_overflow_pct) { m_overflow_active = true; m_last_log_pct = pct; print(MES::_war, "<rhi_buffer> vram已使用{}% 显存使用率超阈值({}%)，" "缓冲池进入溢出模式：新缓冲驻留主机内存，使用时上传、用完释放", pct, k_overflow_pct); } } else { if (pct < k_exit_pct) { m_overflow_active = false; m_last_log_pct = -1; print(MES::_war, "<rhi_buffer> vram已使用{}% 显存使用率回落({}%)，退出溢出模式", pct, k_exit_pct); } else if (pct >= m_last_log_pct + k_log_step_pct) { m_last_log_pct = pct; print(MES::_war, "<rhi_buffer> vram已使用{}% 溢出模式进行中", pct); } } }` | m_last_log_pct: ) { const int pct = vram_usage_pct(); if (pct < 0) return; if (!m_overflow_active) { if (pct >= k_overflow_pct) { m_overflow_active = true; = pct; print(MES::_war, "<rhi_buffer> vram已使用{}% 显存使用率超阈值({}%)，" "缓冲池进入溢出模式：新缓冲驻留主机内存，使用时上传、用完释放": "<rhi_buffer> vram已使用{}% 显存使用率超阈值({}%)，" "缓冲池进入溢出模式：新缓冲驻留主机内存，使用时上传、用完释放", pct: pct, m_last_log_pct: k_overflow_pct); } } else { if (pct < k_exit_pct) { m_overflow_active = false; m_last_log_pct = -1; print(MES::_war, "<rhi_buffer> vram已使用{}% 显存使用率回落({}%)，退出溢出模式", pct, k_exit_pct); } else if (pct >= m_last_log_pct + k_log_step_pct) { = pct; print(MES::_war, "<rhi_buffer> vram已使用{}% 溢出模式进行中": "<rhi_buffer> vram已使用{}% 溢出模式进行中", pct: pct | `void` | 刷新溢出模式状态：按当前使用率决定进入/退出，并节流打印告警日志 （使用率首次 >=85% 打印进入 |
| `const int pct = vram_usage_pct()` | 无 | `const int pct =` | 未提供说明 |
| `print(MES::_war, "<rhi_buffer> vram已使用{}% 显存使用率超阈值({}%)，" "缓冲池进入溢出模式：新缓冲驻留主机内存，使用时上传、用完释放", pct, k_overflow_pct)` | _war: MES::, "<rhi_buffer> vram已使用{}% 显存使用率超阈值({}%)，" "缓冲池进入溢出模式：新缓冲驻留主机内存，使用时上传、用完释放": "<rhi_buffer> vram已使用{}% 显存使用率超阈值({}%)，" "缓冲池进入溢出模式：新缓冲驻留主机内存，使用时上传、用完释放", pct: pct, k_overflow_pct: k_overflow_pct | `构造` | 未提供说明 |
| `print(MES::_war, "<rhi_buffer> vram已使用{}% 显存使用率回落({}%)，退出溢出模式", pct, k_exit_pct)` | _war: MES::, "<rhi_buffer> vram已使用{}% 显存使用率回落({}%)，退出溢出模式": "<rhi_buffer> vram已使用{}% 显存使用率回落({}%)，退出溢出模式", pct: pct, k_exit_pct: k_exit_pct | `构造` | 未提供说明 |
| `print(MES::_war, "<rhi_buffer> vram已使用{}% 溢出模式进行中", pct)` | _war: MES::, "<rhi_buffer> vram已使用{}% 溢出模式进行中": "<rhi_buffer> vram已使用{}% 溢出模式进行中", pct: pct | `构造` | 未提供说明 |
| `private: size_t max_resident_for_bucket(size_t key) const { const size_t budget = k_bucket_vram_budget / key; return std::max<size_t>(2, budget); }` | budget: size_t key) const { const size_t = k_bucket_vram_budget / key; return std::max<size_t>(2, budget: budget | `private: size_t` | LRU 驻留预算：该桶最多保留（占有 VRAM）的空闲缓冲数 |

## 5. 行为详解

该模块没有独立实现文件。内联方法的行为以头文件定义为准，后端行为由各后端实现决定。

边界与并发约定：

| 项目 | 约定 |
|---|---|
| 线程 | 源码未声明跨线程安全；调用方按模块自己的生命周期使用 |
| 资源 | 指针或句柄的生命周期由创建方管理 |

## 6. 常见问题

**头文件中的默认参数是否可以省略？**  
签名中带有默认值的参数可以省略，省略后的行为等同于在调用处显式传入该默认值。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。

