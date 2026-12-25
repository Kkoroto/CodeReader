#include <ace/xcomponent/native_interface_xcomponent.h>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <napi/native_api.h>
#include <string>

#include "bridge/task_scheduler.h"
#include "git/git_service.h"
#include "parser/tree_sitter_engine.h"
#include "project/sandbox_persistence.h"
#include "render/code_display_canvas.h"
#include "search_nav/in_file_search.h"
#include "search_nav/nav_history.h"
#include "search_nav/project_text_search.h"
#include "semantic/semantic_service.h"
#include "text/document_buffer.h"
#include "text/preview_decoder.h"
#include "vfs/readonly_vfs.h"
#include "vfs/sandbox_importer.h"

namespace {

using codereader::bridge::CancelToken;
using codereader::bridge::ProgressEvent;
using codereader::bridge::TaskScheduler;
using codereader::git::GitService;
using codereader::parser::TreeSitterEngine;
using codereader::project::SandboxPersistence;
using codereader::render::CodeDisplayCanvasManager;
using codereader::render::ViewportEvent;
using codereader::search_nav::InFileSearchManager;
using codereader::search_nav::NavHistoryEntry;
using codereader::search_nav::NavHistoryManager;
using codereader::search_nav::ProjectTextSearch;
using codereader::semantic::SemanticService;
using codereader::text::DocumentBufferRegistry;
using codereader::text::PreviewDecoder;
using codereader::vfs::ReadOnlyVfs;
using codereader::vfs::SandboxImporter;

std::string GetStringArg(napi_env env, napi_value val) {
    if (!val) return "";
    napi_valuetype t = napi_undefined;
    if (napi_typeof(env, val, &t) != napi_ok || t != napi_string) {
        return "";
    }
    size_t len = 0;
    if (napi_get_value_string_utf8(env, val, nullptr, 0, &len) != napi_ok) {
        return "";
    }
    std::string out(len, '\0');
    if (len > 0) {
        napi_get_value_string_utf8(env, val, out.data(), len + 1, &len);
        out.resize(len);
    }
    return out;
}

bool GetBoolArg(napi_env env, napi_value val, bool default_val = false) {
    if (!val) return default_val;
    bool res = default_val;
    if (napi_get_value_bool(env, val, &res) != napi_ok) {
        return default_val;
    }
    return res;
}

uint64_t GetUint64Arg(napi_env env, napi_value val, uint64_t default_val = 0) {
    if (!val) return default_val;
    double d = 0.0;
    if (napi_get_value_double(env, val, &d) != napi_ok || std::isnan(d) || d <= 0.0) {
        return default_val;
    }
    return static_cast<uint64_t>(d);
}

uint32_t GetUint32Arg(napi_env env, napi_value val, uint32_t default_val = 0) {
    if (!val) return default_val;
    double d = 0.0;
    if (napi_get_value_double(env, val, &d) != napi_ok || std::isnan(d) || d <= 0.0) {
        return default_val;
    }
    return static_cast<uint32_t>(d);
}

double GetDoubleArg(napi_env env, napi_value val, double default_val = 0.0) {
    if (!val) return default_val;
    double d = default_val;
    if (napi_get_value_double(env, val, &d) != napi_ok || !std::isfinite(d)) {
        return default_val;
    }
    return d;
}

int32_t GetInt32Arg(napi_env env, napi_value val, int32_t default_val = -1) {
    if (!val) return default_val;
    double d = 0.0;
    if (napi_get_value_double(env, val, &d) != napi_ok || !std::isfinite(d)) {
        return default_val;
    }
    return static_cast<int32_t>(d);
}

int32_t ClampPaneId(int32_t raw_pane_id) {
    return (raw_pane_id == 1) ? 1 : 0;
}

int32_t GetOptionalPaneIdArg(
    napi_env env,
    size_t argc,
    napi_value* args,
    size_t arg_index,
    int32_t default_val = 0) {
    if (argc <= arg_index || !args[arg_index]) {
        return default_val;
    }
    napi_valuetype t = napi_undefined;
    if (napi_typeof(env, args[arg_index], &t) != napi_ok || t == napi_undefined || t == napi_null) {
        return default_val;
    }
    int32_t val = GetInt32Arg(env, args[arg_index], default_val);
    if (default_val < 0 && val < 0) {
        return -1;
    }
    return ClampPaneId(val);
}

napi_value MakeUtf8String(napi_env env, const std::string& s) {
    napi_value v = nullptr;
    napi_create_string_utf8(env, s.c_str(), s.size(), &v);
    return v;
}

napi_value MakeBool(napi_env env, bool b) {
    napi_value v = nullptr;
    napi_get_boolean(env, b, &v);
    return v;
}

napi_value MakeInt64(napi_env env, int64_t n) {
    napi_value v = nullptr;
    napi_create_int64(env, n, &v);
    return v;
}

napi_value MakeUndefined(napi_env env) {
    napi_value v = nullptr;
    napi_get_undefined(env, &v);
    return v;
}

// ----------------------------------------------------------------------------
// Global Progress Threadsafe Callback (registerProgressCallback)
// ----------------------------------------------------------------------------
std::mutex g_progress_mu;
napi_threadsafe_function g_progress_tsfn = nullptr;

void CallJsStringCallback(napi_env env, napi_value js_cb, void*, void* data) {
    auto* payload = static_cast<std::string*>(data);
    if (env && js_cb && payload) {
        napi_value arg = MakeUtf8String(env, *payload);
        napi_value undef = MakeUndefined(env);
        napi_call_function(env, undef, js_cb, 1, &arg, nullptr);
    }
    delete payload;
}

void EmitProgressToJs(const ProgressEvent& ev) {
    std::lock_guard<std::mutex> lk(g_progress_mu);
    if (!g_progress_tsfn) return;
    auto* payload = new std::string(ev.ToJson());
    if (napi_call_threadsafe_function(g_progress_tsfn, payload, napi_tsfn_nonblocking) != napi_ok) {
        delete payload;
    }
}

// ----------------------------------------------------------------------------
// Global Viewport Event Threadsafe Callback (registerViewportEventCallback)
// ----------------------------------------------------------------------------
std::mutex g_viewport_ev_mu;
napi_threadsafe_function g_viewport_ev_tsfn = nullptr;

void EmitViewportEventToJs(const ViewportEvent& ev) {
    std::lock_guard<std::mutex> lk(g_viewport_ev_mu);
    if (!g_viewport_ev_tsfn) return;
    auto* payload = new std::string(ev.ToJson());
    if (napi_call_threadsafe_function(g_viewport_ev_tsfn, payload, napi_tsfn_nonblocking) != napi_ok) {
        delete payload;
    }
}

// ----------------------------------------------------------------------------
// Custom Thread-Pool Async Promise Helper
// ----------------------------------------------------------------------------
struct AsyncStringTaskCtx {
    napi_deferred deferred = nullptr;
    napi_threadsafe_function tsfn = nullptr;
    std::string result_json;
};

void ResolveAsyncStringTask(napi_env env, napi_value, void*, void* data) {
    auto* ctx = static_cast<AsyncStringTaskCtx*>(data);
    if (env && ctx && ctx->deferred) {
        napi_resolve_deferred(env, ctx->deferred, MakeUtf8String(env, ctx->result_json));
    }
    if (ctx) {
        if (ctx->tsfn) {
            napi_release_threadsafe_function(ctx->tsfn, napi_tsfn_release);
            ctx->tsfn = nullptr;
        }
        delete ctx;
    }
}

void CompleteAsyncTaskOnWorker(AsyncStringTaskCtx* ctx, std::string json_result) {
    ctx->result_json = std::move(json_result);
    if (napi_call_threadsafe_function(ctx->tsfn, ctx, napi_tsfn_blocking) != napi_ok) {
        napi_release_threadsafe_function(ctx->tsfn, napi_tsfn_release);
        delete ctx;
    }
}

template <typename Fn>
napi_value EnqueueStringPromise(
    napi_env env,
    const char* resource_name,
    bool high_priority_interactive,
    Fn&& work_fn) {
    auto* ctx = new AsyncStringTaskCtx();
    napi_value promise = nullptr;
    if (napi_create_promise(env, &ctx->deferred, &promise) != napi_ok) {
        delete ctx;
        return nullptr;
    }
    napi_value res_name = MakeUtf8String(env, resource_name);
    if (napi_create_threadsafe_function(
            env, nullptr, nullptr, res_name, 0, 1, nullptr, nullptr, nullptr,
            ResolveAsyncStringTask, &ctx->tsfn) != napi_ok) {
        napi_resolve_deferred(env, ctx->deferred, MakeUtf8String(env, "{\"ok\":false}"));
        delete ctx;
        return promise;
    }

    auto task_wrapper = [ctx, fn = std::forward<Fn>(work_fn)]() mutable {
        CompleteAsyncTaskOnWorker(ctx, fn());
    };

    if (high_priority_interactive) {
        TaskScheduler::Instance().SubmitInteractive(std::move(task_wrapper));
    } else {
        TaskScheduler::Instance().SubmitBackground(std::move(task_wrapper));
    }
    return promise;
}

// ----------------------------------------------------------------------------
// M1 NAPI Functions
// ----------------------------------------------------------------------------
napi_value NapiInitSandboxAndCleanOrphans(napi_env env, napi_callback_info info) {
    size_t argc = 3;
    napi_value args[3] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string files_dir = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string cache_dir = argc >= 2 ? GetStringArg(env, args[1]) : "";
    std::string temp_dir = argc >= 3 ? GetStringArg(env, args[2]) : "";
    auto res = SandboxPersistence::InitSandboxAndCleanOrphans(files_dir, cache_dir, temp_dir);
    return MakeUtf8String(env, res.ToJson());
}

napi_value NapiGetSandboxStorageStats(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string files_dir = argc >= 1 ? GetStringArg(env, args[0]) : "";
    auto stats = SandboxPersistence::GetSandboxStorageStats(files_dir);
    return MakeUtf8String(env, stats.ToJson());
}

napi_value NapiDeleteSandboxProjectCopy(napi_env env, napi_callback_info info) {
    size_t argc = 3;
    napi_value args[3] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string files_dir = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string folder_name = argc >= 2 ? GetStringArg(env, args[1]) : "";
    std::string project_id = argc >= 3 ? GetStringArg(env, args[2]) : "";
    bool ok = SandboxPersistence::DeleteSandboxProjectCopy(files_dir, folder_name, project_id);
    return MakeBool(env, ok);
}

napi_value NapiClearProjectIndexCache(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string files_dir = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string project_id = argc >= 2 ? GetStringArg(env, args[1]) : "";
    bool ok = SandboxPersistence::ClearProjectIndexCache(files_dir, project_id);
    return MakeBool(env, ok);
}

napi_value NapiClearAllOrphanCaches(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string files_dir = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string active_ids_json = argc >= 2 ? GetStringArg(env, args[1]) : "[]";
    int64_t removed = SandboxPersistence::ClearAllOrphanCaches(files_dir, active_ids_json);
    return MakeInt64(env, removed);
}

napi_value NapiCheckSandboxProjectConflict(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string files_dir = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string base_name = argc >= 2 ? GetStringArg(env, args[1]) : "";
    auto res = SandboxPersistence::CheckSandboxProjectConflict(files_dir, base_name);
    return MakeUtf8String(env, res.ToJson());
}

napi_value NapiRegisterProgressCallback(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    napi_threadsafe_function new_tsfn = nullptr;
    if (argc >= 1 && args[0]) {
        napi_valuetype t = napi_undefined;
        if (napi_typeof(env, args[0], &t) == napi_ok && t == napi_function) {
            napi_value res_name = MakeUtf8String(env, "CodeReaderProgressCB");
            napi_create_threadsafe_function(
                env, args[0], nullptr, res_name, 0, 1, nullptr, nullptr, nullptr,
                CallJsStringCallback, &new_tsfn);
        }
    }

    napi_threadsafe_function old_tsfn = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_progress_mu);
        old_tsfn = g_progress_tsfn;
        g_progress_tsfn = new_tsfn;
    }
    if (old_tsfn) {
        napi_release_threadsafe_function(old_tsfn, napi_tsfn_release);
    }

    return MakeUndefined(env);
}

