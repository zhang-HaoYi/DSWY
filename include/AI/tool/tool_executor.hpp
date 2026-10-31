#pragma once
// 工具执行器顶层协议接口
// 所有工具执行器（外部脚本，支持 py / bat / ps1 / exe 四种入口格式）都必须实现这个接口
// 这个接口定义了工具执行器的基本行为，包括执行工具、获取工具输出等
//
// 执行传参方式：
//   - py 格式：保持原协议，参数 JSON 作为 argv 直接传给 venv 中的 python 脚本；
//   - bat / ps1 / exe 格式：宿主将参数 JSON 写入临时文件（UTF-8），以临时文件路径作为唯一参数传给入口脚本，执行完毕后 RAII 清理。
//
// 外部要求：
// 1.脚本必须支持与库无关的依赖声明打印 要求： 脚本名称 --requirements 输出依赖声明与是否常驻
//   输出要求：
//   依赖声明：工具依赖的python库列表，json格式，每个库占一行，每个库的格式为：库名==版本号
//   是否常驻：是否需要在工具执行器中常驻，同json文本，resident字段，true表示需要，false表示不需要
// 2.脚本必须支持与库无关的调用提示词打印 要求： 脚本名称 --help 输出调用提示词
//   输出要求：
//   调用提示词：工具的调用提示词，json格式，每个参数占一行，每个参数的格式为：参数名 参数描述 参数类型。
//
// 模型输出规范（LLM调用工具时的JSON格式）：
// 输入格式（模型 → 执行器）：
//   {
//     "name": "工具名称",          // 必填，字符串，匹配tool_list中的name字段
//     "args": { ... }              // 可选，对象，工具所需参数，具体格式由各工具--help定义
//   }
// 输出格式（执行器 → 模型）：
//   成功时：
//   {
//     "status": "success",
//     "data": { ... }              // 工具返回数据，格式由各工具定义
//   }
//   失败时：
//   {
//     "status": "error",
//     "error": "错误描述"          // 人类可读的错误信息
//   }


#include"../../message/print.hpp"
#include "../../parser/json/json_value.h"

#include"tool_list.hpp"
#include"tool_error.hpp"
#include"embedded_tool.hpp"

#include <mutex>
#include <utility>
#include <vector>

namespace AI::tool {

    /// 工具执行器接口
    ///
    /// 两条工具通道：
    ///   1. 脚本通道（tool_list_info）：res/tools/ 下 py / bat / ps1 / exe 入口，走子进程；
    ///   2. 内嵌通道（m_embedded_tools）：宿主进程内注册的 C++ 回调，无子进程开销。
    /// 分发顺序：内嵌表优先，未命中再落回脚本表；同名时内嵌优先并打 _war 日志。
    ///
    /// 并发策略（本实现的明确选择）：
    ///   - 「注册发生在启动期」+「读路径加锁拷贝」两条并用：
    ///       * 写入侧：register_embedded_tool 全程持 m_mutex，保证表状态一致；
    ///       * 读侧（execute 的内嵌查找）：持 m_mutex 完成线性查找，**把命中的 handler 拷贝出来后
    ///         立即释放锁**再调用，因此长耗时回调不会被锁串行化，回调内部即使再次访问执行器也不死锁；
    ///   - 脚本通道（tool_list_info）在构造完成后只读，全程无锁；
    ///   - list_embedded_tools() 返回内部表的 const 引用（接口保持轻量），因此它只在**持锁期间**
    ///     建立同步，本身不延长锁的生存期：调用方在遍历该引用期间不得并发调用 register_embedded_tool。
    ///     需要边注册边遍历的场景，请改用 execute() 路径或自行加锁。据此约定内嵌注册应在启动期完成。
    ///   - 由于持有 std::mutex，ToolExecutor 不可拷贝/移动，只能以引用或指针传递。
    class ToolExecutor {
    public:
        /// 构造函数（扫描并加载脚本工具列表，内部调用 init_tool_list）
        ToolExecutor();
        /// 构造函数（接受调用方已扫描好的脚本工具列表，**不再扫描**）
        /// 用于「清单只扫一次」：多个执行器实例共享同一份扫描结果，避免重复执行 --requirements / --help。
        explicit ToolExecutor(std::vector<ToolList> tools);
        /// 析构函数
        ~ToolExecutor();
        /// 执行工具，返回工具输出
        ToolResult<std::shared_ptr<parser::json::json_value>> execute(
            std::shared_ptr<parser::json::json_value> args);

        /// 注册一个内嵌工具（线程安全；同名重复注册时以后注册的为准）
        void register_embedded_tool(EmbeddedTool tool);
        /// 列举已注册的内嵌工具（返回内部表的 const 引用；调用期间不得并发注册，见类注释并发策略）
        const std::vector<EmbeddedTool>& list_embedded_tools() const;
        /// 列举脚本工具清单（构造后只读）
        const std::vector<ToolList>& list_tools() const;

    private:
        std::vector<ToolList> tool_list_info;
        std::vector<EmbeddedTool> m_embedded_tools;   // 内嵌工具表，受 m_mutex 保护
        mutable std::mutex m_mutex;                   // 保护 m_embedded_tools
    };

}
