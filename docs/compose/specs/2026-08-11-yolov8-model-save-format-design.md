# YOLOv8 模型保存格式路由设计

## [S1] 问题

当前 `test_yolov8` 调用链中的模型保存逻辑存在以下问题：
1. `yolov8_network::save` 只保存简单的JSON元数据，没有保存实际的权重参数
2. 保存格式固定为 `.json`，不支持PyTorch的 `.pt` 格式
3. 无法让用户选择保存格式
4. 缺少核心模块保存模式路由机制

## [S2] 解决方案概述

实现完整的模型保存逻辑，包括：
1. 在 `full_training_config` 中添加保存格式配置
2. 修改 `yolov8_network::save` 支持 `.pt` 格式保存
3. 修改 `train_loop` 支持多种格式同时保存
4. 实现核心模块保存模式路由

## [S3] 配置结构扩展

在 `full_training_config` 中添加以下字段：

```cpp
// === 模型保存 ===
enum class save_format {
    AUTO,       // 自动检测（根据网络类型）
    JSON,       // JSON格式
    BINARY,     // 二进制格式
    ONNX,       // ONNX格式
    PYTORCH,    // PyTorch .pt格式
    ALL         // 所有支持的格式
};

save_format model_format = save_format::AUTO;           // 默认保存格式
std::vector<save_format> save_formats;                  // 额外保存格式列表
```

## [S4] 自动路由逻辑

核心模块保存模式路由规则：
1. 检测网络类型：通过 `net_ref.get_impl<yolov8_network>()` 判断
2. 如果是YOLOv8网络：
   - 默认格式：`save_format::PYTORCH`（.pt）
   - 自动保存：权重参数 + 元数据
3. 如果是其他网络（如MLP）：
   - 默认格式：`save_format::JSON`（.json）
   - 保持当前行为

## [S5] 文件命名规则

保存文件名格式：`{model_name}_{suffix}.{ext}`

示例：
- `yolov8_cpu_best.pt`（YOLOv8最佳模型）
- `yolov8_cpu_final.pt`（YOLOv8最终模型）
- `mlp_best.json`（MLP最佳模型）

## [S6] yolov8_network::save 实现

修改 `yolov8_network::save` 以支持 `.pt` 格式：

```cpp
inline AI::network::result<void> yolov8_network::save(const std::string& path) {
    // 检测文件扩展名
    auto ext = std::filesystem::path(path).extension().string();
    
    if (ext == ".pt") {
        return save_pytorch(path);
    } else {
        return save_json(path);  // 保持当前JSON保存
    }
}

// 新增：PyTorch格式保存
AI::network::result<void> yolov8_network::save_pytorch(const std::string& path) {
    // 1. 收集所有层的权重参数
    std::vector<float> all_params = get_parameters();
    
    // 2. 构建元数据JSON
    nlohmann::json metadata;
    metadata["type"] = "yolov8";
    metadata["num_classes"] = num_classes_;
    metadata["input_height"] = input_height_;
    metadata["input_width"] = input_width_;
    metadata["num_layers"] = layers_.size();
    metadata["parameter_count"] = all_params.size();
    
    // 3. 写入.pt文件（二进制格式）
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs.is_open()) {
        return failure(network_error::file_write_error, "无法打开文件: " + path);
    }
    
    // 写入魔数
    const char magic[] = "YOLOV8PT";
    ofs.write(magic, 8);
    
    // 写入元数据长度
    std::string meta_str = metadata.dump();
    uint64_t meta_len = meta_str.size();
    ofs.write(reinterpret_cast<const char*>(&meta_len), sizeof(meta_len));
    
    // 写入元数据
    ofs.write(meta_str.c_str(), meta_len);
    
    // 写入参数数据
    uint64_t param_count = all_params.size();
    ofs.write(reinterpret_cast<const char*>(&param_count), sizeof(param_count));
    ofs.write(reinterpret_cast<const char*>(all_params.data()), 
              all_params.size() * sizeof(float));
    
    ofs.close();
    return success();
}
```

## [S7] train_loop 修改

修改 `train_loop` 以支持多种格式同时保存：

```cpp
// 确定默认保存格式
save_format default_format = save_format::JSON;
if (net_ref.get_impl<AI::network::compatible::yolov8::yolov8_network>()) {
    default_format = save_format::PYTORCH;
}

// 构建保存格式列表
std::vector<save_format> formats_to_save = {default_format};
formats_to_save.insert(formats_to_save.end(), 
                       cfg.save_formats.begin(), cfg.save_formats.end());

// 保存最佳模型
for (auto fmt : formats_to_save) {
    std::string ext = get_format_extension(fmt);
    auto save_path = model_dir / (cfg.model_name + "_best" + ext);
    auto save_res = net_ref.save(save_path.string());
    if (save_res.ok()) {
        print(MES::_log, "  [模型] 最佳模型已保存: {}", save_path.string());
    }
}

// 保存最终模型
for (auto fmt : formats_to_save) {
    std::string ext = get_format_extension(fmt);
    auto save_path = model_dir / (cfg.model_name + "_final" + ext);
    auto save_res = net_ref.save(save_path.string());
    if (save_res.ok()) {
        print(MES::_inf, "  [模型] 最终模型已保存: {}", save_path.string());
    }
}
```

## [S8] 测试验证

1. 单元测试：验证 `.pt` 格式保存和加载
2. 集成测试：验证 `train_loop` 多格式保存
3. 回归测试：确保现有JSON保存功能不受影响

## [S9] 向后兼容

1. 默认行为不变：未配置时使用AUTO模式
2. 现有JSON文件仍可加载
3. 接口签名不变，仅扩展配置选项

## [S10] 实现任务分解

1. 扩展 `full_training_config` 结构
2. 实现 `yolov8_network::save_pytorch` 方法
3. 修改 `yolov8_network::save` 路由逻辑
4. 修改 `train_loop` 多格式保存
5. 添加格式转换工具函数
6. 编写单元测试
7. 更新文档