napi_value NapiCancelBackgroundTask(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string task_id = argc >= 1 ? GetStringArg(env, args[0]) : "";
    bool cancelled = TaskScheduler::Instance().CancelRegistry().Cancel(task_id);
    return MakeBool(env, cancelled);
}

napi_value NapiStartDirectoryCopyToSandbox(napi_env env, napi_callback_info info) {
    size_t argc = 6;
    napi_value args[6] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string task_id = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string src_dir = argc >= 2 ? GetStringArg(env, args[1]) : "";
    std::string files_dir = argc >= 3 ? GetStringArg(env, args[2]) : "";
    std::string target_name = argc >= 4 ? GetStringArg(env, args[3]) : "";
    uint64_t max_bytes = argc >= 5 ? GetUint64Arg(env, args[4], 500ULL * 1024ULL * 1024ULL)
                                   : (500ULL * 1024ULL * 1024ULL);
    bool skip_dot_git = argc >= 6 ? GetBoolArg(env, args[5], false) : false;

    CancelToken token = TaskScheduler::Instance().CancelRegistry().Register(task_id);
    return EnqueueStringPromise(
        env, "StartDirectoryCopyToSandbox", false,
        [task_id, src_dir, files_dir, target_name, max_bytes, skip_dot_git, token]() {
            auto res = SandboxImporter::CopyDirectoryToSandbox(
                task_id, src_dir, files_dir, target_name, max_bytes, token, EmitProgressToJs,
                codereader::vfs::kDefaultMinFreeDiskBytes, skip_dot_git);
            TaskScheduler::Instance().CancelRegistry().Unregister(task_id, token);
            return res.ToJson();
        });
}

