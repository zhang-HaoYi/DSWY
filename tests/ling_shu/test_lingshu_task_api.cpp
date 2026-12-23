/// @file test_lingshu_task_api.cpp
/// @brief T2 后端 task 基础设施与 GET /api/task 质量门测试（debug::test 框架）
///
/// 逐条钉住：
/// 1) task JSON 形状：data.generated_at / running_models[] / tasks[] 含 download 与 build 子对象；
/// 2) 读后不删：task_views() 多次调用不改变任务集合；
/// 3) 同指令去重：cmd + 归一化 args 命中即返回原 task_id，runner 不重复执行；
/// 4) 滚动保留：完成态按最近 N 个与保留期裁剪；
/// 5) running_models 现算：注入/卸载后 list_live_models 实时变化；
/// 6) build 进度 [n/m] 可解析；进度字段映射进 TaskJob 视图；
/// 7) 401/405/前缀守卫纯函数。
///
/// C10：本 TU 只用 parser/json/json_value.h，不与 json_parser.h 混包含。

#include <debug/test.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "parser/json/json_value.h"  // C10：仅此 JSON 头
#include "task/task_registry.h"
#include "v1/v1_runtime.h"

namespace fs = std::filesystem;

namespace {

/// 立即完成的投递体
lingshu::task::TaskRunner instant_runner(std::atomic<int>* calls = nullptr) {
    return [calls](const lingshu::task::TaskJobPtr& job, const std::atomic<bool>&) {
        if (calls != nullptr) {
            ++(*calls);
        }
        job->mark_succeeded("{\"ok\":true}");
    };
}

} // namespace

// ===== 质量门 1：task JSON 形状 =====

DEBUG_TEST(task_api, snapshot_json_shape) {
    lingshu::task::TaskSnapshot snapshot;
    snapshot.generated_at = "2026-12-22T12:00:00Z";

    lingshu::task::LiveModelView model;
    model.model = "demo/model";
    model.port = 8081;
    model.pid = 1234;
    model.run_token = "run-token";
    model.last_access_at = "2026-12-22T11:59:00Z";
    model.idle_seconds = 60.0;
    snapshot.running_models.push_back(model);

    lingshu::task::TaskJobView job;
    job.task_id = "task-1";
    job.kind = "install";
    job.target = "llama";
    job.state = lingshu::task::JobState::running;
    job.created_at = "2026-12-22T12:00:00Z";
    job.updated_at = "2026-12-22T12:00:01Z";
    job.download.phase = "clone";
    job.download.files_total = 10;
    job.download.files_done = 3;
    job.download.bytes_total = -1;
    job.download.percent = -1;
    job.build.phase = "build";
    job.build.step = 12;
    job.build.step_total = 100;
    job.build.percent = 12;
    job.build.gpu_stack = "cuda";
    snapshot.tasks.push_back(job);

    parser::json::json_value root = parser::json::json_value::parse(
        lingshu::task::serialize_task_snapshot(snapshot));
    DEBUG_EXPECT_TRUE(root.is_object());
    DEBUG_EXPECT_EQ(root["code"].as_int(), 0);
    const auto& data = root["data"];
    DEBUG_EXPECT_TRUE(data.is_object());
    DEBUG_EXPECT_STREQ(data["generated_at"].as_string().c_str(), "2026-12-22T12:00:00Z");

    const auto& models = data["running_models"];
    DEBUG_EXPECT_TRUE(models.is_array());
    DEBUG_EXPECT_EQ(models.size(), static_cast<std::size_t>(1));
    const auto& model_json = models[0];
    DEBUG_EXPECT_STREQ(model_json["model"].as_string().c_str(), "demo/model");
    DEBUG_EXPECT_EQ(model_json["port"].as_int(), 8081);
    DEBUG_EXPECT_EQ(model_json["pid"].as_int(), 1234);
    DEBUG_EXPECT_TRUE(model_json["idle_seconds"].is_number());

    const auto& tasks = data["tasks"];
    DEBUG_EXPECT_TRUE(tasks.is_array());
    DEBUG_EXPECT_EQ(tasks.size(), static_cast<std::size_t>(1));
    const auto& task_json = tasks[0];
    DEBUG_EXPECT_STREQ(task_json["state"].as_string().c_str(), "running");
    DEBUG_EXPECT_STREQ(task_json["task_id"].as_string().c_str(), "task-1");
    const auto& download = task_json["download"];
    DEBUG_EXPECT_TRUE(download.is_object());
    DEBUG_EXPECT_STREQ(download["phase"].as_string().c_str(), "clone");
    DEBUG_EXPECT_EQ(download["files_total"].as_int(), 10);
    DEBUG_EXPECT_EQ(download["bytes_total"].as_int(), -1);
    const auto& build = task_json["build"];
    DEBUG_EXPECT_TRUE(build.is_object());
    DEBUG_EXPECT_EQ(build["step"].as_int(), 12);
    DEBUG_EXPECT_EQ(build["step_total"].as_int(), 100);
    DEBUG_EXPECT_EQ(build["percent"].as_int(), 12);
    DEBUG_EXPECT_STREQ(build["gpu_stack"].as_string().c_str(), "cuda");
    DEBUG_EXPECT_TRUE(task_json["result"].is_string());
}

