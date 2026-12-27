#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "scene_node.h"
#include "camera_node.h"
#include "light_node.h"
#include <vector>
#include <algorithm>
#include <unordered_set>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
    namespace scene {

        // 渲染队列项
        struct render_queue_item {
            scene_node::ptr node;           // 场景节点
            float distance_to_camera;       // 到相机的距离(用于排序)
            bool transparent;               // 是否透明

            // 排序比较器(不透明物体从近到远,透明物体从远到近)
            bool operator<(const render_queue_item& other) const {
                if (transparent != other.transparent) {
                    return !transparent;  // 不透明物体优先
                }
                if (transparent) {
                    return distance_to_camera > other.distance_to_camera;  // 透明物体从远到近
                } else {
                    return distance_to_camera < other.distance_to_camera;  // 不透明物体从近到远
                }
            }
        };

        // 场景管理器
        // 提供场景根节点管理、更新遍历、渲染队列生成等功能
        class scene {
        public:
            using ptr = std::shared_ptr<scene>;

            // 构造函数
            explicit scene(const std::string& name = "scene")
                : m_name(name)
                , m_root(std::make_shared<scene_node>("root", node_type::empty))
                , m_active_camera(nullptr)
                , m_ambient_light(0.1f) {
            }

            // 虚析构函数
            virtual ~scene() = default;

            // ==================== 场景属性 ====================

            // 获取场景名称
            const std::string& get_name() const {
                return m_name;
            }

            // 设置场景名称
            void set_name(const std::string& name) {
                m_name = name;
            }

            // 获取根节点
            scene_node::ptr get_root() const {
                return m_root;
            }

            // 获取活动相机
            camera_node::ptr get_active_camera() const {
                return m_active_camera;
            }

            // 设置活动相机
            void set_active_camera(camera_node::ptr camera) {
                m_active_camera = camera;
            }

            // 获取环境光
            const glm::vec3& get_ambient_light() const {
                return m_ambient_light;
            }

            // 设置环境光
            void set_ambient_light(const glm::vec3& ambient) {
                m_ambient_light = ambient;
            }

            // ==================== 场景更新 ====================

            // 更新整个场景(更新变换矩阵、剔除等)
            void update() {
                if (!m_root) return;

                // 更新所有节点的世界变换矩阵
                m_root->update_world_transform();

                // 更新活动相机的视锥体
                if (m_active_camera) {
                    m_active_camera->get_frustum();
                }
            }

            // ==================== 节点查询 ====================

            // 根据名称查找节点
            scene_node::ptr find_node(const std::string& name) const {
                if (!m_root) return nullptr;
                return m_root->find_child(name);
            }

            // 根据ID查找节点
            scene_node::ptr find_node_by_id(size_t id) const {
                if (!m_root) return nullptr;
                return m_root->find_child_by_id(id);
            }

            // 查找所有指定类型的节点
            template<typename T>
            std::vector<std::shared_ptr<T>> find_all_nodes_of_type() const {
                std::vector<std::shared_ptr<T>> result;
                
                if (!m_root) return result;

                m_root->traverse([&result](scene_node::ptr node) {
                    if (auto typed_node = std::dynamic_pointer_cast<T>(node)) {
                        result.push_back(typed_node);
                    }
                });

                return result;
            }

            // ==================== 相机和灯光查询 ====================

            // 获取所有相机
            std::vector<camera_node::ptr> get_all_cameras() const {
                return find_all_nodes_of_type<camera_node>();
            }

            // 获取所有灯光
            std::vector<light_node::ptr> get_all_lights() const {
                return find_all_nodes_of_type<light_node>();
            }

            // 获取可见灯光(考虑可见性和距离)
            std::vector<light_node::ptr> get_visible_lights() const {
                auto all_lights = get_all_lights();
                std::vector<light_node::ptr> visible_lights;

                for (auto& light : all_lights) {
                    if (!light->is_visible_in_hierarchy()) {
                        continue;
                    }

                    // 对于点光源和聚光灯,检查是否在相机范围内
                    if (m_active_camera && light->get_light_type() != light_type::directional) {
                        float distance = glm::distance(
                            light->get_world_position(),
                            m_active_camera->get_world_position()
                        );
                        
                        // 如果灯光超出范围太远,跳过
                        if (distance > light->get_range() * 2.0f) {
                            continue;
                        }
                    }

                    visible_lights.push_back(light);
                }

                return visible_lights;
            }

            // ==================== 渲染队列生成 ====================

            // 生成渲染队列(根据相机视锥体剔除)
            std::vector<render_queue_item> generate_render_queue(camera_node::ptr camera = nullptr) {
                std::vector<render_queue_item> queue;

                if (!camera) {
                    camera = m_active_camera;
                }

                if (!camera || !m_root) {
                    return queue;
                }

                // 遍历所有节点,进行视锥体剔除
                m_root->traverse([&](scene_node::ptr node) {
                    // 跳过不可见节点
                    if (!node->is_visible_in_hierarchy()) {
                        return;
                    }

                    // 这里可以添加网格节点的判断
                    // 目前先添加所有可见节点
                    render_queue_item item;
                    item.node = node;
                    glm::vec3 node_pos = glm::vec3(node->get_world_transform()[3]);
                    glm::vec3 camera_pos = camera->get_world_position();
                    item.distance_to_camera = glm::length(node_pos - camera_pos);
                    item.transparent = false;  // 根据材质判断

                    queue.push_back(item);
                });

                // 排序渲染队列
                std::sort(queue.begin(), queue.end());

                return queue;
            }

            // ==================== 视锥体剔除 ====================

            // 检查节点是否在视锥体内
            bool is_node_visible(scene_node::ptr node, camera_node::ptr camera = nullptr) const {
                if (!camera) {
                    camera = m_active_camera;
                }

                if (!camera) {
                    return true;  // 没有相机则全部可见
                }

                // 简单实现:检查节点位置是否在视锥体内
                // 实际应用中应该使用包围盒
                glm::vec3 position = glm::vec3(node->get_world_transform()[3]);
                return camera->is_point_visible(position);
            }

            // 剔除不可见节点
            std::vector<scene_node::ptr> cull_nodes(
                const std::vector<scene_node::ptr>& nodes,
                camera_node::ptr camera = nullptr
            ) const {
                std::vector<scene_node::ptr> visible_nodes;

                for (auto& node : nodes) {
                    if (is_node_visible(node, camera)) {
                        visible_nodes.push_back(node);
                    }
                }

                return visible_nodes;
            }

            // ==================== 场景统计 ====================

            // 获取节点总数
            size_t get_node_count() const {
                size_t count = 0;
                if (m_root) {
                    m_root->traverse([&count](scene_node::ptr) {
                        count++;
                    });
                }
                return count;
            }

            // 获取可见节点数量
            size_t get_visible_node_count() const {
                size_t count = 0;
                if (m_root) {
                    m_root->traverse([&count](scene_node::ptr node) {
                        if (node->is_visible_in_hierarchy()) {
                            count++;
                        }
                    });
                }
                return count;
            }

            // 获取场景统计信息
            struct scene_statistics {
                size_t total_nodes;
                size_t visible_nodes;
                size_t camera_count;
                size_t light_count;
                size_t max_depth;
            };

            scene_statistics get_statistics() const {
                scene_statistics stats{};
                stats.total_nodes = get_node_count();
                stats.visible_nodes = get_visible_node_count();
                stats.camera_count = get_all_cameras().size();
                stats.light_count = get_all_lights().size();

                // 计算最大深度
                stats.max_depth = 0;
                if (m_root) {
                    m_root->traverse([&stats](scene_node::ptr node) {
                        size_t depth = node->get_depth();
                        if (depth > stats.max_depth) {
                            stats.max_depth = depth;
                        }
                    });
                }

                return stats;
            }

            // ==================== 场景操作 ====================

            // 清空场景
            void clear() {
                if (m_root) {
                    m_root->remove_all_children();
                }
                m_active_camera = nullptr;
            }

            // 添加节点到根节点
            void add_node(scene_node::ptr node) {
                if (m_root && node) {
                    m_root->add_child(node);
                }
            }

            // 移除节点
            void remove_node(scene_node::ptr node) {
                if (node) {
                    if (auto parent = node->get_parent()) {
                        parent->remove_child(node);
                    }
                }
            }

            // 克隆场景
            ptr clone() const {
                auto new_scene = std::make_shared<scene>(m_name + "_clone");
                
                if (m_root) {
                    new_scene->m_root = m_root->clone_with_children();
                }
                
                new_scene->m_ambient_light = m_ambient_light;
                
                // 查找并设置活动相机
                if (m_active_camera) {
                    auto cameras = new_scene->get_all_cameras();
                    for (auto& camera : cameras) {
                        if (camera->get_name() == m_active_camera->get_name()) {
                            new_scene->set_active_camera(camera);
                            break;
                        }
                    }
                }
                
                return new_scene;
            }

        private:
            std::string m_name;                     // 场景名称
            scene_node::ptr m_root;                 // 根节点
            camera_node::ptr m_active_camera;       // 活动相机
            glm::vec3 m_ambient_light;              // 环境光颜色
        };

    }
}