napi_value NapiStartZipExtractToSandbox(napi_env env, napi_callback_info info) {
    size_t argc = 6;
    napi_value args[6] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string task_id = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string zip_path = argc >= 2 ? GetStringArg(env, args[1]) : "";
    std::string files_dir = argc >= 3 ? GetStringArg(env, args[2]) : "";
    std::string target_name = argc >= 4 ? GetStringArg(env, args[3]) : "";
    bool overwrite = argc >= 5 ? GetBoolArg(env, args[4], false) : false;
    uint64_t max_bytes = argc >= 6 ? GetUint64Arg(env, args[5], 500ULL * 1024ULL * 1024ULL)
                                   : (500ULL * 1024ULL * 1024ULL);

    CancelToken token = TaskScheduler::Instance().CancelRegistry().Register(task_id);
    return EnqueueStringPromise(
        env, "StartZipExtractToSandbox", false,
        [task_id, zip_path, files_dir, target_name, overwrite, max_bytes, token]() {
            auto res = SandboxImporter::ExtractZipToSandbox(
                task_id, zip_path, files_dir, target_name, overwrite, max_bytes, token, EmitProgressToJs);
            TaskScheduler::Instance().CancelRegistry().Unregister(task_id, token);
            return res.ToJson();
        });
}

napi_value NapiListDirectoryZeroExclusion(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string root_path = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string rel_dir_path = argc >= 2 ? GetStringArg(env, args[1]) : "";

    return EnqueueStringPromise(
        env, "ListDirectoryZeroExclusion", true,
        [root_path, rel_dir_path]() {
            return ReadOnlyVfs::ListDirectoryZeroExclusion(root_path, rel_dir_path).ToJson();
        });
}

napi_value NapiStatFileReadOnly(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string root_path = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string rel_file_path = argc >= 2 ? GetStringArg(env, args[1]) : "";
    return MakeUtf8String(env, ReadOnlyVfs::StatFileReadOnly(root_path, rel_file_path).ToJson());
}

napi_value NapiReadPreviewTextReadOnly(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string full_file_path = argc >= 1 ? GetStringArg(env, args[0]) : "";
    uint64_t max_preview_bytes = argc >= 2
                                     ? GetUint64Arg(env, args[1], codereader::text::kDefaultMaxPreviewBytes)
                                     : codereader::text::kDefaultMaxPreviewBytes;

    return EnqueueStringPromise(
        env, "ReadPreviewTextReadOnly", true,
        [full_file_path, max_preview_bytes]() {
            return PreviewDecoder::ReadPreviewTextReadOnly(full_file_path, max_preview_bytes).ToJson();
        });
}

napi_value NapiLoadProjectsRegistry(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string files_dir = argc >= 1 ? GetStringArg(env, args[0]) : "";
    return MakeUtf8String(env, SandboxPersistence::LoadProjectsRegistry(files_dir));
}

napi_value NapiSaveProjectsRegistry(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string files_dir = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string registry_json = argc >= 2 ? GetStringArg(env, args[1]) : "";
    return MakeBool(env, SandboxPersistence::SaveProjectsRegistry(files_dir, registry_json));
}

napi_value NapiLoadProjectSession(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string files_dir = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string project_id = argc >= 2 ? GetStringArg(env, args[1]) : "";
    return MakeUtf8String(env, SandboxPersistence::LoadProjectSession(files_dir, project_id));
}

napi_value NapiSaveProjectSession(napi_env env, napi_callback_info info) {
    size_t argc = 3;
    napi_value args[3] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string files_dir = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string project_id = argc >= 2 ? GetStringArg(env, args[1]) : "";
    std::string session_json = argc >= 3 ? GetStringArg(env, args[2]) : "";
    return MakeBool(env, SandboxPersistence::SaveProjectSession(files_dir, project_id, session_json));
}

// ----------------------------------------------------------------------------
// M2 NAPI Functions: DocumentBuffer, Viewport, Selection & In-File Search
// ----------------------------------------------------------------------------
napi_value NapiOpenDocumentBuffer(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string doc_key = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string full_file_path = argc >= 2 ? GetStringArg(env, args[1]) : "";

    return EnqueueStringPromise(
        env, "OpenDocumentBuffer", true,
        [doc_key, full_file_path]() {
            auto old_doc = DocumentBufferRegistry::Instance().GetDocument(doc_key);
            if (old_doc) {
                CodeDisplayCanvasManager::Instance().InvalidateDocumentEpoch(old_doc->DocEpoch());
            }
            auto res = DocumentBufferRegistry::Instance().OpenDocument(doc_key, full_file_path);
            return res.ToJson();
        });
}

napi_value NapiCloseDocumentBuffer(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string doc_key = argc >= 1 ? GetStringArg(env, args[0]) : "";

    auto old_doc = DocumentBufferRegistry::Instance().GetDocument(doc_key);
    if (old_doc) {
        CodeDisplayCanvasManager::Instance().InvalidateDocumentEpoch(old_doc->DocEpoch());
    }
    bool closed = DocumentBufferRegistry::Instance().CloseDocument(doc_key);
    InFileSearchManager::Instance().ClearSearch(doc_key);
    CodeDisplayCanvasManager::Instance().ClearFoldStateForDoc(doc_key);
    CodeDisplayCanvasManager::Instance().ClearGitGutterMarkersForDoc(doc_key);
    return MakeBool(env, closed);
}

napi_value NapiClearDocumentBuffersByPrefix(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string prefix = argc >= 1 ? GetStringArg(env, args[0]) : "";

    auto keys = DocumentBufferRegistry::Instance().KeysWithPrefix(prefix);
    for (const auto& key : keys) {
        auto old_doc = DocumentBufferRegistry::Instance().GetDocument(key);
        if (old_doc) {
            CodeDisplayCanvasManager::Instance().InvalidateDocumentEpoch(old_doc->DocEpoch());
        }
    }
    uint32_t removed = DocumentBufferRegistry::Instance().ClearByPrefix(prefix);
    InFileSearchManager::Instance().ClearByPrefix(prefix);
    CodeDisplayCanvasManager::Instance().ClearFoldStateByPrefix(prefix);
    CodeDisplayCanvasManager::Instance().ClearGitGutterMarkersByPrefix(prefix);
    return MakeInt64(env, static_cast<int64_t>(removed));
}

