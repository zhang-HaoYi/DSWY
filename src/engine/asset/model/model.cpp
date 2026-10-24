// ==============================================================================
// engine/asset/model/model.cpp —— 模型基类实现（engine 模型层 T2）
//
// 落地 include/engine/asset/model/model.h 的设计：
//   · 构造：把传入格式与（分发器已规范化的）路径按值接管进 format_/path_，
//     二者是本类全部状态，构造后恒定只读。
//   · 析构：**虚析构落在本 TU**——`virtual ~model()` 是本类首个非内联虚函数
//     （key function），vtable 与析构链在本编译单元发出；经基类 `model*`
//     删除派生类实例（分发器以 unique_ptr<model> 持有，T4）依赖此定义。
//     内容容器均为 STL 析构，天然 noexcept。
//   · format()/path()：谓词/查询，返回裸值（裸枚举 / const 引用），无副作用。
//   · byte_size() 是纯虚函数，**无实现体**（计量归派生类，计划 §5.4）。
// 线程口径：无锁无全局态——基类状态构造后只读，只读查询可任意并发；
//   实例的构造/析构由分发器（T4）在锁内管理（计划 D9）。
// ==============================================================================

#include "engine/asset/model/model.h"

#include <utility>

namespace engine::asset {

model::model(modelFormat format, std::string path)
    : format_(format), path_(std::move(path)) {}

model::~model() = default;  // 虚析构（key function）：vtable 在本 TU 发出

modelFormat model::format() const noexcept { return format_; }

const std::string& model::path() const noexcept { return path_; }

} // namespace engine::asset
