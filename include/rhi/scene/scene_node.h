#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <atomic>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
    namespace scene {

        // 场景节点类型枚举
        enum class node_type {
            empty,          // 空节点
            transform,      // 变换节点
            camera,         // 相机节点
            light,          // 灯光节点
            mesh,           // 网格节点
            bone            // 骨骼节点
        };

        // 场景节点基类
        // 提供节点层级管理、变换矩阵计算、父子关系管理等功能
        class scene_node : public std::enable_shared_from_this<scene_node> {
        public:
            using ptr = std::shared_ptr<scene_node>;
            using weak_ptr = std::weak_ptr<scene_node>;
            using children_container = std::vector<ptr>;

            // 构造函数
            explicit scene_node(const std::string& name = "unnamed_node", node_type type = node_type::empty)
                : m_name(name)
                , m_type(type)
                , m_local_transform(1.0f)
                , m_world_transform(1.0f)
                , m_dirty(true)
                , m_visible(true)
                , m_user_data(nullptr) {
            }

            // 虚析构函数
            virtual ~scene_node() = default;

            // 禁用拷贝
            scene_node(const scene_node&) = delete;
            scene_node& operator=(const scene_node&) = delete;

            // 允许移动
            scene_node(scene_node&&) noexcept = default;
            scene_node& operator=(scene_node&&) noexcept = default;

            // ==================== 节点属性 ====================

            // 获取节点名称
            const std::string& get_name() const { return m_name; }
            
            // 设置节点名称
            void set_name(const std::string& name) { m_name = name; }

            // 获取节点类型
            node_type get_type() const { return m_type; }

            // 获取节点唯一ID
            size_t get_id() const { return m_id; }

            // 获取用户数据
            void* get_user_data() const { return m_user_data; }
            
            // 设置用户数据
            void set_user_data(void* data) { m_user_data = data; }

            // ==================== 层级管理 ====================

            // 添加子节点
            void add_child(ptr child) {
                if (!child) return;
                
                // 如果子节点已有父节点,先从原父节点移除
                if (auto parent = child->get_parent()) {
                    parent->remove_child(child);
                }
                
                child->m_parent = weak_from_this();
                m_children.push_back(std::move(child));
                mark_dirty();
            }

            // 移除子节点
            void remove_child(const ptr& child) {
                if (!child) return;
                
                auto it = std::find_if(m_children.begin(), m_children.end(),
                    [&child](const ptr& c) { return c.get() == child.get(); });
                
                if (it != m_children.end()) {
                    (*it)->m_parent.reset();
                    m_children.erase(it);
                    mark_dirty();
                }
            }

            // 移除所有子节点
            void remove_all_children() {
                for (auto& child : m_children) {
                    child->m_parent.reset();
                }
                m_children.clear();
                mark_dirty();
            }

            // 获取父节点
            ptr get_parent() const {
                return m_parent.lock();
            }

            // 获取所有子节点
            const children_container& get_children() const {
                return m_children;
            }

            // 获取子节点数量
            size_t get_child_count() const {
                return m_children.size();
            }

            // 根据名称查找子节点(深度搜索)
            ptr find_child(const std::string& name) const {
                for (const auto& child : m_children) {
                    if (child->get_name() == name) {
                        return child;
                    }
                    
                    // 递归搜索子节点
                    if (auto found = child->find_child(name)) {
                        return found;
                    }
                }
                return nullptr;
            }

            // 根据ID查找子节点(深度搜索)
            ptr find_child_by_id(size_t id) const {
                for (const auto& child : m_children) {
                    if (child->get_id() == id) {
                        return child;
                    }
                    
                    // 递归搜索子节点
                    if (auto found = child->find_child_by_id(id)) {
                        return found;
                    }
                }
                return nullptr;
            }

            // ==================== 变换管理 ====================

            // 获取本地变换矩阵
            const glm::mat4& get_local_transform() const {
                return m_local_transform;
            }

            // 设置本地变换矩阵
            void set_local_transform(const glm::mat4& transform) {
                m_local_transform = transform;
                mark_dirty();
            }

            // 获取世界变换矩阵
            const glm::mat4& get_world_transform() const {
                return m_world_transform;
            }

            // 更新世界变换矩阵(递归更新所有子节点)
            virtual void update_world_transform(const glm::mat4& parent_world = glm::mat4(1.0f)) {
                if (m_dirty) {
                    m_world_transform = parent_world * m_local_transform;
                    m_dirty = false;
                }
                
                // 更新所有子节点
                for (auto& child : m_children) {
                    child->update_world_transform(m_world_transform);
                }
            }

            // 标记为脏(需要更新)
            void mark_dirty() {
                m_dirty = true;
                
                // 递归标记所有子节点为脏
                for (auto& child : m_children) {
                    child->mark_dirty();
                }
            }

            // 检查是否需要更新
            bool is_dirty() const {
                return m_dirty;
            }

            // ==================== 可见性 ====================

            // 获取可见性
            bool is_visible() const {
                return m_visible;
            }

            // 设置可见性
            void set_visible(bool visible) {
                m_visible = visible;
            }

            // 检查是否在世界中可见(考虑父节点可见性)
            bool is_visible_in_hierarchy() const {
                if (!m_visible) return false;
                
                if (auto parent = get_parent()) {
                    return parent->is_visible_in_hierarchy();
                }
                
                return true;
            }

            // ==================== 遍历 ====================

            // 深度优先遍历(前序)
            void traverse(const std::function<void(ptr)>& visitor) {
                if (!visitor) return;
                
                visitor(shared_from_this());
                
                for (auto& child : m_children) {
                    child->traverse(visitor);
                }
            }

            // 深度优先遍历(后序)
            void traverse_post_order(const std::function<void(ptr)>& visitor) {
                if (!visitor) return;
                
                for (auto& child : m_children) {
                    child->traverse_post_order(visitor);
                }
                
                visitor(shared_from_this());
            }

            // 条件遍历(返回false停止遍历)
            void traverse_if(const std::function<bool(ptr)>& visitor) {
                if (!visitor) return;
                
                if (!visitor(shared_from_this())) {
                    return;
                }
                
                for (auto& child : m_children) {
                    child->traverse_if(visitor);
                }
            }

            // ==================== 工具函数 ====================

            // 获取节点深度(根节点深度为0)
            size_t get_depth() const {
                size_t depth = 0;
                auto parent = get_parent();
                
                while (parent) {
                    depth++;
                    parent = parent->get_parent();
                }
                
                return depth;
            }

            // 获取节点路径(从根节点到当前节点的路径)
            std::string get_path() const {
                std::string path = "/" + m_name;
                auto parent = get_parent();
                
                while (parent) {
                    path = "/" + parent->get_name() + path;
                    parent = parent->get_parent();
                }
                
                return path;
            }

            // 克隆节点(浅拷贝,不包含子节点)
            virtual ptr clone() const {
                auto node = std::make_shared<scene_node>(m_name, m_type);
                node->m_local_transform = m_local_transform;
                node->m_visible = m_visible;
                node->m_user_data = m_user_data;
                return node;
            }

            // 克隆节点及其子节点(深拷贝)
            ptr clone_with_children() const {
                auto node = clone();
                
                for (const auto& child : m_children) {
                    node->add_child(child->clone_with_children());
                }
                
                return node;
            }

        private:
            std::string m_name;                     // 节点名称
            node_type m_type;                       // 节点类型
            size_t m_id{generate_id()};             // 节点唯一ID
            glm::mat4 m_local_transform;            // 本地变换矩阵
            glm::mat4 m_world_transform;            // 世界变换矩阵
            bool m_dirty;                           // 是否需要更新
            bool m_visible;                         // 是否可见
            void* m_user_data;                      // 用户数据指针
            
            weak_ptr m_parent;                      // 父节点(弱引用避免循环引用)
            children_container m_children;          // 子节点列表

            // 生成唯一ID
            static size_t generate_id() {
                static std::atomic<size_t> counter{0};
                return counter++;
            }
        };

    }
}
