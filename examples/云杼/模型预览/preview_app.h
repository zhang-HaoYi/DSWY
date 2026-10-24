#pragma once

// ==============================================================================
// examples/云杼/模型预览/preview_app.h —— 显示段接口（T8）
//
// 模块用途：
//   · 「模型预览」的**显示段**（SDL2 栈 + rhi 直绘）：接收终端段选好的模型路径、
//     格式与后端字符串，acquire 模型 → mesh_converter 转交错网格 → 开窗渲染几何
//     → 释放。终端段（main.cpp）零 SDL2/GPU，SDL2 栈仅 preview_app.cpp 引入（E2/§5.5）。
//   · `run()` 内分发器实例自活：每次开窗重新 `acquire`、关窗 `release`（配对契约，
//     不缓存裸指针跨帧）。
//
// 后端口径（E4/D6）：字符串 "auto"/"dx12"/"gl" 经 `map_backend` 映射为 rhi 枚举
//   （auto→none、dx12→directx12、gl→opengl），再经 `create_context_with_fallback`
//   解析（auto=Win 下 dx12→gl 回退；dx12 失败回退 gl；gl 不回退；nullptr=失败）。
// 中文路径（D7）：入参 u8_path 为 **UTF-8**（全链路 u8string 中转，本接口收窄串 UTF-8）。
// ==============================================================================

#include <string>

#include "rhi/types.h"                            // rhi::backend_type
#include "engine/asset/model/model_format.h"      // engine::asset::modelFormat

namespace model_preview {

    /// 后端字符串 → rhi 枚举（映射表写死：auto→none、dx12→directx12、gl→opengl）。
    /// 三键之外返回 false（调用方按 invalid_argument 报错退出，D6）。
    bool map_backend(const std::string& s, rhi::backend_type& out);

    /// 显示段主入口。
    /// @param u8_path     UTF-8 模型路径（文件，或 format==pmx 时的目录组）
    /// @param format      模型格式（分发器 acquire 用）
    /// @param backend_str "auto" / "dx12" / "gl"
    /// @param max_frames  0 = 交互循环（ESC / 关窗退出）；>0 = 渲染该帧数后正常退出
    ///                    （--smoke 非交互冒烟用，计划外决策 P1）
    /// @return 0 = 正常退出；非 0 = 失败（后端上下文 / 窗口 / acquire 等，不抛异常、不崩）
    int run(const std::string& u8_path, engine::asset::modelFormat format,
            const std::string& backend_str, int max_frames = 0);

} // namespace model_preview
