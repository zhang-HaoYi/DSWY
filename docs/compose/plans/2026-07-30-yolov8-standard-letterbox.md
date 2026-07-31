# YOLOv8 标准 Letterbox 对齐 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 将训练/验证/推理的预处理统一为标准 YOLOv8 letterbox（保持宽高比 + padding），后处理统一为 xyxy 格式 + letterbox 反算，彻底消除坐标偏移问题。

**Architecture:** 复用已有 `yolo_preprocessor`（yolo_dataset.h）的 letterbox 逻辑，但改为不依赖 OpenCV 的 stbi 版本。训练/验证预处理输出 `[tensor, scale, pad_x, pad_y]`，后处理用相同参数反算回原图坐标。

**Tech Stack:** C++20, stbi_load, 已有 yolo_preprocessor 作为参考实现

## Global Constraints

- 编译器: MSVC 14.44, C++20
- 不引入新第三方依赖（OpenCV 仅在 CV_frame 宏保护下使用）
- 训练/验证路径不能依赖 OpenCV
- 检测结果统一为 xyxy 格式（已改完 detection struct）
- 所有改动编译通过即验收

## 涉及文件

| 文件 | 职责 |
|------|------|
| `include/AI/network/api/full_trainer.h` | 训练预处理：letterbox 替换 direct resize |
| `include/AI/network/api/network.h` | 验证预处理 + 后处理反算 |
| `include/AI/network/Compatible/yolov8/yolov8.h` | `run_inference` 后处理一致性 |
| `include/AI/network/api/yolo_dataset.h` | 参考实现（不动） |

---

### Task 1: 训练预处理 — letterbox 替换 direct resize

**Covers:** 训练图像预处理、bbox 坐标变换

**Files:**
- Modify: `include/AI/network/api/full_trainer.h:210-241`

**当前代码（direct resize）：**
```cpp
// 最近邻 resize 到目标尺寸, CHW 格式
std::vector<float> resized(flat_size, 0.0f);
for (int c = 0; c < target_channels; ++c) {
    for (int th = 0; th < target_height; ++th) {
        int sh = th * h / target_height;
        for (int tw = 0; tw < target_width; ++tw) {
            int sw = tw * w / target_width;
            int src_idx = (sh * w + sw) * 3 + c;
            int dst_idx = c * target_height * target_width + th * target_width + tw;
            if (src_idx < w * h * 3) {
                resized[dst_idx] = px[src_idx] / 255.0f;
            }
        }
    }
}
inputs.push_back(std::move(resized));
stbi_image_free(px);
// 目标数据
float scale_x = (float)target_width  / (float)w;
float scale_y = (float)target_height / (float)h;
targets.push_back({s.target[0], s.target[1]*scale_x, s.target[2]*scale_y, s.target[3]*scale_x, s.target[4]*scale_y});
```

**替换为（letterbox）：**
```cpp
// YOLOv8 标准 letterbox：保持宽高比 + padding
float scale = static_cast<float>(target_width) / std::max(w, h);
int new_w = static_cast<int>(w * scale);
int new_h = static_cast<int>(h * scale);
int pad_x = (target_width - new_w) / 2;
int pad_y = (target_height - new_h) / 2;

std::vector<float> resized(flat_size, 0.0f);  // 全零 = black padding
for (int c = 0; c < target_channels; ++c) {
    for (int nh = 0; nh < new_h; ++nh) {
        int sh = nh * h / new_h;
        for (int nw = 0; nw < new_w; ++nw) {
            int sw = nw * w / new_w;
            int src_idx = (sh * w + sw) * 3 + c;
            int dst_idx = c * target_height * target_width + (nh + pad_y) * target_width + (nw + pad_x);
            if (src_idx < w * h * 3) {
                resized[dst_idx] = px[src_idx] / 255.0f;
            }
        }
    }
}
inputs.push_back(std::move(resized));
stbi_image_free(px);

// 目标 bbox 变换：原图像素 → letterbox 模型空间（归一化到 [0,1]）
float orig_cx = s.target[1] + s.target[3] / 2.0f;  // COCO: x,y,w,h → center
float orig_cy = s.target[2] + s.target[4] / 2.0f;
float bbox_w = s.target[3];
float bbox_h = s.target[4];
float new_cx = (orig_cx * scale + pad_x) / static_cast<float>(target_width);
float new_cy = (orig_cy * scale + pad_y) / static_cast<float>(target_height);
float new_bw = (bbox_w * scale) / static_cast<float>(target_width);
float new_bh = (bbox_h * scale) / static_cast<float>(target_height);
targets.push_back({s.target[0], new_cx, new_cy, new_bw, new_bh});
```

- [ ] **Step 1:** 修改 full_trainer.h 中 COCO 图像加载分支（line 210-241），替换为 letterbox 预处理
- [ ] **Step 2:** 编译验证 `cmake --build build --config Release -- /m /nologo`，确认无新增 error

---

### Task 2: 验证预处理 — letterbox 替换 direct resize

**Covers:** 验证图像预处理

**Files:**
- Modify: `include/AI/network/api/network.h:1152-1169`

**当前代码（direct resize）：**
```cpp
const int target_h = 640, target_w = 640, target_c = 3;
std::vector<float> input_tensor(target_c * target_h * target_w, 0.0f);
for (int c = 0; c < target_c; ++c) {
    for (int th = 0; th < target_h; ++th) {
        int sh = th * h / target_h;
        for (int tw = 0; tw < target_w; ++tw) {
            int sw = tw * w / target_w;
            int src_idx = (sh * w + sw) * 3 + c;
            int dst_idx = c * target_h * target_w + th * target_w + tw;
            if (src_idx < w * h * 3) {
                input_tensor[dst_idx] = px[src_idx] / 255.0f;
            }
        }
    }
}
```

