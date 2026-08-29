// main.cpp - YOLOv8 视频实时检测 demo 主入口
//
// 流程（终端 UI 菜单驱动）：
//   1. 配置 YOLOv8 模型     -- 扫描 res/models 弹窗选择
//   2. 配置推理参数          -- 后端 / 置信度 / IoU 弹窗选择
//   3. 配置摄像头位置        -- 自动扫描可用相机弹窗选择
//   4. 实时检测              -- OpenCV 窗口实时刷新推理结果
//   5. 退出
//
// 模型使用 AI 模块黑盒推理层加载，模型文件位于 <exe_dir>/res/models/<模型名>/

#include "infer_config.h"
#include "infer_loop.h"
#include "selectors.h"

#include "AI/inference/inference.h"
#include "UI/Terminal/control/interactive_menu.h"
#include "file/path.hpp"
#include "message/print.hpp"
#include "thread/pool.hpp"

#include <filesystem>
#include <string>
#include <utility>

namespace yolov8_demo {

namespace {

// 菜单项 id
enum menu_id {
    kMenuModel = 1,
    kMenuParam = 2,
    kMenuCamera = 3,
    kMenuShow = 4,
    kMenuStart = 5,
    kMenuExit = 6,
};

// 当前配置的文本摘要（用于菜单副标题实时反馈）
std::string config_summary(const yolov8_config& cfg) {
    std::string s = "模型: ";
    s += cfg.model_dir.empty() ? std::string("(未选择)") : cfg.model_dir;
    s += " | 设备: " + cfg.device;
    s += " | conf=" + std::to_string(cfg.conf_threshold);
    s += " iou=" + std::to_string(cfg.iou_threshold);
    s += " | 相机#" + std::to_string(cfg.camera_id);
    return s;
}

// 构建主菜单
ui::interactive_menu build_main_menu(const yolov8_config& cfg) {
    ui::interactive_menu menu;
    menu.set_title("YOLOv8 视频实时检测");
    menu.set_subtitle(config_summary(cfg));
    menu.set_footer("Up/Down: 导航  Enter: 确认  Esc: 退出");
    menu.add_item(ui::menu_item(kMenuModel,  "配置 YOLOv8 模型",  "自动扫描 res/models 下的模型"));
    menu.add_item(ui::menu_item(kMenuParam,  "配置推理参数",      "后端 / 置信度 / IoU 阈值"));
    menu.add_item(ui::menu_item(kMenuCamera, "配置摄像头位置",    "自动扫描可用相机"));
    menu.add_item(ui::menu_item(kMenuShow,   "查看当前配置",      "显示当前已选择的参数"));
    menu.add_item(ui::menu_item(kMenuStart,  "开始实时检测",      "打开 OpenCV 窗口实时推理，ESC/q 退出"));
    menu.add_item(ui::menu_item(kMenuExit,   "退出",              "退出程序"));
    return menu;
}

} // namespace

int demo_main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    print(MES::_inf, "<yolov8_demo> YOLOv8 视频实时检测 Demo 启动");

    // 线程池：驱动相机采集线程（CV 模块内部使用）
    thread::get_pool().init(4, false, 8);

    // 模型目录：<exe_dir>/res/models
    std::error_code ec;
    auto exe_dir = file::get_executable_path().parent_path();
    auto models_dir = (exe_dir / "res" / "models").string();

    // 默认配置
    yolov8_config cfg;
    cfg.conf_threshold = 0.25f;
    cfg.iou_threshold = 0.45f;
    cfg.device = "auto";
    cfg.camera_id = 0;

    if (!std::filesystem::exists(models_dir, ec)) {
        print(MES::_err, "<yolov8_demo> 模型目录不存在: {}", models_dir);
    }

    while (true) {
        auto menu = build_main_menu(cfg);
        auto r = menu.run();
        if (r.action != ui::menu_action::selected) break; // Esc 退出

        switch (r.selected_id) {
        case kMenuModel: {
            std::string name = pick_model(models_dir);
            if (!name.empty()) {
                cfg.model_dir = name;
                cfg.model_path = model_abs_path(models_dir, name);
            } else {
                show_feedback("提示", {"未选择模型"});
            }
            break;
        }
        case kMenuParam: {
            std::string dev = pick_device();
            if (!dev.empty()) cfg.device = dev;
            float conf = pick_conf_threshold();
            if (conf >= 0.0f) cfg.conf_threshold = conf;
            float iou = pick_iou_threshold();
            if (iou >= 0.0f) cfg.iou_threshold = iou;
            break;
        }
        case kMenuCamera: {
            int cam = pick_camera();
            if (cam >= 0) cfg.camera_id = cam;
            break;
        }
        case kMenuShow: {
            std::vector<std::string> lines = {
                "模型目录: " + (cfg.model_dir.empty() ? std::string("未选择") : cfg.model_dir),
                "模型文件: " + (cfg.model_path.empty() ? std::string("未选择") : cfg.model_path),
                "推理后端: " + cfg.device,
                "置信度阈值: " + std::to_string(cfg.conf_threshold),
                "IoU阈值: " + std::to_string(cfg.iou_threshold),
                "摄像头编号: " + std::to_string(cfg.camera_id),
            };
            show_feedback("当前配置", lines);
            break;
        }
        case kMenuStart: {
            if (!cfg.has_model()) {
                show_feedback("提示", {"尚未选择模型，请先执行步骤 1（配置 YOLOv8 模型）"});
                break;
            }
            // 黑盒推理层延迟加载：首次 run 才真正加载模型
            auto builder = AI::inference::from(cfg.model_path);
            if (!builder.ok()) {
                show_feedback("错误", {"模型无法识别或加载失败", builder.error()});
                break;
            }
            run_infer_loop(cfg, std::move(builder));
            break;
        }
        case kMenuExit:
        default: {
            show_feedback("提示", {"已退出 YOLOv8 实时检测 Demo"});
            return 0;
        }
        }
    }
    return 0;
}

} // namespace yolov8_demo

int main(int argc, char** argv) {
    return yolov8_demo::demo_main(argc, argv);
}