napi_value NapiRegisterViewportEventCallback(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    napi_threadsafe_function new_tsfn = nullptr;
    if (argc >= 1 && args[0]) {
        napi_valuetype t = napi_undefined;
        if (napi_typeof(env, args[0], &t) == napi_ok && t == napi_function) {
            napi_value res_name = MakeUtf8String(env, "CodeReaderViewportEventCB");
            napi_create_threadsafe_function(
                env, args[0], nullptr, res_name, 0, 1, nullptr, nullptr, nullptr,
                CallJsStringCallback, &new_tsfn);
        }
    }

    napi_threadsafe_function old_tsfn = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_viewport_ev_mu);
        old_tsfn = g_viewport_ev_tsfn;
        g_viewport_ev_tsfn = new_tsfn;
    }
    if (old_tsfn) {
        napi_release_threadsafe_function(old_tsfn, napi_tsfn_release);
    }

    CodeDisplayCanvasManager::Instance().SetEventCallback(
        new_tsfn ? std::function<void(const ViewportEvent&)>(EmitViewportEventToJs)
                 : std::function<void(const ViewportEvent&)>{});

    return MakeUndefined(env);
}

napi_value NapiBindViewportDocument(napi_env env, napi_callback_info info) {
    size_t argc = 10;
    napi_value args[10] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string doc_key = argc >= 1 ? GetStringArg(env, args[0]) : "";
    uint32_t top_line = argc >= 2 ? GetUint32Arg(env, args[1], 1) : 1;
    double top_sub_px = argc >= 3 ? GetDoubleArg(env, args[2], 0.0) : 0.0;
    double scroll_x_px = argc >= 4 ? GetDoubleArg(env, args[3], 0.0) : 0.0;
    uint32_t active_line = argc >= 5 ? GetUint32Arg(env, args[4], 1) : 1;
    bool soft_wrap = argc >= 6 ? GetBoolArg(env, args[5], false) : false;
    double font_size_fp = argc >= 7 ? GetDoubleArg(env, args[6], 14.0) : 14.0;
    bool is_dark_theme = argc >= 8 ? GetBoolArg(env, args[7], true) : true;
    double density = argc >= 9 ? GetDoubleArg(env, args[8], 3.0) : 3.0;
    int32_t pane_id = GetOptionalPaneIdArg(env, argc, args, 9, 0);

    return MakeUtf8String(
        env,
        CodeDisplayCanvasManager::Instance().GetByPaneId(pane_id).BindDocument(
            doc_key, top_line, top_sub_px, scroll_x_px, active_line,
            soft_wrap, font_size_fp, is_dark_theme, density));
}

napi_value NapiSetViewportConfig(napi_env env, napi_callback_info info) {
    size_t argc = 5;
    napi_value args[5] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    bool soft_wrap = argc >= 1 ? GetBoolArg(env, args[0], false) : false;
    double font_size_fp = argc >= 2 ? GetDoubleArg(env, args[1], 14.0) : 14.0;
    bool is_dark_theme = argc >= 3 ? GetBoolArg(env, args[2], true) : true;
    double density = argc >= 4 ? GetDoubleArg(env, args[3], 3.0) : 3.0;
    int32_t pane_id = GetOptionalPaneIdArg(env, argc, args, 4, 0);

    return MakeUtf8String(
        env,
        CodeDisplayCanvasManager::Instance().GetByPaneId(pane_id).SetConfig(
            soft_wrap, font_size_fp, is_dark_theme, density));
}

napi_value NapiScrollViewportByDelta(napi_env env, napi_callback_info info) {
    size_t argc = 3;
    napi_value args[3] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    double delta_x = argc >= 1 ? GetDoubleArg(env, args[0], 0.0) : 0.0;
    double delta_y = argc >= 2 ? GetDoubleArg(env, args[1], 0.0) : 0.0;
    int32_t pane_id = GetOptionalPaneIdArg(env, argc, args, 2, 0);

    return MakeUtf8String(
        env,
        CodeDisplayCanvasManager::Instance().GetByPaneId(pane_id).ScrollByDelta(delta_x, delta_y));
}

napi_value NapiViewportGotoLine(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    uint32_t line_1based = argc >= 1 ? GetUint32Arg(env, args[0], 1) : 1;
    int32_t pane_id = GetOptionalPaneIdArg(env, argc, args, 1, 0);
    return MakeUtf8String(
        env,
        CodeDisplayCanvasManager::Instance().GetByPaneId(pane_id).GotoLine(line_1based));
}

napi_value NapiGetViewportSelectionText(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    int32_t pane_id = GetOptionalPaneIdArg(env, argc, args, 0, 0);
    return MakeUtf8String(env, CodeDisplayCanvasManager::Instance().GetByPaneId(pane_id).GetSelectionText());
}

napi_value NapiClearViewportSelection(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    int32_t pane_id = GetOptionalPaneIdArg(env, argc, args, 0, 0);
    CodeDisplayCanvasManager::Instance().GetByPaneId(pane_id).ClearSelection();
    return MakeUndefined(env);
}

napi_value NapiSearchInActiveDocument(napi_env env, napi_callback_info info) {
    size_t argc = 4;
    napi_value args[4] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string doc_key = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string query = argc >= 2 ? GetStringArg(env, args[1]) : "";
    bool case_sensitive = argc >= 3 ? GetBoolArg(env, args[2], true) : true;
    int32_t preferred_pane_id = GetOptionalPaneIdArg(env, argc, args, 3, -1);

    return EnqueueStringPromise(
        env, "SearchInActiveDocument", true,
        [doc_key, query, case_sensitive, preferred_pane_id]() {
            auto doc = DocumentBufferRegistry::Instance().GetDocument(doc_key);
            auto res = InFileSearchManager::Instance().Search(doc, doc_key, query, case_sensitive);
            if (res.has_active_match) {
                CodeDisplayCanvasManager::Instance().CenterMatchIfCurrent(
                    doc_key,
                    res.active_match.line_idx,
                    res.active_match.start_char_col,
                    res.active_match.end_char_col,
                    preferred_pane_id);
            } else {
                CodeDisplayCanvasManager::Instance().RefreshIfCurrent(doc_key);
            }
            return res.ToJson();
        });
}

napi_value NapiStepInFileSearchMatch(napi_env env, napi_callback_info info) {
    size_t argc = 3;
    napi_value args[3] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string doc_key = argc >= 1 ? GetStringArg(env, args[0]) : "";
    bool forward = argc >= 2 ? GetBoolArg(env, args[1], true) : true;
    int32_t preferred_pane_id = GetOptionalPaneIdArg(env, argc, args, 2, -1);

    auto res = InFileSearchManager::Instance().StepMatch(doc_key, forward);
    if (res.has_active_match) {
        CodeDisplayCanvasManager::Instance().CenterMatchIfCurrent(
            doc_key,
            res.active_match.line_idx,
            res.active_match.start_char_col,
            res.active_match.end_char_col,
            preferred_pane_id);
    }
    return MakeUtf8String(env, res.ToJson());
}

napi_value NapiClearInFileSearch(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string doc_key = argc >= 1 ? GetStringArg(env, args[0]) : "";
    InFileSearchManager::Instance().ClearSearch(doc_key);
    CodeDisplayCanvasManager::Instance().RefreshIfCurrent(doc_key);
    return MakeUndefined(env);
}