**替换为（letterbox）：**
```cpp
const int target_h = 640, target_w = 640, target_c = 3;
float lb_scale = static_cast<float>(target_w) / std::max(w, h);
int new_w = static_cast<int>(w * lb_scale);
int new_h = static_cast<int>(h * lb_scale);
int pad_x = (target_w - new_w) / 2;
int pad_y = (target_h - new_h) / 2;

std::vector<float> input_tensor(target_c * target_h * target_w, 0.0f);
for (int c = 0; c < target_c; ++c) {
    for (int nh = 0; nh < new_h; ++nh) {
        int sh = nh * h / new_h;
        for (int nw = 0; nw < new_w; ++nw) {
            int sw = nw * w / new_w;
            int src_idx = (sh * w + sw) * 3 + c;
            int dst_idx = c * target_h * target_w + (nh + pad_y) * target_w + (nw + pad_x);
            if (src_idx < w * h * 3) {
                input_tensor[dst_idx] = px[src_idx] / 255.0f;
            }
        }
    }
}
```

同时需要保存 `lb_scale, pad_x, pad_y` 供后处理反算使用（在 `run_validation` 函数作用域内声明局部变量）。

- [ ] **Step 1:** 修改 network.h 验证预处理代码（line 1152-1169），替换为 letterbox
- [ ] **Step 2:** 在 `run_validation` 函数中声明 `float val_scale; int val_pad_x, val_pad_y;` 并赋值
- [ ] **Step 3:** 编译验证

---

### Task 3: 验证后处理 — letterbox 反算

**Covers:** 验证检测结果坐标反算

**Files:**
- Modify: `include/AI/network/api/network.h:1266-1276`

**当前代码（无反算）：**
```cpp
for (const auto& det : dets) {
    if (det.confidence < 0.25f) continue;
    int px1 = static_cast<int>(det.x1);
    int py1 = static_cast<int>(det.y1);
    int px2 = static_cast<int>(det.x2);
    int py2 = static_cast<int>(det.y2);
    // ... draw
}
```

**替换为（letterbox 反算）：**
```cpp
for (const auto& det : dets) {
    if (det.confidence < 0.25f) continue;
    // letterbox 反算：模型空间 → 原图空间
    int px1 = static_cast<int>((det.x1 - val_pad_x) / val_scale);
    int py1 = static_cast<int>((det.y1 - val_pad_y) / val_scale);
    int px2 = static_cast<int>((det.x2 - val_pad_x) / val_scale);
    int py2 = static_cast<int>((det.y2 - val_pad_y) / val_scale);
    // 裁剪到原图范围
    px1 = std::max(0, std::min(px1, w - 1));
    py1 = std::max(0, std::min(py1, h - 1));
    px2 = std::max(0, std::min(px2, w - 1));
    py2 = std::max(0, std::min(py2, h - 1));
    // ... draw
}
```

- [ ] **Step 1:** 修改 network.h 验证画框代码，加入 letterbox 反算
- [ ] **Step 2:** 编译验证

---

### Task 4: 验证 loss 目标变换 — letterbox 对齐

**Covers:** 验证损失计算的目标坐标变换

**Files:**
- Modify: `include/AI/network/api/network.h:1180-1196`

当前验证 loss 的 targets 变换使用 direct resize 的 scale_x/scale_y，需要改为与 letterbox 一致的变换：

**当前代码：**
```cpp
float sx = 640.0f / static_cast<float>(w);
float sy = 640.0f / static_cast<float>(h);
for (const auto& bx : ii.boxes) {
    float x1 = bx[1] * sx;
    float y1 = bx[2] * sy;
    float bw = bx[3] * sx;
    float bh = bx[4] * sy;
    float cx = x1 + bw / 2.0f;
    float cy = y1 + bh / 2.0f;
    targets.push_back({cls_id, cx, cy, bw, bh});
}
```

**替换为（letterbox 变换）：**
```cpp
for (const auto& bx : ii.boxes) {
    if (bx.size() < 5) continue;
    float cls_id = bx[0];
    // COCO: x, y, w, h（左上角 + 宽高，像素坐标）
    float orig_cx = bx[1] + bx[3] / 2.0f;
    float orig_cy = bx[2] + bx[4] / 2.0f;
    float bbox_w = bx[3];
    float bbox_h = bx[4];
    // letterbox 变换
    float new_cx = (orig_cx * val_scale + val_pad_x) / 640.0f;
    float new_cy = (orig_cy * val_scale + val_pad_y) / 640.0f;
    float new_bw = (bbox_w * val_scale) / 640.0f;
    float new_bh = (bbox_h * val_scale) / 640.0f;
    targets.push_back({cls_id, new_cx, new_cy, new_bw, new_bh});
}
```

- [ ] **Step 1:** 修改 network.h 验证 loss 目标变换
- [ ] **Step 2:** 编译验证

---

### Task 5: 全量编译验证

- [ ] **Step 1:** `cmake --build build --config Release -- /m /nologo`
- [ ] **Step 2:** 确认无新增 error（已有 error 如 `min` 未声明、`stbi_load` 未找到 不算）
- [ ] **Step 3:** 检查所有 YOLOv8 目标编译通过：test_yolov8, test_batch_slice, test_integration 等
