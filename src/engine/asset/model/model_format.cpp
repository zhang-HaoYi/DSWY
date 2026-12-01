// ==============================================================================
// engine/asset/model/model_format.cpp —— 扩展名推断与格式名实现（engine 模型层 T1）
//
// 落地 include/engine/asset/model/model_format.h 的设计：
//   · from_extension 三步：① 去前导 '.'（一个或多个，".gltf"/"..gltf" 同价）
//     → ② ASCII 转小写（扩展名推断大小写不敏感，§5.1 前半句）→ ③ 查表；
//     表登记七种已知格式（D13 追加 pmx、2 期 T1 追加 stl），未命中（含空串、
//     纯 '.'、未登记后缀、非 ASCII 字节）一律返回 unknown，不抛异常。
//   · 【只做扩展名侧的大小写不敏感】：本文件不触碰路径，不做路径大小写
//     归一（§5.1 后半句——路径大小写不归一是分发器规范化职责，非本 TU）。
//   · to_string 全值 switch 映射，返回静态字面量视图；越界转型值兜底
//     "unknown"（枚举外无其他合法返回，与头注口径一致）。
// 线程口径：纯函数无状态，任意并发安全；无锁无全局表（查表为字面比较）。
// ==============================================================================

#include "engine/asset/model/model_format.h"

#include <string>

namespace engine::asset {

modelFormat from_extension(std::string_view ext) {
    // ① 去掉前导 '.'（一个或多个）：".gltf" / "gltf" / "..gltf" → "gltf"
    while (!ext.empty() && ext.front() == '.') {
        ext.remove_prefix(1);
    }
    if (ext.empty()) {
        return modelFormat::unknown;  // 空串 / 纯 '.'（"."、"..."）→ 未识别
    }

    // ② ASCII 转小写（仅 A–Z；非 ASCII 字节原样保留，天然不命中表内 ASCII 键）
    std::string key;
    key.reserve(ext.size());
    for (const char c : ext) {
        const auto uc = static_cast<unsigned char>(c);
        key.push_back(static_cast<char>(uc >= 'A' && uc <= 'Z' ? uc - 'A' + 'a' : uc));
    }

    // ③ 查表（七种已知格式：D13 追加 pmx、2 期 T1 追加 stl；未命中 → unknown）
    if (key == "gltf") {
        return modelFormat::gltf;
    }
    if (key == "glb") {
        return modelFormat::glb;
    }
    if (key == "obj") {
        return modelFormat::obj;
    }
    if (key == "fbx") {
        return modelFormat::fbx;
    }
    if (key == "dae") {
        return modelFormat::dae;
    }
    if (key == "pmx") {
        return modelFormat::pmx;
    }
    if (key == "stl") {
        return modelFormat::stl;
    }
    return modelFormat::unknown;
}

std::string_view to_string(modelFormat fmt) {
    switch (fmt) {
        case modelFormat::gltf:
            return "gltf";
        case modelFormat::glb:
            return "glb";
        case modelFormat::obj:
            return "obj";
        case modelFormat::fbx:
            return "fbx";
        case modelFormat::dae:
            return "dae";
        case modelFormat::pmx:
            return "pmx";
        case modelFormat::stl:
            return "stl";
        case modelFormat::unknown:
            return "unknown";
    }
    return "unknown";  // 越界转型值兜底（枚举外无其他合法返回）
}

} // namespace engine::asset