// ----------------------------------------------------------------------------
// M3 NAPI Functions: Tree-sitter Syntax/Outline, Folding, Project Search & NavHistory
// ----------------------------------------------------------------------------
napi_value NapiParseDocumentStructure(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string doc_key = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string file_name_or_rel = argc >= 2 ? GetStringArg(env, args[1]) : "";

    return EnqueueStringPromise(
        env, "ParseDocumentStructure", true,
        [doc_key, file_name_or_rel]() {
            auto doc = DocumentBufferRegistry::Instance().GetDocument(doc_key);
            auto res = TreeSitterEngine::ParseDocument(doc, doc_key, file_name_or_rel);
            if (res.ok && !res.skipped_lite_mode) {
                CodeDisplayCanvasManager::Instance().NotifySyntaxUpdated(doc_key);
            }
            return res.ToJson();
        });
}

napi_value NapiToggleViewportFoldAtLine(napi_env env, napi_callback_info info) {
    size_t argc = 3;
    napi_value args[3] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string doc_key = argc >= 1 ? GetStringArg(env, args[0]) : "";
    uint32_t start_line = argc >= 2 ? GetUint32Arg(env, args[1], 1) : 1;
    int32_t pane_id = GetOptionalPaneIdArg(env, argc, args, 2, 0);
    return MakeUtf8String(
        env,
        CodeDisplayCanvasManager::Instance().GetByPaneId(pane_id).ToggleFoldAtLine(doc_key, start_line));
}

napi_value NapiSetViewportCollapsedRanges(napi_env env, napi_callback_info info) {
    size_t argc = 3;
    napi_value args[3] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string doc_key = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string ranges_json = argc >= 2 ? GetStringArg(env, args[1]) : "[]";
    int32_t pane_id = GetOptionalPaneIdArg(env, argc, args, 2, 0);
    return MakeUtf8String(
        env,
        CodeDisplayCanvasManager::Instance().GetByPaneId(pane_id).SetCollapsedRanges(doc_key, ranges_json));
}

napi_value NapiExpandOrCollapseAllFolds(napi_env env, napi_callback_info info) {
    size_t argc = 3;
    napi_value args[3] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string doc_key = argc >= 1 ? GetStringArg(env, args[0]) : "";
    bool collapse_all = argc >= 2 ? GetBoolArg(env, args[1], false) : false;
    int32_t pane_id = GetOptionalPaneIdArg(env, argc, args, 2, 0);
    return MakeUtf8String(
        env,
        CodeDisplayCanvasManager::Instance().GetByPaneId(pane_id).ExpandOrCollapseAll(doc_key, collapse_all));
}

napi_value NapiStartProjectTextSearch(napi_env env, napi_callback_info info) {
    size_t argc = 6;
    napi_value args[6] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string task_id = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string root_path = argc >= 2 ? GetStringArg(env, args[1]) : "";
    std::string query = argc >= 3 ? GetStringArg(env, args[2]) : "";
    bool case_sensitive = argc >= 4 ? GetBoolArg(env, args[3], true) : true;
    std::string sub_dir_override = argc >= 5 ? GetStringArg(env, args[4]) : "";
    uint32_t max_results = argc >= 6 ? GetUint32Arg(env, args[5], ProjectTextSearch::kDefaultMaxResults)
                                   : ProjectTextSearch::kDefaultMaxResults;

    CancelToken token = TaskScheduler::Instance().CancelRegistry().Register(task_id);
    return EnqueueStringPromise(
        env, "StartProjectTextSearch", false,
        [task_id, root_path, query, case_sensitive, sub_dir_override, max_results, token]() {
            auto res = ProjectTextSearch::SearchProject(
                task_id, root_path, query, case_sensitive, sub_dir_override,
                max_results, token, EmitProgressToJs);
            TaskScheduler::Instance().CancelRegistry().Unregister(task_id, token);
            return res.ToJson();
        });
}

napi_value NapiNavHistoryReset(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string project_id = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string history_json = argc >= 2 ? GetStringArg(env, args[1]) : "";
    return MakeUtf8String(env, NavHistoryManager::Instance().Reset(project_id, history_json));
}

napi_value NapiNavHistoryRecordJump(napi_env env, napi_callback_info info) {
    size_t argc = 10;
    napi_value args[10] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    NavHistoryEntry from;
    from.rel_path = argc >= 1 ? GetStringArg(env, args[0]) : "";
    from.line = argc >= 2 ? GetUint32Arg(env, args[1], 1) : 1;
    from.col = argc >= 3 ? GetUint32Arg(env, args[2], 0) : 0;
    from.top_line = argc >= 4 ? GetUint32Arg(env, args[3], 1) : 1;
    from.top_line_sub_px = argc >= 5 ? GetDoubleArg(env, args[4], 0.0) : 0.0;

    NavHistoryEntry to;
    to.rel_path = argc >= 6 ? GetStringArg(env, args[5]) : "";
    to.line = argc >= 7 ? GetUint32Arg(env, args[6], 1) : 1;
    to.col = argc >= 8 ? GetUint32Arg(env, args[7], 0) : 0;
    to.top_line = argc >= 9 ? GetUint32Arg(env, args[8], 1) : 1;
    to.top_line_sub_px = argc >= 10 ? GetDoubleArg(env, args[9], 0.0) : 0.0;

    return MakeUtf8String(env, NavHistoryManager::Instance().RecordJump(from, to));
}

napi_value NapiNavHistoryGoBack(napi_env env, napi_callback_info) {
    return MakeUtf8String(env, NavHistoryManager::Instance().GoBack());
}

napi_value NapiNavHistoryGoForward(napi_env env, napi_callback_info) {
    return MakeUtf8String(env, NavHistoryManager::Instance().GoForward());
}

napi_value NapiNavHistoryJumpToIndex(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    int32_t idx = argc >= 1 ? GetInt32Arg(env, args[0], -1) : -1;
    return MakeUtf8String(env, NavHistoryManager::Instance().JumpToIndex(idx));
}

napi_value NapiNavHistoryGetSnapshot(napi_env env, napi_callback_info) {
    return MakeUtf8String(env, NavHistoryManager::Instance().GetSnapshot());
}

// ----------------------------------------------------------------------------
// M4 NAPI Functions: SQLite Semantic Index, Symbol Search & L3 Navigation
// ----------------------------------------------------------------------------
napi_value NapiStartProjectSemanticIndex(napi_env env, napi_callback_info info) {
    size_t argc = 5;
    napi_value args[5] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string task_id = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string project_id = argc >= 2 ? GetStringArg(env, args[1]) : "";
    std::string root_path = argc >= 3 ? GetStringArg(env, args[2]) : "";
    std::string files_dir = argc >= 4 ? GetStringArg(env, args[3]) : "";
    bool force_rebuild = argc >= 5 ? GetBoolArg(env, args[4], false) : false;

    CancelToken token = TaskScheduler::Instance().CancelRegistry().Register(task_id);
    return EnqueueStringPromise(
        env, "StartProjectSemanticIndex", false,
        [task_id, project_id, root_path, files_dir, force_rebuild, token]() {
            auto res = SemanticService::Instance().StartProjectSemanticIndex(
                task_id, project_id, root_path, files_dir, force_rebuild, token, EmitProgressToJs);
            TaskScheduler::Instance().CancelRegistry().Unregister(task_id, token);
            return res.ToJson();
        });
}

