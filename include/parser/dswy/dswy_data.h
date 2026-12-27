#pragma once

/// @file dswy_data.h
/// @brief DSWY_data_json 协议的数据结构定义
///
/// 对应协议规范 §5 各表：info、categories、images、annotations、videos、
/// keypoint_types、generic_keypoints，以及 segmentation 的 polygon 与 RLE 双形态。
/// 所有结构体仅承载数据，不含解析逻辑；未知字段由读写器以 json_value 原样透传。

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏与 DSWY_API 导出宏）
// ==============================================================================

#include "../../config.hpp"
#include <cstdint>
#include <string>
#include <vector>

#include "parser/json/json_value.h"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名，正文不使用）
// ==============================================================================

#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================

namespace parser::dswy {

/// 协议标识常量，恒为 DSWY_data_json
inline constexpr const char* kProtocolName = "DSWY_data_json";

/// 当前可识别的协议版本
inline constexpr const char* kProtocolVersion = "1.0";

/// 可见性枚举：与官方 COCO 可见性一致（R1）
enum class visibility : int {
    absent = 0,    ///< 不存在，此时坐标必须为 0
    occluded = 1,  ///< 标注存在但被遮挡
    visible = 2    ///< 标注存在且准确
};

/// segmentation 形态：polygon 与 RLE
enum class segmentation_kind {
    none,     ///< 无分割
    polygon,  ///< 多边形数组形态
    rle       ///< RLE 对象形态
};

/// 分割描述符（§5.8）：两种 COCO 原生表示二选一
struct DSWY_API segmentation {
    segmentation_kind kind = segmentation_kind::none;

    /// polygon 形态：每个多边形为扁平的 x1,y1,x2,y2,... 数值序列
    std::vector<std::vector<double>> polygons;

    /// RLE 形态：图像尺寸 h,w
    std::vector<int> rle_size;

    /// RLE 形态：压缩串（非空时）或未压缩计数数组
    std::string rle_counts_string;
    std::vector<int> rle_counts_array;
    bool rle_counts_is_string = true;

    /// 构造 polygon 形态
    static segmentation make_polygon(std::vector<std::vector<double>> polys);
    /// 构造 RLE 压缩串形态
    static segmentation make_rle_string(std::vector<int> size, std::string counts);
    /// 构造 RLE 未压缩计数形态
    static segmentation make_rle_array(std::vector<int> size, std::vector<int> counts);
};

/// info 表（§5.1）：协议标识与数据集元数据
struct DSWY_API info {
    std::string protocol;
    std::string protocol_version;
    std::string description;
    std::string task;
    std::string date_created;

    /// 是否存在 protocol 字段（用于区分 legacy 与 DSWY）
    bool has_protocol = false;

    /// 未知字段原样透传
    json::json_value extra = json::json_value(json::json_value::object_type{});
};

/// categories 表条目（§5.2）：框类别
struct DSWY_API category {
    int id = 0;
    std::string name;
    std::string supercategory;
    std::vector<std::string> keypoints;
    std::vector<std::vector<int>> skeleton;
    bool has_skeleton = false;
    bool protected_flag = false;
    json::json_value extra = json::json_value(json::json_value::object_type{});
};

/// videos 表条目（§5.3）：视频元数据
struct DSWY_API video {
    int id = 0;
    std::string file_name;
    int width = 0;
    int height = 0;
    double fps = 0.0;
    int frame_count = 0;
    std::string split;
    json::json_value extra = json::json_value(json::json_value::object_type{});
};

/// images 表条目（§5.4）：图片与视频帧（帧即图片）
struct DSWY_API image {
    int id = 0;
    std::string file_name;
    int width = 0;
    int height = 0;
    std::string split;
    int video_id = 0;
    int frame_index = 0;
    bool has_video_id = false;
    bool has_frame_index = false;
    json::json_value extra = json::json_value(json::json_value::object_type{});
};

/// annotations 表条目（§5.5）：标注
struct DSWY_API annotation {
    int id = 0;
    int image_id = 0;
    int category_id = 0;
    std::vector<double> bbox;
    double area = 0.0;
    int iscrowd = 0;
    segmentation segment;
    std::vector<double> keypoints;
    int num_keypoints = 0;
    bool has_num_keypoints = false;
    bool protect = false;
    bool has_protect = false;
    json::json_value extra = json::json_value(json::json_value::object_type{});
};

/// keypoint_types 表条目（§5.6）：通识关键点类型登记
struct DSWY_API keypoint_type {
    int id = 0;
    std::string name;
    json::json_value extra = json::json_value(json::json_value::object_type{});
};

/// generic_keypoints 表条目（§5.7）：通识关键点表（两级挂载统一存放）
struct DSWY_API generic_keypoint {
    int id = 0;
    int image_id = 0;
    int annotation_id = 0;
    bool has_annotation_id = false;
    int type_id = 0;
    int instance_id = 0;
    bool has_instance_id = false;
    double x = 0.0;
    double y = 0.0;
    visibility v = visibility::absent;
    json::json_value extra = json::json_value(json::json_value::object_type{});
};

/// 顶层数据集（§4.2）
struct DSWY_API dataset {
    info info_data;
    std::vector<category> categories;
    std::vector<image> images;
    std::vector<annotation> annotations;
    std::vector<video> videos;
    std::vector<keypoint_type> keypoint_types;
    std::vector<generic_keypoint> generic_keypoints;

    /// 各可选表是否显式存在（缺省与空数组在写出时区分）
    bool has_videos = false;
    bool has_keypoint_types = false;
    bool has_generic_keypoints = false;

    /// 顶层未知字段原样透传
    json::json_value extra = json::json_value(json::json_value::object_type{});

    /// 顶层必有表是否实际出现（V1 校验用）
    bool has_info = false;
    bool has_categories = false;
    bool has_images = false;
    bool has_annotations = false;

    /// 是否为 legacy 文件（读入时无 info.protocol）
    bool is_legacy = false;

    /// 源文件名，仅供诊断使用，不参与序列化
    std::string source_path;
};

/// 推导 annotation 的有效保护标记（§6.2）：框级覆盖类别级
DSWY_API bool effective_protect(const annotation& ann, const dataset& data);

/// 读取文件的模式描述
enum class read_mode {
    auto_detect,  ///< 有 protocol 走 DSWY，无 protocol 走 legacy
    legacy,       ///< 强制按 legacy 读取（不翻转 v）
    dswy          ///< 强制按 DSWY 读取
};

} // namespace parser::dswy
