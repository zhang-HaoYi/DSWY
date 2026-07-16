/// @file quickjs_ng_context.cpp
/// @brief QuickJS-ng JS 引擎桥接实现

#ifdef MYLIB_PARSER_JS_ENABLED

#include <parser/html/quickjs_ng_context.h>
#include <iostream>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace parser::html {

static std::unordered_map<std::string, std::function<void()>> g_void_cbs;
static std::unordered_map<std::string, std::function<std::string()>> g_str_cbs;

/// 每个 runtime 注册一次 class
static std::unordered_set<JSRuntime*> g_registered_runtimes;
static JSClassID g_callback_class_id = 0;

static JSValue js_class_call(JSContext* ctx, JSValueConst func_obj,
                             JSValueConst this_val, int argc, JSValueConst* argv, int flags) {
    JSValue name_val = JS_GetPropertyStr(ctx, func_obj, "funcName");
    if (JS_IsUndefined(name_val) || JS_IsNull(name_val)) {
        JS_FreeValue(ctx, name_val);
        return JS_UNDEFINED;
    }
    const char* name = JS_ToCString(ctx, name_val);
    if (!name) { JS_FreeValue(ctx, name_val); return JS_UNDEFINED; }
    std::string func_name(name);
    JS_FreeCString(ctx, name);
    JS_FreeValue(ctx, name_val);

    auto it1 = g_void_cbs.find(func_name);
    if (it1 != g_void_cbs.end()) { it1->second(); return JS_UNDEFINED; }
    auto it2 = g_str_cbs.find(func_name);
    if (it2 != g_str_cbs.end()) { return JS_NewString(ctx, it2->second().c_str()); }
    return JS_UNDEFINED;
}

static void ensure_class_registered(JSRuntime* rt) {
    if (g_registered_runtimes.count(rt)) return;
    g_registered_runtimes.insert(rt);

    if (g_callback_class_id == 0) {
        JSClassDef def;
        memset(&def, 0, sizeof(def));
        def.class_name = "CppCallback";
        def.call = js_class_call;
        JS_NewClassID(rt, &g_callback_class_id);
        JS_NewClass(rt, g_callback_class_id, &def);
    } else {
        // 已有 class ID，只需在新 runtime 中注册
        JSClassDef def;
        memset(&def, 0, sizeof(def));
        def.class_name = "CppCallback";
        def.call = js_class_call;
        JS_NewClass(rt, g_callback_class_id, &def);
    }
}

static JSValue create_bound_function(JSContext* ctx, JSRuntime* rt, const std::string& name) {
    ensure_class_registered(rt);

    JSValue proto = JS_NewObjectClass(ctx, g_callback_class_id);
    JS_SetClassProto(ctx, g_callback_class_id, proto);

    JSValue obj = JS_NewObjectClass(ctx, g_callback_class_id);
    JS_SetPropertyStr(ctx, obj, "funcName", JS_NewString(ctx, name.c_str()));
    return obj;
}

quickjs_ng_context::quickjs_ng_context() {
    runtime_ = JS_NewRuntime();
    if (!runtime_) throw std::runtime_error("Failed to create QuickJS runtime");
    context_ = JS_NewContext(runtime_);
    if (!context_) {
        JS_FreeRuntime(runtime_);
        runtime_ = nullptr;
        throw std::runtime_error("Failed to create QuickJS context");
    }
}

quickjs_ng_context::~quickjs_ng_context() {
    if (context_) { JS_FreeContext(context_); context_ = nullptr; }
    if (runtime_) { JS_FreeRuntime(runtime_); runtime_ = nullptr; }
}

bool quickjs_ng_context::evaluate_script(const std::string& code) {
    if (!context_) return false;
    JSValue result = JS_Eval(context_, code.c_str(), code.size(), "<input>", JS_EVAL_TYPE_GLOBAL);
    bool success = !JS_IsException(result);
    if (!success) {
        JSValue exception = JS_GetException(context_);
        const char* msg = JS_ToCString(context_, exception);
        if (msg) { std::cerr << "JS Error: " << msg << std::endl; JS_FreeCString(context_, msg); }
        JS_FreeValue(context_, exception);
    }
    JS_FreeValue(context_, result);
    return success;
}

bool quickjs_ng_context::bind_function(const std::string& name, std::function<void()> callback) {
    if (!context_) return false;
    g_void_cbs[name] = std::move(callback);
    JSValue func = create_bound_function(context_, runtime_, name);
    JSValue global = JS_GetGlobalObject(context_);
    JS_SetPropertyStr(context_, global, name.c_str(), func);
    JS_FreeValue(context_, global);
    return true;
}

bool quickjs_ng_context::bind_function_str(const std::string& name, std::function<std::string()> callback) {
    if (!context_) return false;
    g_str_cbs[name] = std::move(callback);
    JSValue func = create_bound_function(context_, runtime_, name);
    JSValue global = JS_GetGlobalObject(context_);
    JS_SetPropertyStr(context_, global, name.c_str(), func);
    JS_FreeValue(context_, global);
    return true;
}

std::optional<std::string> quickjs_ng_context::get_global_string(const std::string& name) {
    if (!context_) return std::nullopt;
    JSValue global = JS_GetGlobalObject(context_);
    JSValue val = JS_GetPropertyStr(context_, global, name.c_str());
    JS_FreeValue(context_, global);
    if (JS_IsUndefined(val) || JS_IsNull(val)) { JS_FreeValue(context_, val); return std::nullopt; }
    const char* str = JS_ToCString(context_, val);
    if (str) {
        std::string result(str);
        JS_FreeCString(context_, str);
        JS_FreeValue(context_, val);
        return result;
    }
    JS_FreeValue(context_, val);
    return std::nullopt;
}

void quickjs_ng_context::execute_pending_jobs() {
    if (!context_) return;
    while (JS_ExecutePendingJob(JS_GetRuntime(context_), &context_) > 0) {}
}

} // namespace parser::html

#endif // MYLIB_PARSER_JS_ENABLED