napi_value NapiReindexSingleModifiedFile(napi_env env, napi_callback_info info) {
    size_t argc = 4;
    napi_value args[4] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string project_id = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string root_path = argc >= 2 ? GetStringArg(env, args[1]) : "";
    std::string rel_file_path = argc >= 3 ? GetStringArg(env, args[2]) : "";
    std::string files_dir = argc >= 4 ? GetStringArg(env, args[3]) : "";

    return EnqueueStringPromise(
        env, "ReindexSingleModifiedFile", false,
        [project_id, root_path, rel_file_path, files_dir]() {
            return SemanticService::Instance()
                .ReindexSingleModifiedFile(project_id, root_path, rel_file_path, files_dir)
                .ToJson();
        });
}

napi_value NapiGetProjectIndexStatus(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string project_id = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string files_dir = argc >= 2 ? GetStringArg(env, args[1]) : "";
    return MakeUtf8String(
        env, SemanticService::Instance().GetProjectIndexStatus(project_id, files_dir).ToJson());
}

napi_value NapiSearchProjectSymbols(napi_env env, napi_callback_info info) {
    size_t argc = 5;
    napi_value args[5] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string project_id = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string files_dir = argc >= 2 ? GetStringArg(env, args[1]) : "";
    std::string query = argc >= 3 ? GetStringArg(env, args[2]) : "";
    bool case_sensitive = argc >= 4 ? GetBoolArg(env, args[3], false) : false;
    uint32_t max_results = argc >= 5 ? GetUint32Arg(env, args[4], 200) : 200;

    return EnqueueStringPromise(
        env, "SearchProjectSymbols", true,
        [project_id, files_dir, query, case_sensitive, max_results]() {
            return SemanticService::Instance()
                .SearchProjectSymbols(project_id, files_dir, query, case_sensitive, max_results)
                .ToJson();
        });
}

napi_value NapiQuerySemanticDefinition(napi_env env, napi_callback_info info) {
    size_t argc = 6;
    napi_value args[6] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string project_id = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string root_path = argc >= 2 ? GetStringArg(env, args[1]) : "";
    std::string files_dir = argc >= 3 ? GetStringArg(env, args[2]) : "";
    std::string rel_file_path = argc >= 4 ? GetStringArg(env, args[3]) : "";
    uint32_t line_1based = argc >= 5 ? GetUint32Arg(env, args[4], 1) : 1;
    uint32_t char_col_0based = argc >= 6 ? GetUint32Arg(env, args[5], 0) : 0;

    return EnqueueStringPromise(
        env, "QuerySemanticDefinition", true,
        [project_id, root_path, files_dir, rel_file_path, line_1based, char_col_0based]() {
            return SemanticService::Instance()
                .QuerySemanticDefinition(
                    project_id, root_path, files_dir, rel_file_path, line_1based, char_col_0based)
                .ToJson();
        });
}

napi_value NapiQuerySemanticImplementation(napi_env env, napi_callback_info info) {
    size_t argc = 6;
    napi_value args[6] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string project_id = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string root_path = argc >= 2 ? GetStringArg(env, args[1]) : "";
    std::string files_dir = argc >= 3 ? GetStringArg(env, args[2]) : "";
    std::string rel_file_path = argc >= 4 ? GetStringArg(env, args[3]) : "";
    uint32_t line_1based = argc >= 5 ? GetUint32Arg(env, args[4], 1) : 1;
    uint32_t char_col_0based = argc >= 6 ? GetUint32Arg(env, args[5], 0) : 0;

    return EnqueueStringPromise(
        env, "QuerySemanticImplementation", true,
        [project_id, root_path, files_dir, rel_file_path, line_1based, char_col_0based]() {
            return SemanticService::Instance()
                .QuerySemanticImplementation(
                    project_id, root_path, files_dir, rel_file_path, line_1based, char_col_0based)
                .ToJson();
        });
}

napi_value NapiQuerySemanticReferences(napi_env env, napi_callback_info info) {
    size_t argc = 6;
    napi_value args[6] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string project_id = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string root_path = argc >= 2 ? GetStringArg(env, args[1]) : "";
    std::string files_dir = argc >= 3 ? GetStringArg(env, args[2]) : "";
    std::string rel_file_path = argc >= 4 ? GetStringArg(env, args[3]) : "";
    uint32_t line_1based = argc >= 5 ? GetUint32Arg(env, args[4], 1) : 1;
    uint32_t char_col_0based = argc >= 6 ? GetUint32Arg(env, args[5], 0) : 0;

    return EnqueueStringPromise(
        env, "QuerySemanticReferences", true,
        [project_id, root_path, files_dir, rel_file_path, line_1based, char_col_0based]() {
            return SemanticService::Instance()
                .QuerySemanticReferences(
                    project_id, root_path, files_dir, rel_file_path, line_1based, char_col_0based)
                .ToJson();
        });
}

// ----------------------------------------------------------------------------
// Phase 1 Git NAPI Functions: 2-Phase .git Sandbox Copy, Offline Git Queries & Gutter Markers
// ----------------------------------------------------------------------------
napi_value NapiMeasureDotGitDirectory(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string root_path = argc >= 1 ? GetStringArg(env, args[0]) : "";
    uint64_t early_stop_bytes = argc >= 2 ? GetUint64Arg(env, args[1], 0) : 0;

    return EnqueueStringPromise(
        env, "MeasureDotGitDirectory", true,
        [root_path, early_stop_bytes]() {
            return GitService::MeasureDotGitDirectory(root_path, early_stop_bytes).ToJson();
        });
}

napi_value NapiCopyDotGitIntoSandboxProject(napi_env env, napi_callback_info info) {
    size_t argc = 5;
    napi_value args[5] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string task_id = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string src_dir_path = argc >= 2 ? GetStringArg(env, args[1]) : "";
    std::string target_project_path = argc >= 3 ? GetStringArg(env, args[2]) : "";
    uint64_t max_total_bytes = argc >= 4 ? GetUint64Arg(env, args[3], 0) : (500ULL * 1024ULL * 1024ULL);
    uint64_t existing_bytes = argc >= 5 ? GetUint64Arg(env, args[4], 0) : 0;

    CancelToken token = TaskScheduler::Instance().CancelRegistry().Register(task_id);
    return EnqueueStringPromise(
        env, "CopyDotGitIntoSandboxProject", false,
        [task_id, src_dir_path, target_project_path, max_total_bytes, existing_bytes, token]() {
            auto res = SandboxImporter::CopyDotGitIntoSandboxProject(
                task_id, src_dir_path, target_project_path, max_total_bytes, existing_bytes,
                token, EmitProgressToJs);
            TaskScheduler::Instance().CancelRegistry().Unregister(task_id, token);
            return res.ToJson();
        });
}

