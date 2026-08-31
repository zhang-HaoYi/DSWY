// dataset_registry.cpp - 数据集注册表实现
// 基于 runtime::registry::TypeRegistry 实现数据集的插件化注册和创建
//
// 内置自注册：
// - "ndjson"：经 ndjson_converter::load_or_convert 转换后创建 DetectDataset
// - "coco"：直接从 COCO JSON 创建 DetectDataset
//
// fallback 逻辑：主类型失败（返回 nullptr 或 size()==0）时，依次尝试 fallback 列表

#include "AI/neural_network/registry/dataset_registry.h"
#include "AI/neural_network/data/detect_dataset.h"
#include "AI/neural_network/data/ndjson_converter.h"
#include "runtime/registry/type_registry.hpp"
#include "message/print.hpp"

#include <filesystem>

namespace AI::neural_network::registry {

// ──────────────────────────────────────────────
// TypeRegistry 单例
// ──────────────────────────────────────────────
::runtime::registry::TypeRegistry& DatasetRegistry::get_registry() {
    static ::runtime::registry::TypeRegistry registry;
    return registry;
}

// ──────────────────────────────────────────────
// 注册数据集工厂
// ──────────────────────────────────────────────
mylib::result<void> DatasetRegistry::register_dataset(const std::string& type,
                                                      DatasetFactory factory) {
    // 将 DatasetFactory（接收 config）包装为 TypeRegistry 需要的无参工厂
    // 存储方式：将 DatasetFactory 作为 shared_ptr<void> 存入 TypeRegistry
    auto wrapped_factory = [factory = std::move(factory)]() -> std::shared_ptr<void> {
        auto factory_ptr = std::make_shared<DatasetFactory>(std::move(factory));
        return std::static_pointer_cast<void>(factory_ptr);
    };

    return get_registry().register_creator(type, wrapped_factory);
}

// ──────────────────────────────────────────────
// 创建数据集（带 fallback 回退链）
// ──────────────────────────────────────────────
mylib::result<std::shared_ptr<data::Dataset>> DatasetRegistry::create(
        const data::DatasetConfig& config) {
    auto& reg = get_registry();

    // 收集要尝试的类型列表：[type] + fallback（去重）
    std::vector<std::string> types_to_try;
    if (!config.type.empty()) {
        types_to_try.push_back(config.type);
    }
    for (const auto& fb : config.fallback) {
        if (fb != config.type) {
            types_to_try.push_back(fb);
        }
    }

    if (types_to_try.empty()) {
        return mylib::result<std::shared_ptr<data::Dataset>>::failure(
            mylib::error_code::invalid_argument,
            "DatasetRegistry::create: 数据集类型为空，未指定 type 且无 fallback");
    }

    std::string last_error;
    for (const auto& type : types_to_try) {
        // 从 TypeRegistry 获取存储的 DatasetFactory
        auto factory_result = reg.create(type);
        if (!factory_result.ok()) {
            last_error = "数据集类型未注册: \"" + type + "\"";
            continue;
        }

        // 还原 DatasetFactory 并用 config 创建 Dataset
        auto factory_ptr = std::static_pointer_cast<DatasetFactory>(factory_result.value());
        auto ds = (*factory_ptr)(config);

        // 检查创建结果：nullptr 或 size()==0 均视为失败
        if (!ds) {
            last_error = "数据集工厂返回 nullptr: \"" + type + "\"";
            continue;
        }
        if (ds->size() == 0) {
            last_error = "数据集为空 (size=0): \"" + type + "\"";
            continue;
        }

        // 成功
        print(MES::_inf, "DatasetRegistry: 类型 \"{}\" 创建数据集成功，样本数: {}",
              type, ds->size());
        return mylib::result<std::shared_ptr<data::Dataset>>::success(std::move(ds));
    }

    return mylib::result<std::shared_ptr<data::Dataset>>::failure(
        mylib::error_code::not_found,
        "DatasetRegistry::create: 所有类型均失败。" + last_error);
}

// ──────────────────────────────────────────────
// 查询
// ──────────────────────────────────────────────
std::vector<std::string> DatasetRegistry::registered_types() {
    return get_registry().names();
}

bool DatasetRegistry::is_registered(const std::string& type) {
    return get_registry().has(type);
}

// ==============================================================================
// 内置数据集静态自注册
// ==============================================================================
namespace {

// "ndjson" 工厂：经 ndjson_converter 转换后创建 DetectDataset
std::shared_ptr<data::Dataset> create_ndjson_dataset(
        const data::DatasetConfig& config) {
    // 1. 调用 ndjson_converter::load_or_convert 获取 COCO JSON 路径
    auto coco_result = data::ndjson_converter::load_or_convert(
        std::filesystem::path(config.path), config.download_images);
    if (!coco_result.ok()) {
        print(MES::_war, "DatasetRegistry[ndjson]: ndjson_converter 失败: {}",
              coco_result.error_string());
        return nullptr;
    }

    // 2. 确定 images_dir：为空时从数据集名自动推导
    std::filesystem::path images_dir;
    if (!config.images_dir.empty()) {
        images_dir = std::filesystem::path(config.images_dir);
    } else {
        // 对齐旧分支：从 COCO 路径推导 images 目录
        // coco_path = <dataset_root>/annotations/instances.json
        // images_dir = <dataset_root>/images
        images_dir = coco_result.value().parent_path().parent_path() / "images";
    }

    // 3. 用 COCO 路径创建 DetectDataset
    try {
        auto ds = std::make_shared<data::DetectDataset>(
            coco_result.value(),
            images_dir,
            static_cast<size_t>(config.img_size),
            static_cast<size_t>(config.cache_size));
        return ds;
    } catch (const std::exception& e) {
        print(MES::_war, "DatasetRegistry[ndjson]: DetectDataset 构造异常: {}", e.what());
        return nullptr;
    }
}

// "coco" 工厂：直接从 COCO JSON 创建 DetectDataset
std::shared_ptr<data::Dataset> create_coco_dataset(
        const data::DatasetConfig& config) {
    try {
        auto ds = std::make_shared<data::DetectDataset>(
            std::filesystem::path(config.path),
            std::filesystem::path(config.images_dir),
            static_cast<size_t>(config.img_size),
            static_cast<size_t>(config.cache_size));
        return ds;
    } catch (const std::exception& e) {
        print(MES::_war, "DatasetRegistry[coco]: DetectDataset 构造异常: {}", e.what());
        return nullptr;
    }
}

// 静态注册器：确保内置数据集类型在程序启动时注册
struct DatasetRegistrar {
    DatasetRegistrar() {
        // "ndjson" -> ndjson_converter + DetectDataset
        DatasetRegistry::register_dataset("ndjson", create_ndjson_dataset);

        // "coco" -> 直接 DetectDataset
        DatasetRegistry::register_dataset("coco", create_coco_dataset);
    }
};

static DatasetRegistrar dataset_registrar;  // NOLINT

} // anonymous namespace

} // namespace AI::neural_network::registry
