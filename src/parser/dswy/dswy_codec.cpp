/// @file dswy_codec.cpp
/// @brief DSWY_data_json 读写器实现
///
/// 读写基于 parser::json::json_value 与 file::read_text/write_text。
/// 读入识别 protocol，未知字段收集到各结构体的 extra 中原样透传。

#include "parser/dswy/dswy_codec.h"
#include "parser/dswy/dswy_validator.h"

#include <set>
#include <string>
#include <utility>

#include "file/file.hpp"
#include "parser/json/json_value.h"

namespace parser::dswy {
namespace {

using json = ::parser::json::json_value;

bool has_key(const json& obj, const std::string& key) {
    if (!obj.is_object()) {
        return false;
    }
    const auto& map = obj.as_object();
    return map.find(key) != map.end();
}

std::string get_string(const json& obj, const std::string& key,
                       const std::string& fallback = "") {
    if (!obj.is_object()) {
        return fallback;
    }
    const auto& map = obj.as_object();
    auto it = map.find(key);
    if (it == map.end() || !it->second.is_string()) {
        return fallback;
    }
    return it->second.as_string();
}

double get_number(const json& obj, const std::string& key, double fallback = 0.0) {
    if (!obj.is_object()) {
        return fallback;
    }
    const auto& map = obj.as_object();
    auto it = map.find(key);
    if (it == map.end() || !it->second.is_number()) {
        return fallback;
    }
    return it->second.as_number();
}

int get_int(const json& obj, const std::string& key, int fallback = 0) {
    return static_cast<int>(get_number(obj, key, static_cast<double>(fallback)));
}

bool get_bool(const json& obj, const std::string& key, bool fallback = false) {
    if (!obj.is_object()) {
        return fallback;
    }
    const auto& map = obj.as_object();
    auto it = map.find(key);
    if (it == map.end() || !it->second.is_boolean()) {
        return fallback;
    }
    return it->second.as_bool();
}

std::vector<std::string> get_string_array(const json& obj, const std::string& key) {
    std::vector<std::string> result;
    if (!obj.is_object()) {
        return result;
    }
    const auto& map = obj.as_object();
    auto it = map.find(key);
    if (it == map.end() || !it->second.is_array()) {
        return result;
    }
    for (const auto& item : it->second.as_array()) {
        if (item.is_string()) {
            result.push_back(item.as_string());
        }
    }
    return result;
}

std::vector<double> get_number_array(const json& arr) {
    std::vector<double> result;
    if (!arr.is_array()) {
        return result;
    }
    for (const auto& item : arr.as_array()) {
        if (item.is_number()) {
            result.push_back(item.as_number());
        }
    }
    return result;
}

json collect_extra(const json& obj, const std::set<std::string>& known) {
    json extra = json(json::object_type{});
    if (!obj.is_object()) {
        return extra;
    }
    json::object_type out;
    for (const auto& pair : obj.as_object()) {
        if (known.find(pair.first) == known.end()) {
            out[pair.first] = pair.second;
        }
    }
    return json(std::move(out));
}

json make_array(const std::vector<json>& values) {
    json::array_type arr;
    arr.reserve(values.size());
    for (const auto& v : values) {
        arr.push_back(v);
    }
    return json(std::move(arr));
}

json numbers_to_json(const std::vector<double>& values) {
    json::array_type arr;
    for (double v : values) {
        arr.push_back(json(v));
    }
    return json(std::move(arr));
}

json ints_to_json(const std::vector<int>& values) {
    json::array_type arr;
    for (int v : values) {
        arr.push_back(json(v));
    }
    return json(std::move(arr));
}

segmentation parse_segmentation(const json& value) {
    segmentation seg;
    if (value.is_array()) {
        seg.kind = segmentation_kind::polygon;
        for (const auto& poly : value.as_array()) {
            seg.polygons.push_back(get_number_array(poly));
        }
        return seg;
    }
    if (value.is_object()) {
        seg.kind = segmentation_kind::rle;
        seg.rle_size = [&]() {
            std::vector<int> out;
            const auto& map = value.as_object();
            auto size_it = map.find("size");
            if (size_it != map.end() && size_it->second.is_array()) {
                for (const auto& v : size_it->second.as_array()) {
                    if (v.is_number()) {
                        out.push_back(v.as_int());
                    }
                }
            }
            return out;
        }();
        const auto& map = value.as_object();
        auto it = map.find("counts");
        if (it != map.end() && it->second.is_string()) {
            seg.rle_counts_is_string = true;
            seg.rle_counts_string = it->second.as_string();
        } else if (it != map.end() && it->second.is_array()) {
            seg.rle_counts_is_string = false;
            for (const auto& v : it->second.as_array()) {
                if (v.is_number()) {
                    seg.rle_counts_array.push_back(v.as_int());
                }
            }
        }
        return seg;
    }
    return seg;
}

json segmentation_to_json(const segmentation& seg) {
    if (seg.kind == segmentation_kind::polygon) {
        std::vector<json> polys;
        for (const auto& poly : seg.polygons) {
            polys.push_back(numbers_to_json(poly));
        }
        return make_array(polys);
    }
    if (seg.kind == segmentation_kind::rle) {
        json obj(json::object_type{});
        obj["size"] = ints_to_json(seg.rle_size);
        if (seg.rle_counts_is_string) {
            obj["counts"] = json(seg.rle_counts_string);
        } else {
            obj["counts"] = ints_to_json(seg.rle_counts_array);
        }
        return obj;
    }
    return json();
}

const std::set<std::string> kInfoKeys = {
    "protocol", "protocol_version", "description", "task", "date_created"
};
const std::set<std::string> kCategoryKeys = {
    "id", "name", "supercategory", "keypoints", "skeleton", "protected"
};
const std::set<std::string> kVideoKeys = {
    "id", "file_name", "width", "height", "fps", "frame_count", "split"
};
const std::set<std::string> kImageKeys = {
    "id", "file_name", "width", "height", "split", "video_id", "frame_index"
};
const std::set<std::string> kAnnotationKeys = {
    "id", "image_id", "category_id", "bbox", "area", "iscrowd",
    "segmentation", "keypoints", "num_keypoints", "protect"
};
const std::set<std::string> kKeypointTypeKeys = {"id", "name"};
const std::set<std::string> kGenericKeypointKeys = {
    "id", "image_id", "annotation_id", "type_id", "instance_id", "x", "y", "v"
};
const std::set<std::string> kTopKeys = {
    "info", "categories", "images", "annotations",
    "videos", "keypoint_types", "generic_keypoints"
};

info parse_info(const json& value) {
    info result;
    result.protocol = get_string(value, "protocol");
    result.protocol_version = get_string(value, "protocol_version");
    result.has_protocol = has_key(value, "protocol");
    result.description = get_string(value, "description");
    result.task = get_string(value, "task");
    result.date_created = get_string(value, "date_created");
    result.extra = collect_extra(value, kInfoKeys);
    return result;
}

category parse_category(const json& value) {
    category result;
    result.id = get_int(value, "id");
    result.name = get_string(value, "name");
    result.supercategory = get_string(value, "supercategory");
    result.keypoints = get_string_array(value, "keypoints");
    result.has_skeleton = has_key(value, "skeleton");
    if (result.has_skeleton && value.as_object().at("skeleton").is_array()) {
        for (const auto& link : value.as_object().at("skeleton").as_array()) {
            std::vector<int> pair;
            if (link.is_array()) {
                for (const auto& idx : link.as_array()) {
                    if (idx.is_number()) {
                        pair.push_back(idx.as_int());
                    }
                }
            }
            result.skeleton.push_back(std::move(pair));
        }
    }
    result.protected_flag = get_bool(value, "protected", false);
    result.extra = collect_extra(value, kCategoryKeys);
    return result;
}

video parse_video(const json& value) {
    video result;
    result.id = get_int(value, "id");
    result.file_name = get_string(value, "file_name");
    result.width = get_int(value, "width");
    result.height = get_int(value, "height");
    result.fps = get_number(value, "fps");
    result.frame_count = get_int(value, "frame_count");
    result.split = get_string(value, "split");
    result.extra = collect_extra(value, kVideoKeys);
    return result;
}

image parse_image(const json& value) {
    image result;
    result.id = get_int(value, "id");
    result.file_name = get_string(value, "file_name");
    result.width = get_int(value, "width");
    result.height = get_int(value, "height");
    result.split = get_string(value, "split");
    result.has_video_id = has_key(value, "video_id");
    result.video_id = get_int(value, "video_id");
    result.has_frame_index = has_key(value, "frame_index");
    result.frame_index = get_int(value, "frame_index");
    result.extra = collect_extra(value, kImageKeys);
    return result;
}

annotation parse_annotation(const json& value) {
    annotation result;
    result.id = get_int(value, "id");
    result.image_id = get_int(value, "image_id");
    result.category_id = get_int(value, "category_id");
    if (has_key(value, "bbox")) {
        result.bbox = get_number_array(value.as_object().at("bbox"));
    }
    result.area = get_number(value, "area");
    result.iscrowd = get_int(value, "iscrowd");
    if (has_key(value, "segmentation")) {
        result.segment = parse_segmentation(value.as_object().at("segmentation"));
    }
    if (has_key(value, "keypoints")) {
        result.keypoints = get_number_array(value.as_object().at("keypoints"));
    }
    result.has_num_keypoints = has_key(value, "num_keypoints");
    result.num_keypoints = get_int(value, "num_keypoints");
    result.has_protect = has_key(value, "protect");
    result.protect = get_bool(value, "protect", false);
    result.extra = collect_extra(value, kAnnotationKeys);
    return result;
}

keypoint_type parse_keypoint_type(const json& value) {
    keypoint_type result;
    result.id = get_int(value, "id");
    result.name = get_string(value, "name");
    result.extra = collect_extra(value, kKeypointTypeKeys);
    return result;
}

generic_keypoint parse_generic_keypoint(const json& value) {
    generic_keypoint result;
    result.id = get_int(value, "id");
    result.image_id = get_int(value, "image_id");
    result.has_annotation_id = has_key(value, "annotation_id");
    result.annotation_id = get_int(value, "annotation_id");
    result.type_id = get_int(value, "type_id");
    result.has_instance_id = has_key(value, "instance_id");
    result.instance_id = get_int(value, "instance_id");
    result.x = get_number(value, "x");
    result.y = get_number(value, "y");
    result.v = static_cast<visibility>(get_int(value, "v", 0));
    result.extra = collect_extra(value, kGenericKeypointKeys);
    return result;
}

template<typename T, typename ParseFn>
std::vector<T> parse_array_of(const json& root, const std::string& key, ParseFn fn) {
    std::vector<T> result;
    const json& arr = root.as_object().at(key);
    if (!arr.is_array()) {
        return result;
    }
    for (const auto& item : arr.as_array()) {
        if (item.is_object()) {
            result.push_back(fn(item));
        }
    }
    return result;
}

json info_to_json(const info& value, bool write_protocol) {
    json obj = value.extra;
    if (write_protocol) {
        obj["protocol"] = json(std::string(kProtocolName));
        obj["protocol_version"] = json(std::string(kProtocolVersion));
    }
    if (!value.description.empty()) {
        obj["description"] = json(value.description);
    }
    if (!value.task.empty()) {
        obj["task"] = json(value.task);
    }
    if (!value.date_created.empty()) {
        obj["date_created"] = json(value.date_created);
    }
    return obj;
}

json category_to_json(const category& value) {
    json obj = value.extra;
    obj["id"] = json(value.id);
    obj["name"] = json(value.name);
    if (!value.supercategory.empty()) {
        obj["supercategory"] = json(value.supercategory);
    }
    if (!value.keypoints.empty()) {
        std::vector<json> kps;
        for (const auto& name : value.keypoints) {
            kps.push_back(json(name));
        }
        obj["keypoints"] = make_array(kps);
    }
    if (value.has_skeleton) {
        std::vector<json> links;
        for (const auto& pair : value.skeleton) {
            links.push_back(ints_to_json(pair));
        }
        obj["skeleton"] = make_array(links);
    }
    if (value.protected_flag) {
        obj["protected"] = json(true);
    }
    return obj;
}

json video_to_json(const video& value) {
    json obj = value.extra;
    obj["id"] = json(value.id);
    obj["file_name"] = json(value.file_name);
    obj["width"] = json(value.width);
    obj["height"] = json(value.height);
    obj["fps"] = json(value.fps);
    obj["frame_count"] = json(value.frame_count);
    if (!value.split.empty()) {
        obj["split"] = json(value.split);
    }
    return obj;
}

json image_to_json(const image& value) {
    json obj = value.extra;
    obj["id"] = json(value.id);
    obj["file_name"] = json(value.file_name);
    obj["width"] = json(value.width);
    obj["height"] = json(value.height);
    if (!value.split.empty()) {
        obj["split"] = json(value.split);
    }
    if (value.has_video_id) {
        obj["video_id"] = json(value.video_id);
    }
    if (value.has_frame_index) {
        obj["frame_index"] = json(value.frame_index);
    }
    return obj;
}

json annotation_to_json(const annotation& value) {
    json obj = value.extra;
    obj["id"] = json(value.id);
    obj["image_id"] = json(value.image_id);
    obj["category_id"] = json(value.category_id);
    obj["bbox"] = numbers_to_json(value.bbox);
    obj["area"] = json(value.area);
    obj["iscrowd"] = json(value.iscrowd);
    if (value.segment.kind != segmentation_kind::none) {
        obj["segmentation"] = segmentation_to_json(value.segment);
    }
    if (!value.keypoints.empty()) {
        obj["keypoints"] = numbers_to_json(value.keypoints);
    }
    if (value.has_num_keypoints) {
        obj["num_keypoints"] = json(value.num_keypoints);
    }
    if (value.has_protect) {
        obj["protect"] = json(value.protect);
    }
    return obj;
}

json keypoint_type_to_json(const keypoint_type& value) {
    json obj = value.extra;
    obj["id"] = json(value.id);
    obj["name"] = json(value.name);
    return obj;
}

json generic_keypoint_to_json(const generic_keypoint& value) {
    json obj = value.extra;
    obj["id"] = json(value.id);
    obj["image_id"] = json(value.image_id);
    if (value.has_annotation_id) {
        obj["annotation_id"] = json(value.annotation_id);
    }
    obj["type_id"] = json(value.type_id);
    if (value.has_instance_id) {
        obj["instance_id"] = json(value.instance_id);
    }
    obj["x"] = json(value.x);
    obj["y"] = json(value.y);
    obj["v"] = json(static_cast<int>(value.v));
    return obj;
}

template<typename T, typename SerializeFn>
json serialize_array(const std::vector<T>& values, SerializeFn fn) {
    std::vector<json> items;
    items.reserve(values.size());
    for (const auto& value : values) {
        items.push_back(fn(value));
    }
    return make_array(items);
}

} // namespace

void mark_dswy(dataset& data) {
    data.info_data.has_protocol = true;
    data.info_data.protocol = kProtocolName;
    data.info_data.protocol_version = kProtocolVersion;
    data.is_legacy = false;
}

dswy_result<dataset> load_string(std::string_view text, read_mode mode) {
    json root;
    try {
        root = json::parse(text);
    } catch (const std::exception& e) {
        return dswy_result<dataset>::failure(dswy_error::parse_error, e.what());
    }
    if (!root.is_object()) {
        return dswy_result<dataset>::failure(dswy_error::parse_error,
                                             "顶层必须是 JSON 对象");
    }

    const bool has_info = has_key(root, "info");
    const json& info_value = has_info ? root.as_object().at("info") : json();
    const bool has_protocol = info_value.is_object() &&
                              has_key(info_value, "protocol");
    dataset data;
    data.extra = collect_extra(root, kTopKeys);

    const std::string protocol = get_string(info_value, "protocol");
    const std::string version = get_string(info_value, "protocol_version");
    if (mode == read_mode::legacy) {
        data.is_legacy = true;
    } else if (mode == read_mode::dswy) {
        if (protocol != kProtocolName || !is_supported_version(version)) {
            return dswy_result<dataset>::failure(
                dswy_error::invalid_protocol, "强制 DSWY 读入但协议标识或版本不合法");
        }
        data.is_legacy = false;
    } else if (has_protocol) {
        if (protocol != kProtocolName || !is_supported_version(version)) {
            return dswy_result<dataset>::failure(
                dswy_error::invalid_protocol, "协议标识或版本不合法：" + protocol + "/" + version);
        }
        data.is_legacy = false;
    } else {
        data.is_legacy = true;
    }

    data.has_info = has_info && info_value.is_object();
    data.info_data = parse_info(info_value);
    data.info_data.has_protocol = has_protocol && !data.is_legacy;

    if (has_key(root, "categories")) {
        data.has_categories = true;
        if (root.as_object().at("categories").is_array()) {
            data.categories = parse_array_of<category>(root, "categories", parse_category);
        }
    }
    if (has_key(root, "images")) {
        data.has_images = true;
        if (root.as_object().at("images").is_array()) {
            data.images = parse_array_of<image>(root, "images", parse_image);
        }
    }
    if (has_key(root, "annotations")) {
        data.has_annotations = true;
        if (root.as_object().at("annotations").is_array()) {
            data.annotations = parse_array_of<annotation>(root, "annotations", parse_annotation);
        }
    }
    if (has_key(root, "videos")) {
        data.has_videos = true;
        if (root.as_object().at("videos").is_array()) {
            data.videos = parse_array_of<video>(root, "videos", parse_video);
        }
    }
    if (has_key(root, "keypoint_types")) {
        data.has_keypoint_types = true;
        if (root.as_object().at("keypoint_types").is_array()) {
            data.keypoint_types = parse_array_of<keypoint_type>(
                root, "keypoint_types", parse_keypoint_type);
        }
    }
    if (has_key(root, "generic_keypoints")) {
        data.has_generic_keypoints = true;
        if (root.as_object().at("generic_keypoints").is_array()) {
            data.generic_keypoints = parse_array_of<generic_keypoint>(
                root, "generic_keypoints", parse_generic_keypoint);
        }
    }
    return dswy_result<dataset>::success(std::move(data));
}

dswy_result<dataset> load_file(const std::filesystem::path& path, read_mode mode) {
    auto text = file::read_text(path);
    if (!text.ok()) {
        return dswy_result<dataset>::failure(dswy_error::io_error, text.error_string());
    }
    auto result = load_string(text.value(), mode);
    if (result.ok()) {
        result.value().source_path = path.string();
    }
    return result;
}

std::string to_string(const dataset& data) {
    json root = data.extra;
    const bool write_protocol = !data.is_legacy && data.info_data.has_protocol;
    root["info"] = info_to_json(data.info_data, write_protocol);
    root["categories"] = serialize_array(data.categories, category_to_json);
    root["images"] = serialize_array(data.images, image_to_json);
    root["annotations"] = serialize_array(data.annotations, annotation_to_json);
    if (data.has_videos) {
        root["videos"] = serialize_array(data.videos, video_to_json);
    }
    if (data.has_keypoint_types) {
        root["keypoint_types"] = serialize_array(data.keypoint_types, keypoint_type_to_json);
    }
    if (data.has_generic_keypoints) {
        root["generic_keypoints"] = serialize_array(
            data.generic_keypoints, generic_keypoint_to_json);
    }
    return root.serialize();
}

dswy_result<void> save_file(const std::filesystem::path& path, const dataset& data) {
    file::write_options opts;
    opts.create_parents = true;
    auto result = file::write_text(path, to_string(data), opts);
    if (!result.ok()) {
        return dswy_result<void>::failure(dswy_error::io_error, result.error_string());
    }
    return dswy_result<void>::success();
}

} // namespace parser::dswy