napi_value NapiGitIsRuntimeAvailable(napi_env env, napi_callback_info) {
    return MakeBool(env, GitService::Instance().IsRuntimeAvailable());
}

napi_value NapiGitInspectRepo(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string root_path = argc >= 1 ? GetStringArg(env, args[0]) : "";

    return EnqueueStringPromise(
        env, "GitInspectRepo", true,
        [root_path]() {
            return GitService::Instance().InspectRepo(root_path);
        });
}

napi_value NapiGitListCommits(napi_env env, napi_callback_info info) {
    size_t argc = 5;
    napi_value args[5] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string root_path = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string ref_or_oid = argc >= 2 ? GetStringArg(env, args[1]) : "";
    std::string rel_file_path = argc >= 3 ? GetStringArg(env, args[2]) : "";
    uint32_t skip = argc >= 4 ? GetUint32Arg(env, args[3], 0) : 0;
    uint32_t limit = argc >= 5 ? GetUint32Arg(env, args[4], 50) : 50;

    return EnqueueStringPromise(
        env, "GitListCommits", true,
        [root_path, ref_or_oid, rel_file_path, skip, limit]() {
            return GitService::Instance().ListCommits(root_path, ref_or_oid, rel_file_path, skip, limit);
        });
}

napi_value NapiGitGetCommitDetail(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string root_path = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string commit_oid = argc >= 2 ? GetStringArg(env, args[1]) : "";

    return EnqueueStringPromise(
        env, "GitGetCommitDetail", true,
        [root_path, commit_oid]() {
            return GitService::Instance().GetCommitDetail(root_path, commit_oid);
        });
}

napi_value NapiGitDiffCommitFile(napi_env env, napi_callback_info info) {
    size_t argc = 4;
    napi_value args[4] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string root_path = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string commit_oid = argc >= 2 ? GetStringArg(env, args[1]) : "";
    std::string rel_path = argc >= 3 ? GetStringArg(env, args[2]) : "";
    uint32_t context_lines = argc >= 4 ? GetUint32Arg(env, args[3], 3) : 3;

    return EnqueueStringPromise(
        env, "GitDiffCommitFile", true,
        [root_path, commit_oid, rel_path, context_lines]() {
            return GitService::Instance().DiffCommitFile(root_path, commit_oid, rel_path, context_lines);
        });
}

napi_value NapiGitDiffRefs(napi_env env, napi_callback_info info) {
    size_t argc = 5;
    napi_value args[5] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string root_path = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string base_ref_or_oid = argc >= 2 ? GetStringArg(env, args[1]) : "";
    std::string target_ref_or_oid = argc >= 3 ? GetStringArg(env, args[2]) : "";
    std::string rel_path = argc >= 4 ? GetStringArg(env, args[3]) : "";
    uint32_t context_lines = argc >= 5 ? GetUint32Arg(env, args[4], 3) : 3;

    return EnqueueStringPromise(
        env, "GitDiffRefs", true,
        [root_path, base_ref_or_oid, target_ref_or_oid, rel_path, context_lines]() {
            return GitService::Instance().DiffRefs(
                root_path, base_ref_or_oid, target_ref_or_oid, rel_path, context_lines);
        });
}

napi_value NapiGitWorkingTreeStatus(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string root_path = argc >= 1 ? GetStringArg(env, args[0]) : "";
    uint32_t max_entries = argc >= 2 ? GetUint32Arg(env, args[1], 2000) : 2000;

    return EnqueueStringPromise(
        env, "GitWorkingTreeStatus", true,
        [root_path, max_entries]() {
            return GitService::Instance().WorkingTreeStatus(root_path, max_entries);
        });
}

napi_value NapiGitDiffWorkingFile(napi_env env, napi_callback_info info) {
    size_t argc = 3;
    napi_value args[3] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string root_path = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string rel_path = argc >= 2 ? GetStringArg(env, args[1]) : "";
    uint32_t context_lines = argc >= 3 ? GetUint32Arg(env, args[2], 3) : 3;

    return EnqueueStringPromise(
        env, "GitDiffWorkingFile", true,
        [root_path, rel_path, context_lines]() {
            return GitService::Instance().DiffWorkingFile(root_path, rel_path, context_lines);
        });
}

napi_value NapiSetViewportGitGutterMarkers(napi_env env, napi_callback_info info) {
    size_t argc = 3;
    napi_value args[3] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string doc_key = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string markers_json = argc >= 2 ? GetStringArg(env, args[1]) : "[]";
    int32_t pane_id = GetOptionalPaneIdArg(env, argc, args, 2, 0);

    CodeDisplayCanvasManager::Instance().GetByPaneId(pane_id).SetGitGutterMarkers(doc_key, markers_json);
    return MakeUndefined(env);
}

// ----------------------------------------------------------------------------
// Phase 2 Git (Tier 3): In-Memory Historical Blob Snapshot & Line-Level Blame
// ----------------------------------------------------------------------------
napi_value NapiGitReadBlobAtCommit(napi_env env, napi_callback_info info) {
    size_t argc = 4;
    napi_value args[4] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string root_path = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string commit_oid = argc >= 2 ? GetStringArg(env, args[1]) : "";
    std::string rel_path = argc >= 3 ? GetStringArg(env, args[2]) : "";
    uint64_t max_bytes = argc >= 4 ? GetUint64Arg(env, args[3], 10ULL * 1024ULL * 1024ULL)
                                   : (10ULL * 1024ULL * 1024ULL);

    return EnqueueStringPromise(
        env, "GitReadBlobAtCommit", true,
        [root_path, commit_oid, rel_path, max_bytes]() {
            return GitService::Instance().ReadBlobAtCommit(root_path, commit_oid, rel_path, max_bytes);
        });
}

napi_value NapiGitBlameFile(napi_env env, napi_callback_info info) {
    size_t argc = 4;
    napi_value args[4] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    std::string root_path = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string rev_or_null = argc >= 2 ? GetStringArg(env, args[1]) : "";
    std::string rel_path = argc >= 3 ? GetStringArg(env, args[2]) : "";
    uint32_t max_commits = argc >= 4 ? GetUint32Arg(env, args[3], 2000) : 2000;

    return EnqueueStringPromise(
        env, "GitBlameFile", false,
        [root_path, rev_or_null, rel_path, max_commits]() {
            return GitService::Instance().BlameFile(root_path, rev_or_null, rel_path, max_commits);
        });
}