// ===== 质量门 2：读后不删 =====

DEBUG_TEST(task_api, snapshot_does_not_erase) {
    lingshu::task::TaskRegistry registry;
    const auto first = registry.submit("install", {"llama"}, instant_runner());
    DEBUG_EXPECT_TRUE(first.created);
    registry.shutdown();

    const auto before = registry.task_views().size();
    DEBUG_EXPECT_EQ(before, static_cast<std::size_t>(1));
    for (int i = 0; i < 5; ++i) {
        const auto views = registry.task_views();
        DEBUG_EXPECT_EQ(views.size(), before);
        DEBUG_EXPECT_STREQ(views[0].task_id.c_str(), first.task_id.c_str());
    }
}

// ===== 质量门 3：同指令去重 =====

DEBUG_TEST(task_api, dedupe_same_command) {
    lingshu::task::TaskRegistry registry;
    std::atomic<int> calls{0};
    const auto first = registry.submit("install", {" llama "}, instant_runner(&calls));
    const auto second = registry.submit("install", {"llama"}, instant_runner(&calls));
    DEBUG_EXPECT_TRUE(first.created);
    DEBUG_EXPECT_FALSE(second.created);
    DEBUG_EXPECT_STREQ(first.task_id.c_str(), second.task_id.c_str());
    registry.shutdown();
    DEBUG_EXPECT_EQ(calls.load(), 1);
}

DEBUG_TEST(task_api, dedupe_different_args_creates_new) {
    lingshu::task::TaskRegistry registry;
    const auto first = registry.submit("install", {"llama"}, instant_runner());
    const auto second = registry.submit("install", {"llama", "--update"}, instant_runner());
    DEBUG_EXPECT_TRUE(first.created);
    DEBUG_EXPECT_TRUE(second.created);
    DEBUG_EXPECT_TRUE(first.task_id != second.task_id);
    registry.shutdown();
}

DEBUG_TEST(task_api, normalize_key_trims_args) {
    using lingshu::task::normalize_task_key;
    DEBUG_EXPECT_EQ(normalize_task_key("install", {" llama "}),
                    normalize_task_key("install", {"llama"}));
    DEBUG_EXPECT_TRUE(normalize_task_key("install", {"llama"}) !=
                      normalize_task_key("install", {"llama", "--update"}));
}

// ===== 质量门 4：滚动保留 =====

