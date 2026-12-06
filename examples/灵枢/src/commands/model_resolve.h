/**
 * @file model_resolve.h
 * @brief 模型名 → 本地模型目录的唯一解析口径（T8 归一：三处共用同一实现）
 *
 * 背景（T7 质量轮遗留项「口径三处分叉」）：
 *   归一前有三份近似实现，差异点集中在三处：
 *     ① 是否先判 `model_name.find('/')`；
 *     ② 是否比对「清单里的裸末段名」（两层目录 publisher/model 的 model 部分）；
 *     ③ 解析失败时返回什么——构造出的候选路径（direct）还是空 path。
 *   本次把三者合成这一个函数，调用方：
 *     - examples/灵枢/src/commands/run_plan.cpp   resolve_run_model_dir → 本函数
 *     - examples/灵枢/src/resource/resource_api.cpp resolve_model_dir   → 本函数
 *     - examples/灵枢/src/commands/command_router.cpp resolve_installed_model_dir → 本函数
 *
 * 统一后的语义（**唯一权威口径**，改动必须同步三处调用方与测试）：
 *   1. model_name 为空、models_dir 为空，或 rel = ModelScopeClient::model_dir_name(model_name)
 *      为空（畸形名："."、".."、含空段的 a//b 等）→ 返回空 path（无法解析）；
 *      注意 rel 为空时**不能**退化成 models_dir 本身，否则会把模型根目录当成某个模型目录；
 *   2. direct = models_dir / rel；
 *   3. direct 是目录 → 直接命中，返回 direct（最常见的单层/两层直连形态）；
 *   4. model_name 里没有 '/' 时，扫一层清单（scan_installed_models）做兜底：
 *      清单项的复合名（publisher/model）等于 model_name，或其裸末段（model）等于
 *      model_name，即命中该清单目录。有 '/' 的输入不走兜底（避免把 a/b/c 误配到 b）；
 *   5. 全部未命中 → **返回 direct（可能并不存在的候选路径），不返回空**。
 *
 *   为什么第 5 步不返回空：resource_api 的 /api/resource/query 依赖「路径不存在」
 *   让 predict_requirement 判 input_valid=false 并回 400（错误文案里带真实路径）；
 *   返回空 path 会把 400 文案退化成一个空路径，破坏该端点的语义。--run 侧拿到
 *   不存在的 direct 后由 build_run_launch_plan 按「模型未找到」退 1，同样成立。
 *
 * C10：本头不包含 JSON 头；运行期日志不走 MES（纯函数，错误经返回值表达）。
 */
#pragma once

#include <filesystem>
#include <string>

namespace lingshu {

/**
 * @brief 把模型名解析成 models_dir 下的本地目录（唯一口径，见文件头语义 1–5）
 * @param models_dir_utf8 模型根目录（UTF-8，来自 config.json 的 models_dir）
 * @param model_name 用户输入的模型名（裸名 / publisher/model 复合名）
 * @return 命中目录；未命中时返回构造出的候选路径（可能不存在）；无法解析时为空
 */
std::filesystem::path resolve_model_dir(const std::string& models_dir_utf8,
                                        const std::string& model_name);

}  // namespace lingshu