EXTERN_C_START
static napi_value InitModule(napi_env env, napi_value exports) {
    napi_property_descriptor desc[] = {
        // M1 (17)
        {"initSandboxAndCleanOrphans", nullptr, NapiInitSandboxAndCleanOrphans, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"getSandboxStorageStats", nullptr, NapiGetSandboxStorageStats, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"deleteSandboxProjectCopy", nullptr, NapiDeleteSandboxProjectCopy, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"clearProjectIndexCache", nullptr, NapiClearProjectIndexCache, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"clearAllOrphanCaches", nullptr, NapiClearAllOrphanCaches, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"checkSandboxProjectConflict", nullptr, NapiCheckSandboxProjectConflict, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"registerProgressCallback", nullptr, NapiRegisterProgressCallback, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"cancelBackgroundTask", nullptr, NapiCancelBackgroundTask, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"startDirectoryCopyToSandbox", nullptr, NapiStartDirectoryCopyToSandbox, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"startZipExtractToSandbox", nullptr, NapiStartZipExtractToSandbox, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"listDirectoryZeroExclusion", nullptr, NapiListDirectoryZeroExclusion, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"statFileReadOnly", nullptr, NapiStatFileReadOnly, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"readPreviewTextReadOnly", nullptr, NapiReadPreviewTextReadOnly, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"loadProjectsRegistry", nullptr, NapiLoadProjectsRegistry, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"saveProjectsRegistry", nullptr, NapiSaveProjectsRegistry, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"loadProjectSession", nullptr, NapiLoadProjectSession, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"saveProjectSession", nullptr, NapiSaveProjectSession, nullptr, nullptr, nullptr, napi_default, nullptr},
        // M2 (13)
        {"openDocumentBuffer", nullptr, NapiOpenDocumentBuffer, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"closeDocumentBuffer", nullptr, NapiCloseDocumentBuffer, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"clearDocumentBuffersByPrefix", nullptr, NapiClearDocumentBuffersByPrefix, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"registerViewportEventCallback", nullptr, NapiRegisterViewportEventCallback, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"bindViewportDocument", nullptr, NapiBindViewportDocument, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setViewportConfig", nullptr, NapiSetViewportConfig, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"scrollViewportByDelta", nullptr, NapiScrollViewportByDelta, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"viewportGotoLine", nullptr, NapiViewportGotoLine, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"getViewportSelectionText", nullptr, NapiGetViewportSelectionText, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"clearViewportSelection", nullptr, NapiClearViewportSelection, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"searchInActiveDocument", nullptr, NapiSearchInActiveDocument, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"stepInFileSearchMatch", nullptr, NapiStepInFileSearchMatch, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"clearInFileSearch", nullptr, NapiClearInFileSearch, nullptr, nullptr, nullptr, napi_default, nullptr},
        // M3 (11)
        {"parseDocumentStructure", nullptr, NapiParseDocumentStructure, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"toggleViewportFoldAtLine", nullptr, NapiToggleViewportFoldAtLine, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setViewportCollapsedRanges", nullptr, NapiSetViewportCollapsedRanges, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"expandOrCollapseAllFolds", nullptr, NapiExpandOrCollapseAllFolds, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"startProjectTextSearch", nullptr, NapiStartProjectTextSearch, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"navHistoryReset", nullptr, NapiNavHistoryReset, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"navHistoryRecordJump", nullptr, NapiNavHistoryRecordJump, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"navHistoryGoBack", nullptr, NapiNavHistoryGoBack, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"navHistoryGoForward", nullptr, NapiNavHistoryGoForward, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"navHistoryJumpToIndex", nullptr, NapiNavHistoryJumpToIndex, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"navHistoryGetSnapshot", nullptr, NapiNavHistoryGetSnapshot, nullptr, nullptr, nullptr, napi_default, nullptr},
        // M4 (7)
        {"startProjectSemanticIndex", nullptr, NapiStartProjectSemanticIndex, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"reindexSingleModifiedFile", nullptr, NapiReindexSingleModifiedFile, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"getProjectIndexStatus", nullptr, NapiGetProjectIndexStatus, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"searchProjectSymbols", nullptr, NapiSearchProjectSymbols, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"querySemanticDefinition", nullptr, NapiQuerySemanticDefinition, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"querySemanticImplementation", nullptr, NapiQuerySemanticImplementation, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"querySemanticReferences", nullptr, NapiQuerySemanticReferences, nullptr, nullptr, nullptr, napi_default, nullptr},
        // Phase 1 Git (11)
        {"measureDotGitDirectory", nullptr, NapiMeasureDotGitDirectory, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"copyDotGitIntoSandboxProject", nullptr, NapiCopyDotGitIntoSandboxProject, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"gitIsRuntimeAvailable", nullptr, NapiGitIsRuntimeAvailable, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"gitInspectRepo", nullptr, NapiGitInspectRepo, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"gitListCommits", nullptr, NapiGitListCommits, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"gitGetCommitDetail", nullptr, NapiGitGetCommitDetail, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"gitDiffCommitFile", nullptr, NapiGitDiffCommitFile, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"gitDiffRefs", nullptr, NapiGitDiffRefs, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"gitWorkingTreeStatus", nullptr, NapiGitWorkingTreeStatus, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"gitDiffWorkingFile", nullptr, NapiGitDiffWorkingFile, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setViewportGitGutterMarkers", nullptr, NapiSetViewportGitGutterMarkers, nullptr, nullptr, nullptr, napi_default, nullptr},
        // Phase 2 Git Tier 3 (2)
        {"gitReadBlobAtCommit", nullptr, NapiGitReadBlobAtCommit, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"gitBlameFile", nullptr, NapiGitBlameFile, nullptr, nullptr, nullptr, napi_default, nullptr},
    };
    napi_define_properties(env, exports, sizeof(desc) / sizeof(desc[0]), desc);

    // Bind Native XComponent instance if loaded via XComponent(libraryname: 'codereader')
    napi_value export_instance = nullptr;
    if (napi_get_named_property(env, exports, OH_NATIVE_XCOMPONENT_OBJ, &export_instance) == napi_ok && export_instance) {
        OH_NativeXComponent* native_xcomp = nullptr;
        if (napi_unwrap(env, export_instance, reinterpret_cast<void**>(&native_xcomp)) == napi_ok && native_xcomp) {
            char id_buf[OH_XCOMPONENT_ID_LEN_MAX + 1] = {0};
            uint64_t id_len = OH_XCOMPONENT_ID_LEN_MAX + 1;
            std::string surface_id = "cr_code_surface";
            if (OH_NativeXComponent_GetXComponentId(native_xcomp, id_buf, &id_len) == OH_NATIVEXCOMPONENT_RESULT_SUCCESS && id_len > 0) {
                id_buf[OH_XCOMPONENT_ID_LEN_MAX] = '\0';
                surface_id.assign(id_buf);
            }
            CodeDisplayCanvasManager::Instance().BindXComponent(surface_id, native_xcomp);
        }
    }
    return exports;
}
EXTERN_C_END

static napi_module g_codereader_module = {
    .nm_version = 1,
    .nm_flags = 0,
    .nm_filename = nullptr,
    .nm_register_func = InitModule,
    .nm_modname = "codereader",
    .nm_priv = nullptr,
    .reserved = {0},
};

extern "C" __attribute__((constructor)) void RegisterCodeReaderModule(void) {
    napi_module_register(&g_codereader_module);
}

} // namespace
