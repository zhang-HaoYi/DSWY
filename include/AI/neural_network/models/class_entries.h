// class_entries.h - class_name.txt 类别条目格式（旧纯类名 + 扩展条目）
//
// 功能：
// - 定义类别条目类型 ClassEntry / ClassEntries（类名 + 保护标记 + 关键点槽位 + kpt_shape）
// - 声明 class_name.txt 全文的解析、序列化、写出与未占用槽位查询
// - 实现位于 src/AI/neural_network/models/class_entries.cpp
//
// 扩展格式（v1）：
// - 首行固定为 #mylib-class-entries v1（本文件是扩展格式的权威定义）
// - 可选元数据行 #kpt_shape=K,3（K>=1）；未占用槽位 = [0,K) 中没有任何条目占用的槽位
// - 条目行 = 转义后的类名 [TAB 属性]，属性以分号分隔：
//   protected = 保护类（无关键点槽位）；slot=N = 该类占用的关键点槽位（0..K-1）
// - 类名内的反斜杠、TAB、CR、LF 以及行首的 # 用反斜杠转义
//
// 设计约束：
// - 全程 mylib::result，不抛异常
// - 颜色不入文件（由 class_palette.h 按条目数派生）

#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "mylib/result.hpp"

namespace AI::neural_network {

// 扩展格式头行（版本 1）；精确匹配该表头行的文件才按扩展格式解析
inline constexpr const char* kClassEntriesHeader = "#mylib-class-entries v1";
// 扩展格式头行的公共前缀；仅精确头行触发扩展格式，其它以 # 开头的行按旧格式类名保留
inline constexpr const char* kClassEntriesPrefix = "#mylib-class-entries";

// 单个类别条目（行序即 class id 升序）
struct ClassEntry {
    std::string name;            // 类别名（可含空格）
    bool protected_flag = false; // 保护类：不绘制/不训练关键点
    int keypoint_slot = -1;      // 关键点槽位；-1 = 无槽位（保护类/无点类）
};

// class_name.txt 的完整内容
struct ClassEntries {
    std::vector<ClassEntry> entries; // 类别条目，行序即 class id 升序
    std::vector<int> kpt_shape;      // [K,3]；空 = 无关键点元数据（旧文件/det）

    // 关键点槽位数 K（kpt_shape[0]）；无关键点元数据返回 0
    int keypoint_count() const {
        return kpt_shape.empty() ? 0 : kpt_shape[0];
    }

    // 是否声明了关键点元数据
    bool has_keypoint_metadata() const { return !kpt_shape.empty(); }

    // 纯类名列表（顺序与 entries 一致）
    std::vector<std::string> names() const;
};

// 旧纯类名向量 -> 条目（无保护/无槽位/无关键点元数据）
ClassEntries class_entries_from_names(const std::vector<std::string>& names);

// 解析 class_name.txt 全文（旧纯类名格式或扩展格式）
// - 旧格式：每行一个类名（去行尾 CR，保留其余空白与空行，与旧读取语义一致）
// - 扩展格式：首行精确等于头行；元数据/属性非法、槽位越界/重复、保护与槽位冲突等
//   全部返回 parse_error（带 1-based 行号），不静默跳过
mylib::result<ClassEntries> parse_class_entries(const std::string& content);

// 序列化 class_name.txt 全文
// - 无关键点元数据（无 kpt_shape / 无 protected / 无 slot，且类名可逐行表示）：
//   写旧纯类名格式（每个类名一行），保证既有 det 产物与旧读者兼容
// - 否则写扩展格式（含头行与 #kpt_shape 等元数据行）
// - 非法组合（kpt_shape 非 [K,3]、slot 无 kpt_shape/越界/重复、protected 带 slot、
//   扩展格式下的空类名）返回 serialization_error
mylib::result<std::string> serialize_class_entries(const ClassEntries& entries);

// 写出 class_name.txt（序列化 + 覆盖写；失败返回 io_error/serialization_error）
mylib::result<void> save_class_entries_file(
        const std::filesystem::path& path, const ClassEntries& entries);

// 未占用关键点槽位（[0,K) 中没有任何条目占用的槽位，升序）；无 kpt_shape 返回空表
std::vector<int> unused_keypoint_slots(const ClassEntries& entries);

}  // namespace AI::neural_network
