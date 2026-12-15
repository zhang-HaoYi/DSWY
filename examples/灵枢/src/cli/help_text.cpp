/**
 * @file help_text.cpp
 * @brief --help 静态帮助文本实现（argv 表驱动）
 *
 * 约束 C1：本文件是纯展示层，只读表、只写 std::cout，不含任何业务判断，
 * 不读写 config、不扫模型目录、不碰魔搭/GitHub/llama。
 */

#include "cli/help_text.h"

#include <iomanip>
#include <iostream>
#include <vector>

namespace lingshu {
namespace {

/// 帮助表的一行：启动方式（argv 样例）+ 角色 + 语义
struct HelpRow {
    const char* invocation;  ///< 启动方式（纯 ASCII，便于按列对齐）
    const char* role;        ///< 角色
    const char* summary;     ///< 语义
};

/// 命令矩阵静态表（argv 表驱动的唯一数据源）。--stop 为用户裁定追加
/// （偏差台账：原方案 §3「不加 --stop」被推翻），归入业务互斥组。
const std::vector<HelpRow>& help_rows() {
    static const std::vector<HelpRow> k_rows = {
        {"ling_shu",
         "前端启动器 #1",
         "探活后端 -> 拉起自身 --server -> UI=ON 进 UI 占位接口 / OFF 打印后端地址退出 0"},
        {"ling_shu [--noui|--no_ui|--no-ui]",
         "UI 门开关",
         "三别名统一修饰前端启动器：拉起后端后跳过 UI 循环；不是启动模式、不参与既有互斥矩阵，"
         "可与任意模式并存（非启动器模式无效果）"},
        {"ling_shu --server [--port N]",
         "后端常驻 #2",
         "常驻本地 HTTP 服务（127.0.0.1 三端点 + exe 旁 lingshu.ctl），不退出"},
        {"ling_shu --stop",
         "本地停机",
         "探活命中后 POST /admin/shutdown 优雅停掉常驻后端；后端未起打印提示退出 3"},
        {"ling_shu --list",
         "业务命令 #3",
         "列本地已安装模型（扫 config 的 models 路径），前端转发后端执行"},
        {"ling_shu --set k=v [k=v ...]",
         "业务命令 #4",
         "key=value 对写入 config.json（多对 k=v 属同一命令的参数）；model=<名> 为校验伪键不落盘，配合 context_length/gpu_layers 做上限校验"},
        {"ling_shu --llama",
         "业务命令 #5",
         "当前 llama.cpp 信息（版本 / 路径 / 构建状态）"},
        {"ling_shu --search <name|llama> [--force]",
         "业务命令 #6",
         "模型名走魔搭搜索；字面量 llama 走 GitHub releases；结果缓存到临时目录，"
         "--force 绕过缓存强刷（与 --search 同现才合法）"},
        {"ling_shu --install <name|llama> [--update]",
         "业务命令 #7",
         "模型下载到 config 的 models 路径；llama 加 --update 才 pull 更新后构建，"
         "不带则 bin 已有产物直接返回已装、无产物用本地源码构建"},
        {"ling_shu --show <name>",
         "业务命令 #8",
         "模型详情、llama 运行配置，并追加全局运行参数现值与模型固定内参"},
        {"ling_shu --run <name> [--port N]",
         "本地运行",
         "复用或拉起灵枢后端进入交互会话（/lingshu/v1/chat/completions 逐 token 流式输出，"
         "exit 退出；llama-server 由后端持有）；--port 指定灵枢后端端口（8765 保留不可用）"},
        {"ling_shu --help",
         "帮助 #9",
         "输出本帮助文本（前端本地静态输出，无业务逻辑）；-h 为等价别名"},
    };
    return k_rows;
}

} // namespace

void print_help() {
    std::cout << "灵枢（ling_shu）—— 单 exe 多角色：前端启动器 / 后端常驻 / 业务命令\n\n";

    // 启动方式列是纯 ASCII，用 setw 对齐；角色与语义是中文，字节宽度不定，
    // 改用「角色：语义」拼接，不做列对齐（避免按字节数补位造成错行）。
    std::cout << "用法（9 种启动模式 + --stop 本地停机 + --run 本地运行）：\n";
    for (const HelpRow& row : help_rows()) {
        std::cout << "  " << std::left << std::setw(44) << row.invocation
                  << row.role << "：" << row.summary << "\n";
    }

    std::cout << "\n互斥规则：\n"
              << "  1. --help 优先级最高：与任何参数并存都只输出本帮助并退出 0。\n"
              << "  2. --server 与 --stop/#3-#8/--run 任一并存：报参数矛盾，退出 2。\n"
              << "  3. --stop/#3-#8/--run 之间互斥：单次只能给一个；"
                 "--set 的多对 k=v 属同一命令的参数，不算多个命令。\n"
              << "  4. --port 只允许与 --server 或 --run 同现，单独出现按参数矛盾退出 2；"
                 "--server 下为后端端口，--run 下为灵枢后端端口（llama 端口由后端分配）"
                 "（8765 为保留端口，--run 显式指定即退 2）。\n"
              << "  5. --update 是 --install llama 的附加限定参数（不新增模式）："
                 "只能与 --install llama 同现，单独出现或与其他模式并存按参数矛盾退出 2。"
                 "带 --update 才 pull/clone 后构建；不带时 bin 已有产物直接返回已装、"
                 "无产物用本地源码构建。\n"
              << "  6. --force 是 --search 的附加限定参数（不新增模式）：只能与 --search <关键字>"
                 "同现，单独出现或与其他模式并存按参数矛盾退出 2；命中时绕过缓存强刷。\n"
              << "  7. 参数缺失、未识别开关、操作数个数不对：一律按参数类错误退出 2；"
                 "开关须完整拼写，不支持前缀缩写（如 --li 不识别为 --list）。\n"
              << "  8. 带命令启动（#3-#8）与 --server 启动都不进 UI；只有无参启动才可能进 UI 分支。\n"
              << "  9. --stop 是前端本地停机开关（不经后端业务路由）：后端未起退出 3，不拉起后端。\n";

    std::cout << "\n退出码约定：\n"
              << "  0   成功（含 --help、无参启动、--server 正常拉起）\n"
              << "  1   业务失败：后端错误码透传（取值 >= 1）\n"
              << "  2   参数矛盾或参数缺失（参数类错误）\n"
              << "  3   后端拉起 / 可达 / 停机目标失败，或顶层未捕获异常\n";

    std::cout << "\n输出平铺（exe 同级）：config.json、bin、ui；\n"
              << "config.json 首次使用时自动生成；键白名单：port、models_dir（models 为别名）、\n"
               << "context_length、gpu_layers、thread_count、n_batch、mlock、"
                  "offload_kv_to_gpu、flash_attn、kv_cache_type。\n"
              << std::flush;
}

} // namespace lingshu