DEBUG_TEST(task_api, rolling_retention) {
    // 完成态只保留最近 1 个，保留期 0 分钟：第三次投递时最旧的已完成项被裁剪
    lingshu::task::TaskRegistry registry(1, std::chrono::minutes(0));
    const auto a = registry.submit("install", {"a"}, instant_runner());
    const auto b = registry.submit("install", {"b"}, instant_runner());

    // 等 a/b 进入终态后再投递 c，使 prune_locked 能以完成态裁剪
    auto wait_finished = [&registry](const std::string& id) {
        for (int i = 0; i < 200; ++i) {
            for (const auto& view : registry.task_views()) {
                if (view.task_id == id &&
                    (view.state == lingshu::task::JobState::succeeded ||
                     view.state == lingshu::task::JobState::failed ||
                     view.state == lingshu::task::JobState::canceled)) {
                    return true;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return false;
    };
    DEBUG_EXPECT_TRUE(wait_finished(a.task_id));
    DEBUG_EXPECT_TRUE(wait_finished(b.task_id));

    const auto c = registry.submit("install", {"c"}, instant_runner());
    const auto views = registry.task_views();  // shutdown 前断言，避免二次裁剪
    bool has_a = false;
    bool has_b = false;
    bool has_c = false;
    for (const auto& view : views) {
        if (view.task_id == a.task_id) has_a = true;
        if (view.task_id == b.task_id) has_b = true;
        if (view.task_id == c.task_id) has_c = true;
    }
    DEBUG_EXPECT_FALSE(has_a);
    DEBUG_EXPECT_TRUE(has_b);
    DEBUG_EXPECT_TRUE(has_c);
    registry.shutdown();
}

// ===== 质量门 5：running_models 现算 =====

DEBUG_TEST(task_api, running_models_are_live) {
    const fs::path dir = fs::temp_directory_path() / "lingshu_task_api_runtime";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    lingshu::v1::V1Config config;
    lingshu::v1::V1Runtime runtime(dir, nullptr, config);
    DEBUG_EXPECT_EQ(runtime.list_live_models().size(), static_cast<std::size_t>(0));

    runtime.inject_loaded_for_test("demo/one", 8081);
    runtime.inject_loaded_for_test("demo/two", 8082);
    const auto live = runtime.list_live_models();
    DEBUG_EXPECT_EQ(live.size(), static_cast<std::size_t>(2));
    bool found_one = false;
    for (const auto& model : live) {
        DEBUG_EXPECT_TRUE(model.idle_seconds >= 0.0);
        DEBUG_EXPECT_FALSE(model.last_access_at.empty());
        DEBUG_EXPECT_STREQ(model.state.c_str(), "running");
        if (model.model_name == "demo/one") {
            found_one = true;
            DEBUG_EXPECT_EQ(model.port, 8081);
        }
    }
    DEBUG_EXPECT_TRUE(found_one);

    runtime.shutdown();
    DEBUG_EXPECT_EQ(runtime.list_live_models().size(), static_cast<std::size_t>(0));
}

// ===== 质量门 6：build 进度解析与字段映射 =====

DEBUG_TEST(task_api, parse_build_progress) {
    lingshu::task::BuildProgress progress;
    DEBUG_EXPECT_TRUE(lingshu::task::parse_build_progress_line(
        "[12/100] Building CXX object ggml/CMakeFiles/ggml.dir/src/ggml.c.o", progress));
    DEBUG_EXPECT_EQ(progress.step, 12);
    DEBUG_EXPECT_EQ(progress.step_total, 100);
    DEBUG_EXPECT_EQ(progress.percent, 12);
    DEBUG_EXPECT_STREQ(progress.phase.c_str(), "build");
    DEBUG_EXPECT_TRUE(progress.last_line.find("[12/100]") == 0);

    lingshu::task::BuildProgress padded;
    DEBUG_EXPECT_TRUE(lingshu::task::parse_build_progress_line("[ 3/4] Linking CXX executable", padded));
    DEBUG_EXPECT_EQ(padded.step, 3);
    DEBUG_EXPECT_EQ(padded.step_total, 4);

    lingshu::task::BuildProgress malformed;
    DEBUG_EXPECT_FALSE(lingshu::task::parse_build_progress_line("cmake configure done", malformed));
    DEBUG_EXPECT_FALSE(lingshu::task::parse_build_progress_line("[3/0] bad total", malformed));
}

DEBUG_TEST(task_api, progress_fields_reach_view) {
    lingshu::task::TaskRegistry registry;
    auto runner = [](const lingshu::task::TaskJobPtr& job, const std::atomic<bool>&) {
        lingshu::task::BuildProgress build;
        build.phase = "build";
        build.step = 7;
        build.step_total = 8;
        build.percent = 87;
        build.last_line = "[7/8] Building CXX object";
        build.gpu_stack = "rocm";
        job->set_build(build);
        lingshu::task::DownloadProgress download;
        download.phase = "fetch";
        download.files_total = 4;
        download.files_done = 2;
        download.bytes_total = -1;
        job->set_download(download);
        job->mark_succeeded("{}");
    };
    (void)registry.submit("install", {"llama"}, runner);
    registry.shutdown();

    const auto views = registry.task_views();
    DEBUG_EXPECT_EQ(views.size(), static_cast<std::size_t>(1));
    DEBUG_EXPECT_EQ(views[0].build.step, 7);
    DEBUG_EXPECT_EQ(views[0].build.step_total, 8);
    DEBUG_EXPECT_STREQ(views[0].build.gpu_stack.c_str(), "rocm");
    DEBUG_EXPECT_STREQ(views[0].download.phase.c_str(), "fetch");
    DEBUG_EXPECT_EQ(views[0].download.files_done, 2);
    DEBUG_EXPECT_EQ(views[0].download.bytes_total, -1);
    DEBUG_EXPECT_STREQ(views[0].state == lingshu::task::JobState::succeeded
                           ? "succeeded" : "other", "succeeded");
}

// ===== 质量门 7：401 / 405 / 前缀守卫 =====

DEBUG_TEST(task_api, method_guard) {
    using lingshu::task::task_api_method_allowed;
    DEBUG_EXPECT_TRUE(task_api_method_allowed("GET"));
    DEBUG_EXPECT_TRUE(task_api_method_allowed("HEAD"));
    DEBUG_EXPECT_TRUE(task_api_method_allowed("get"));
    DEBUG_EXPECT_FALSE(task_api_method_allowed("POST"));
    DEBUG_EXPECT_FALSE(task_api_method_allowed("PUT"));
    DEBUG_EXPECT_FALSE(task_api_method_allowed(""));
}

DEBUG_TEST(task_api, path_guard) {
    using lingshu::task::task_api_path_allowed;
    DEBUG_EXPECT_TRUE(task_api_path_allowed("/api/task"));
    DEBUG_EXPECT_TRUE(task_api_path_allowed("/api/task?verbose=1"));
    DEBUG_EXPECT_TRUE(task_api_path_allowed("/api/task#frag"));
    DEBUG_EXPECT_FALSE(task_api_path_allowed("/api/task/extra"));
    DEBUG_EXPECT_FALSE(task_api_path_allowed("/api/tasks"));
    DEBUG_EXPECT_FALSE(task_api_path_allowed("/api/command"));
    DEBUG_EXPECT_FALSE(task_api_path_allowed(""));
}

DEBUG_TEST(task_api, auth_guard) {
    using lingshu::task::task_api_authorized;
    DEBUG_EXPECT_TRUE(task_api_authorized("Bearer abc123", "abc123"));
    DEBUG_EXPECT_FALSE(task_api_authorized("Bearer wrong", "abc123"));
    DEBUG_EXPECT_FALSE(task_api_authorized("abc123", "abc123"));
    DEBUG_EXPECT_FALSE(task_api_authorized("Bearer ", "abc123"));
    DEBUG_EXPECT_FALSE(task_api_authorized("Bearer abc123", ""));
    DEBUG_EXPECT_FALSE(task_api_authorized("bearer abc123", "abc123"));
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
