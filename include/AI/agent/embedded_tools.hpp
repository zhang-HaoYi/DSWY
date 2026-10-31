#pragma once
// 框架内置内嵌工具集：user_profile / task_list / focus_window / screen_capture / sleep
// 五个工具注册进 AI::tool 的内嵌通道（EmbeddedTool），与脚本工具并列，供模型按
// [工具] 块调用。
//
// 设计要点：
//   1. 协议对齐：入参是参数 JSON 文本，结果是与脚本工具 stdout 同形状的 JSON 文本
//      （成功 {"status":"success","data":{...}}，失败 {"status":"error","error":"..."}）。
//   2. 本头文件零 CV 头、零平台头、零 JSON 类型：只依赖 perception.hpp 与标准库，
//      AI::tool::ToolExecutor 以前置声明出现，工具通道头只在实现文件里引入。
//   3. 内存态宿主 AgentToolState 由宿主持有，工具回调以 shared_ptr 持有同一实例：
//      set / add 之后宿主读字段即得最新值，读回的 user_profile / tasks 文本可以直接
//      作为 AgentInput 的 [用户画像]、[任务列表] 字段送进上下文装配。
//   4. 感知依赖注入：EmbeddedToolOptions 的 prober / grabber 留空时回落到
//      perception.hpp 的默认工厂（make_default_foreground_prober / make_default_screen_grabber）。
//   5. 失败路径：参数 JSON 非法、参数语义不合法、感知失败、内部异常一律收敛成
//      {"status":"error"} JSON 文本，handler 不向调用方抛异常。
//   6. screen_capture 的结果把「一行说明」与「图像数据」分成两个字段返回：说明字段
//      只写一行可读文本且不含图像数据本体，供文本回灌；图像字段（PNG + base64）供
//      多模态消息组装侧取用做图像 part，两者的取用分工在实现侧完成。

#include "perception.hpp"

#include <memory>
#include <string>
#include <vector>

namespace AI::tool {
    class ToolExecutor;
}

namespace AI::agent {

    /// sleep 内嵌工具的默认上限（毫秒）：超限请求按上限夹取，并在结果里如实回报
    inline constexpr long long k_default_sleep_cap_ms = 60000;

    /// task_list 内嵌工具的任务项
    struct TaskEntry {
        int id = 0;          ///< 任务 id（add 时分配，删除后不复用）
        std::string text;    ///< 任务文本
        bool done = false;   ///< 是否已完成
    };

    /// 内嵌工具的内存态宿主：user_profile 与 task_list 的读写对象
    ///
    /// 宿主持有本对象（经 register_embedded_tools 的返回值取得 shared_ptr），
    /// 工具回调持有同一实例，写入后读字段即得最新值，无需额外的同步调用。
    struct AgentToolState {
        std::string user_profile;     ///< user_profile 写入的画像全文（action=set 整体覆盖）
        std::vector<TaskEntry> tasks; ///< task_list 维护的任务项（保持 add 顺序）
    };

    /// 注册参数：全部字段可留空，留空即回落默认
    struct EmbeddedToolOptions {
        std::shared_ptr<AgentToolState> state;      ///< 内存态宿主；空 → 内部新建并随返回值交回
        std::shared_ptr<foreground_prober> prober;  ///< 焦点窗口适配器；空 → 默认工厂
        std::shared_ptr<screen_grabber> grabber;    ///< 屏幕抓取适配器；空 → 默认工厂
        long long sleep_cap_ms = k_default_sleep_cap_ms; ///< sleep 上限；<=0 视为默认上限
    };

    /// 把五个内置内嵌工具注册进 executor，返回承载内存态的 shared_ptr
    ///
    /// 返回值就是 user_profile / task_list 的读写入口：宿主据此把画像与任务列表读回
    /// 上下文字段。可重复调用（内嵌表同名重复注册时以后注册者为准，执行器侧打 _war），
    /// 每次调用都按 options 重新解析依赖并重建回调。
    std::shared_ptr<AgentToolState> register_embedded_tools(
        AI::tool::ToolExecutor& executor,
        const EmbeddedToolOptions& options = {});

}
