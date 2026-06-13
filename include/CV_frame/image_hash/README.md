# Image Hash 图像哈希识别子模块

基于哈希值的图像识别模块，支持去重/相似图片查找和图片搜索/检索，含素材库持久化和线程池多线程加速。

## 模块结构

```
image_hash/
├── hash_types.h          # 类型定义（hash_value, hash_entry, search_result）
├── hash_utils.h          # 汉明距离、相似度计算工具（header-only）
├── hash_algorithms.h     # 哈希算法声明
├── hash_algorithms.cpp   # 四种哈希算法实现 + compute_all 线程池并行
├── hash_database.h       # 哈希数据库索引声明
├── hash_database.cpp     # 数据库 CRUD + 分块并行搜索 + 二进制持久化
├── hash_library.h        # 素材库管理（JSON 元数据 + 文件夹导入）
├── hash_library.cpp      # 素材库管理实现
└── image_hash.h          # 主入口（统一 include）
```

## 支持的哈希算法

| 算法 | 函数名 | 原理 | 特点 |
|------|--------|------|------|
| 平均哈希 (aHash) | `average_hash()` | 缩放到8x8→灰度→与均值比较→64bit | 最快 |
| 差值哈希 (dHash) | `difference_hash()` | 缩放到8x9→灰度→相邻像素差值→64bit | 抗亮度变化 |
| 感知哈希 (pHash) | `perceptual_hash()` | 缩放到32x32→DCT→取低频8x8→与均值比较 | 精度最高 |
| 颜色直方图哈希 | `color_hist_hash()` | RGB三通道各16bin→量化→64bit | 颜色敏感 |

## 依赖

- OpenCV (core, imgproc, imgcodecs)
- mylib_thread (线程池)
- mylib_file (程序路径获取)
- mylib_message (日志输出)
- nlohmann/json (素材库元数据)

## 快速开始

### 计算哈希

```cpp
#include "CV_frame/image_hash/image_hash.h"

cv::Mat image = cv::imread("photo.jpg");

// 单算法
auto ph = CV::image_hash::perceptual_hash(image);

// 四种算法并行计算
auto all = CV::image_hash::compute_all(image);
```

### 数据库操作

```cpp
CV::image_hash::hash_database db("my_library");

// 添加图片
auto uid = db.add(image);

// 精确查找
auto exact = db.find_exact(ph, CV::image_hash::hash_type::perceptual);

// 相似查找（汉明距离 ≤ 5）
auto similar = db.find_similar(image, 5, CV::image_hash::hash_type::perceptual);

// 综合查找（加权评分 ≥ 0.85）
auto results = db.find_combined(image, 0.85);

// 持久化
db.save();
```

### 素材库管理

```cpp
CV::image_hash::library_info info;
info.name = "default";
info.description = "默认素材库";

CV::image_hash::hash_library lib("default", info);
lib.set_viewport(1920, 1080);

// 添加图片
lib.add_image(image, "category");

// 从文件夹加载
lib.load_from_folder("/path/to/images", true);

// 保存到磁盘
lib.save();
```

## 素材库目录结构

```
res/
└── hash_data/
    └── <素材库名>/
        ├── library_info.json       # 元数据（image_count, categories, viewport）
        ├── entries.dat             # 哈希条目（二进制）
        └── images/                 # 素材图片
```

### library_info.json 格式

```json
{
    "name": "default",
    "description": "默认素材库",
    "version": 1,
    "image_count": 128,
    "categories": ["cat", "dog", "car"],
    "category_count": 3,
    "viewport": {
        "aspect_ratio": "16:9",
        "width": 1920,
        "height": 1080
    },
    "created_at": "2026-06-13T12:00:00",
    "updated_at": "2026-06-13T12:00:00"
}
```

## 多线程加速

| 操作 | 并行策略 |
|------|----------|
| `compute_all()` | 4种算法同时计算（线程池4任务） |
| `find_similar()` | 条目分块扫描（每块1024条） |
| `find_combined()` | 条目分块扫描 |
| `add_batch()` | 批量哈希计算 |

## 使用场景

1. **图片去重**：精确匹配相同图片
2. **相似搜索**：查找视觉相似的图片
3. **图片检索**：基于内容的图片搜索
4. **素材库管理**：分类管理、元数据记录、文件夹批量导入
