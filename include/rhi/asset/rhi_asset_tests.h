#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file rhi_asset_tests.h
 * @brief RHI 资源管理模块测试
 * 
 * 测试 asset_manager、gltf_loader、mesh_node 等功能
 */

/**
 * @deprecated 模型解析与共享缓存职责已移交 engine::asset 模型层（engine::asset::modelDispatcher
 * 懒加载共享缓存分发器 + engine 自研 glTF/GLB/OBJ/PMX 解析，见
 * docs/开发手册/engine/asset/model/；模型层正式验收测试另立于 tests/engine）。
 * 本头保留不删不迁；「rhi/asset 退役/回归后端抽象层」另立 backlog（D11，
 * 2026-10-23 用户裁决），勿在新代码使用。本次仅加注，代码逻辑零改动。
 */

#include "asset_manager.h"
#include "gltf_loader.h"
#include "../scene/mesh_node.h"
#include "../../message/print.hpp"

#include <iostream>
#include <iomanip>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace tests {
namespace rhi_asset {

// 测试资源目录扫描
inline void test_scan_res_directory() {
    print(MES::_inf, "====================================");
    print(MES::_inf, "       测试资源目录扫描");
    print(MES::_inf, "====================================");
    
    ::rhi::asset::asset_manager manager;
    
    // 获取 res 目录路径
    std::string res_dir = ::rhi::asset::asset_manager::get_res_directory();
    print(MES::_inf, "res 目录: " + (res_dir.empty() ? "未找到" : res_dir));
    
    // 扫描资源目录
    auto result = manager.scan_res_directory(true);
    
    // 打印扫描结果
    print(MES::_inf, manager.get_scan_summary(result));
    
    // 打印模型文件列表
    if (!result.models.empty()) {
        print(MES::_inf, "\n模型文件列表:");
        for (const auto& info : result.models) {
            print(MES::_inf, "  - " + info.name + " (" + info.path + ")");
        }
    }
    
    // 打印着色器文件列表
    if (!result.shaders.empty()) {
        print(MES::_inf, "\n着色器文件列表:");
        for (const auto& info : result.shaders) {
            print(MES::_inf, "  - " + info.name + " (" + info.path + ")");
        }
    }
    
    print(MES::_inf, "\n测试完成!");
}

// 测试 glTF 加载器
inline void test_gltf_loader() {
    print(MES::_inf, "====================================");
    print(MES::_inf, "       测试 glTF 加载器");
    print(MES::_inf, "====================================");
    
    ::rhi::asset::asset_manager manager;
    
    // 扫描资源目录
    auto scan = manager.scan_res_directory(true);
    
    if (scan.models.empty()) {
        print(MES::_inf, "[提示] 未找到模型文件，跳过测试");
        return;
    }
    
    // 查找 glTF 文件
    std::string gltf_path;
    for (const auto& info : scan.models) {
        if (info.extension == ".gltf" || info.extension == ".glb") {
            gltf_path = info.path;
            break;
        }
    }
    
    if (gltf_path.empty()) {
        print(MES::_inf, "[提示] 未找到 glTF/GLB 文件，跳过测试");
        return;
    }
    
    print(MES::_inf, "加载模型: " + gltf_path);
    
    // 加载模型
    ::rhi::asset::gltf_loader loader;
    ::rhi::asset::gltf_loader::load_config config;
    config.calculate_normals = true;
    config.calculate_tangents = true;
    
    auto result = loader.load(gltf_path, config);
    
    if (!result.success) {
        print(MES::_err, "加载失败: " + result.error_message);
        return;
    }
    
    // 打印加载结果
    print(MES::_inf, "加载成功!");
    print(MES::_inf, "网格数量: " + std::to_string(result.meshes.size()));
    print(MES::_inf, "材质数量: " + std::to_string(result.materials.size()));
    print(MES::_inf, "纹理路径数量: " + std::to_string(result.texture_paths.size()));
    
    // 打印网格详情
    for (const auto& mesh : result.meshes) {
        print(MES::_inf, "\n网格: " + mesh.name);
        print(MES::_inf, "  顶点数: " + std::to_string(mesh.get_vertex_count()));
        print(MES::_inf, "  索引数: " + std::to_string(mesh.get_index_count()));
        print(MES::_inf, "  三角形数: " + std::to_string(mesh.get_triangle_count()));
        print(MES::_inf, "  子网格数: " + std::to_string(mesh.sub_meshes.size()));
        
        if (mesh.bounds.is_valid()) {
            auto center = mesh.bounds.get_center();
            auto size = mesh.bounds.get_size();
            print(MES::_inf, "  包围盒中心: (" + 
                  std::to_string(center.x) + ", " + 
                  std::to_string(center.y) + ", " + 
                  std::to_string(center.z) + ")");
            print(MES::_inf, "  包围盒尺寸: (" + 
                  std::to_string(size.x) + ", " + 
                  std::to_string(size.y) + ", " + 
                  std::to_string(size.z) + ")");
        }
    }
    
    // 打印材质详情
    for (const auto& mat : result.materials) {
        print(MES::_inf, "\n材质: " + mat.name);
        print(MES::_inf, "  金属度: " + std::to_string(mat.metallic_factor));
        print(MES::_inf, "  粗糙度: " + std::to_string(mat.roughness_factor));
        print(MES::_inf, "  双面渲染: " + std::string(mat.double_sided ? "是" : "否"));
    }
    
    print(MES::_inf, "\n测试完成!");
}

// 测试资源管理器缓存
inline void test_asset_cache() {
    print(MES::_inf, "====================================");
    print(MES::_inf, "       测试资源管理器缓存");
    print(MES::_inf, "====================================");
    
    ::rhi::asset::asset_manager manager;
    
    // 扫描资源目录
    auto scan = manager.scan_res_directory(true);
    
    if (scan.models.empty()) {
        print(MES::_inf, "[提示] 未找到模型文件，跳过测试");
        return;
    }
    
    // 加载第一个模型
    std::string model_path = scan.models[0].path;
    print(MES::_inf, "加载模型: " + model_path);
    
    auto meshes = manager.load_gltf_model(model_path);
    
    if (meshes.empty()) {
        print(MES::_err, "加载失败");
        return;
    }
    
    print(MES::_inf, "加载成功，网格数: " + std::to_string(meshes.size()));
    print(MES::_inf, "缓存数量: " + std::to_string(manager.get_cached_count()));
    print(MES::_inf, "内存使用: " + std::to_string(manager.get_memory_usage()) + " 字节");
    
    // 再次加载相同模型（应从缓存获取）
    print(MES::_inf, "\n再次加载相同模型...");
    auto cached_meshes = manager.load_gltf_model(model_path);
    print(MES::_inf, "缓存命中，网格数: " + std::to_string(cached_meshes.size()));
    
    // 卸载未使用的资源
    print(MES::_inf, "\n卸载未使用的资源...");
    manager.unload_unused();
    print(MES::_inf, "缓存数量: " + std::to_string(manager.get_cached_count()));
    
    // 清空缓存
    print(MES::_inf, "\n清空缓存...");
    manager.clear_cache();
    print(MES::_inf, "缓存数量: " + std::to_string(manager.get_cached_count()));
    
    print(MES::_inf, "\n测试完成!");
}

// 测试 mesh_node 场景节点
inline void test_mesh_node() {
    print(MES::_inf, "====================================");
    print(MES::_inf, "       测试 mesh_node 场景节点");
    print(MES::_inf, "====================================");
    
    ::rhi::asset::asset_manager manager;
    
    // 扫描资源目录
    auto scan = manager.scan_res_directory(true);
    
    if (scan.models.empty()) {
        print(MES::_inf, "[提示] 未找到模型文件，跳过测试");
        return;
    }
    
    // 加载模型
    std::string model_path = scan.models[0].path;
    auto meshes = manager.load_gltf_model(model_path);
    
    if (meshes.empty()) {
        print(MES::_err, "加载失败");
        return;
    }
    
    // 创建 mesh_node
    auto mesh_node = ::rhi::scene::mesh_node::create_from_mesh(
        "test_mesh",
        meshes[0]
    );
    
    print(MES::_inf, "创建 mesh_node: " + mesh_node->get_name());
    print(MES::_inf, "节点类型: " + std::to_string(static_cast<int>(mesh_node->get_type())));
    print(MES::_inf, "顶点数: " + std::to_string(mesh_node->get_vertex_count()));
    print(MES::_inf, "三角形数: " + std::to_string(mesh_node->get_triangle_count()));
    
    // 设置变换
    mesh_node->set_position(1.0f, 2.0f, 3.0f);
    mesh_node->set_scale_uniform(2.0f);
    
    print(MES::_inf, "位置: (" + 
          std::to_string(mesh_node->get_position().x) + ", " +
          std::to_string(mesh_node->get_position().y) + ", " +
          std::to_string(mesh_node->get_position().z) + ")");
    print(MES::_inf, "缩放: " + std::to_string(mesh_node->get_scale().x));
    
    // 获取包围盒
    auto bounds = mesh_node->get_local_bounds();
    if (bounds.is_valid()) {
        auto center = bounds.get_center();
        print(MES::_inf, "本地包围盒中心: (" + 
              std::to_string(center.x) + ", " + 
              std::to_string(center.y) + ", " + 
              std::to_string(center.z) + ")");
    }
    
    // 测试阴影设置
    mesh_node->set_cast_shadows(true);
    mesh_node->set_receive_shadows(false);
    print(MES::_inf, "投射阴影: " + std::string(mesh_node->get_cast_shadows() ? "是" : "否"));
    print(MES::_inf, "接收阴影: " + std::string(mesh_node->get_receive_shadows() ? "是" : "否"));
    
    // 获取统计信息
    auto stats = mesh_node->get_stats();
    print(MES::_inf, "\n网格统计:");
    print(MES::_inf, "  表面积: " + std::to_string(stats.surface_area));
    print(MES::_inf, "  体积: " + std::to_string(stats.volume));
    
    print(MES::_inf, "\n测试完成!");
}

// 测试异步加载
inline void test_async_loading() {
    print(MES::_inf, "====================================");
    print(MES::_inf, "       测试异步加载");
    print(MES::_inf, "====================================");
    
    ::rhi::asset::asset_manager manager;
    
    // 扫描资源目录
    auto scan = manager.scan_res_directory(true);
    
    if (scan.models.empty()) {
        print(MES::_inf, "[提示] 未找到模型文件，跳过测试");
        return;
    }
    
    std::string model_path = scan.models[0].path;
    print(MES::_inf, "异步加载模型: " + model_path);
    
    // 异步加载
    auto future = manager.load_gltf_model_async(
        model_path,
        ::rhi::asset::gltf_loader::load_config(),
        [](float progress, const std::string& message) {
            print(MES::_inf, "进度: " + std::to_string(static_cast<int>(progress * 100)) + "% - " + message);
        }
    );
    
    print(MES::_inf, "等待加载完成...");
    
    // 等待加载完成
    auto meshes = future.get();
    
    print(MES::_inf, "加载完成，网格数: " + std::to_string(meshes.size()));
    
    print(MES::_inf, "\n测试完成!");
}

// 测试预加载所有模型
inline void test_preload_all() {
    print(MES::_inf, "====================================");
    print(MES::_inf, "       测试预加载所有模型");
    print(MES::_inf, "====================================");
    
    ::rhi::asset::asset_manager manager;
    
    // 扫描并预加载
    manager.scan_and_preload_models([](float progress, const std::string& message) {
        print(MES::_inf, "进度: " + std::to_string(static_cast<int>(progress * 100)) + "% - " + message);
    });
    
    print(MES::_inf, "\n预加载完成!");
    print(MES::_inf, "缓存数量: " + std::to_string(manager.get_cached_count()));
    print(MES::_inf, "内存使用: " + std::to_string(manager.get_memory_usage()) + " 字节");
    
    print(MES::_inf, "\n测试完成!");
}

// 运行所有测试
inline void run_all_tests() {
    print(MES::_inf, "====================================");
    print(MES::_inf, "   RHI 资源管理模块测试套件");
    print(MES::_inf, "====================================");
    
    test_scan_res_directory();
    print(MES::_inf, "\n");
    
    test_gltf_loader();
    print(MES::_inf, "\n");
    
    test_asset_cache();
    print(MES::_inf, "\n");
    
    test_mesh_node();
    print(MES::_inf, "\n");
    
    test_async_loading();
    print(MES::_inf, "\n");
    
    test_preload_all();
}

// 交互式测试菜单
inline void show_test_menu() {
    while (true) {
        print(MES::_inf, "\n====================================");
        print(MES::_inf, "   RHI 资源管理测试菜单");
        print(MES::_inf, "====================================");
        print(MES::_inf, "1. 测试资源目录扫描");
        print(MES::_inf, "2. 测试 glTF 加载器");
        print(MES::_inf, "3. 测试资源管理器缓存");
        print(MES::_inf, "4. 测试 mesh_node 场景节点");
        print(MES::_inf, "5. 测试异步加载");
        print(MES::_inf, "6. 测试预加载所有模型");
        print(MES::_inf, "7. 运行所有测试");
        print(MES::_inf, "0. 返回");
        print(MES::_inf, "====================================");
        print(MES::_inf, "请选择: ");
        
        int choice;
        std::cin >> choice;
        
        switch (choice) {
            case 1: test_scan_res_directory(); break;
            case 2: test_gltf_loader(); break;
            case 3: test_asset_cache(); break;
            case 4: test_mesh_node(); break;
            case 5: test_async_loading(); break;
            case 6: test_preload_all(); break;
            case 7: run_all_tests(); break;
            case 0: return;
            default: print(MES::_err, "无效选择"); break;
        }
    }
}

} // namespace rhi_asset
} // namespace tests
