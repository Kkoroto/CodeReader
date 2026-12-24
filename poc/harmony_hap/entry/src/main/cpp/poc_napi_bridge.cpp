#include <ace/xcomponent/native_interface_xcomponent.h>
#include <cstring>
#include <fcntl.h>
#include <napi/native_api.h>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include "poc_code_canvas.h"
#include "poc_core.h"

namespace {

using codereader::poc::CanvasEvent;
using codereader::poc::PocCodeCanvas;

std::string GetStringArg(napi_env env, napi_value val) {
    size_t len = 0;
    napi_get_value_string_utf8(env, val, nullptr, 0, &len);
    std::string out(len, '\0');
    napi_get_value_string_utf8(env, val, out.data(), len + 1, &len);
    return out;
}

napi_value MakeUtf8String(napi_env env, const std::string& s) {
    napi_value v = nullptr;
    napi_create_string_utf8(env, s.c_str(), s.size(), &v);
    return v;
}

// ----------------------------------------------------------------------------
// POC-01: Native POSIX Read-Only Directory & Write-Rejection Probe
// ----------------------------------------------------------------------------
napi_value NapiProbeDirectoryPosix(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string dir_path = argc >= 1 ? GetStringArg(env, args[0]) : "";
    bool test_write = false;
    if (argc >= 2) {
        napi_get_value_bool(env, args[1], &test_write);
    }
    auto res = codereader::poc::ProbeDirectoryReadOnlyPosix(dir_path, test_write);
    return MakeUtf8String(env, res.summary);
}

// ----------------------------------------------------------------------------
// POC-04: Safe Streaming .zip Extraction via minizip-ng
// ----------------------------------------------------------------------------
napi_value NapiExtractZipSafely(napi_env env, napi_callback_info info) {
    size_t argc = 4;
    napi_value args[4] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string zip_path = argc >= 1 ? GetStringArg(env, args[0]) : "";
    std::string root_dir = argc >= 2 ? GetStringArg(env, args[1]) : "";
    std::string proj_name = argc >= 3 ? GetStringArg(env, args[2]) : "ImportedProject";
    double max_mb = 500.0;
    if (argc >= 4) {
        napi_get_value_double(env, args[3], &max_mb);
    }
    codereader::poc::ZipExtractOptions opts;
    opts.max_uncompressed_bytes = static_cast<uint64_t>(max_mb * 1024.0 * 1024.0);
    auto r = codereader::poc::ExtractZipSafely(zip_path, root_dir, proj_name, opts);
    std::ostringstream oss;
    oss << "[" << codereader::poc::ZipStatusToString(r.status) << "] "
        << "files=" << r.total_files_extracted << ", bytes=" << r.total_bytes_written
        << ", staging_cleaned=" << (r.staging_cleaned ? "YES" : "NO")
        << " | " << r.message;
    return MakeUtf8String(env, oss.str());
}

// ----------------------------------------------------------------------------
// POC-02: Single File L1/L2 Tree-sitter Inspection
// ----------------------------------------------------------------------------
napi_value NapiInspectSingleFile(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string file_path = argc >= 1 ? GetStringArg(env, args[0]) : "";

    int fd = ::open(file_path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return MakeUtf8String(env, "无法只读打开临时副本: " + file_path);
    }
    struct stat st {};
    ::fstat(fd, &st);
    size_t cap = static_cast<size_t>(std::min<off_t>(st.st_size, 5 * 1024 * 1024));
    std::vector<uint8_t> buf(cap);
    ssize_t n = cap > 0 ? ::read(fd, buf.data(), cap) : 0;
    ::close(fd);

    auto doc = codereader::poc::DecodeBufferStrict(buf.data(), n > 0 ? static_cast<size_t>(n) : 0);
    if (doc.is_binary) {
        return MakeUtf8String(env, "二进制文件已识别拦截 (" + std::to_string(st.st_size) + " bytes)");
    }

    // Detect extension for L2 outline extraction preview
    codereader::poc::PocLanguage lang = codereader::poc::PocLanguage::GDSCRIPT;
    bool has_grammar = false;
    if (file_path.size() >= 3 && file_path.substr(file_path.size() - 3) == ".gd") {
        lang = codereader::poc::PocLanguage::GDSCRIPT;
        has_grammar = true;
    } else if (file_path.size() >= 3 && file_path.substr(file_path.size() - 3) == ".cs") {
        lang = codereader::poc::PocLanguage::CSHARP;
        has_grammar = true;
    } else if (file_path.size() >= 5 && file_path.substr(file_path.size() - 5) == ".json") {
        lang = codereader::poc::PocLanguage::JSON;
        has_grammar = true;
    } else if (file_path.size() >= 6 && file_path.substr(file_path.size() - 6) == ".json5") {
        lang = codereader::poc::PocLanguage::JSON5;
        has_grammar = true;
    }

    std::ostringstream oss;
    oss << "解码成功: 行数=" << doc.line_byte_starts.size()
        << ", 字节=" << st.st_size
        << (doc.has_encoding_Errors ? " [含非法编码警告]" : " [编码合法]");
    if (has_grammar) {
        auto pr = codereader::poc::ParseAndExtractOutline(lang, doc.normalized_utf8);
        oss << " | Tree-sitter AST节点=" << pr.total_ast_nodes
            << ", 大纲符号数=" << pr.outline.size()
            << " (" << pr.elapsed_ms << " ms)";
        for (size_t i = 0; i < std::min<size_t>(pr.outline.size(), 6); ++i) {
            oss << "\n  • [L" << pr.outline[i].start_line << "] " << pr.outline[i].kind << ": " << pr.outline[i].name;
        }
    }
    return MakeUtf8String(env, oss.str());
}

// ----------------------------------------------------------------------------
// POC-04: Async Background Worker for Full C/C++ Suite (napi_async_work)
// ----------------------------------------------------------------------------
struct Poc04AsyncCtx {
    napi_async_work work = nullptr;
    napi_deferred deferred = nullptr;
    std::string scratch_dir;
    std::string output;
};

napi_value NapiRunPoc04Suite(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);

    auto* ctx = new Poc04AsyncCtx();
    ctx->scratch_dir = argc >= 1 ? GetStringArg(env, args[0]) : "/data/storage/el2/base/temp/poc04";

    napi_value promise = nullptr;
    napi_create_promise(env, &ctx->deferred, &promise);
    napi_value res_name = MakeUtf8String(env, "RunPoc04Suite");

    napi_create_async_work(
        env, nullptr, res_name,
        [](napi_env, void* data) {
            auto* c = static_cast<Poc04AsyncCtx*>(data);
            auto rep = codereader::poc::RunAllPoc04Tests(c->scratch_dir);
            c->output = (rep.all_passed ? "[ALL PASSED on arm64-v8a Device]\n" : "[SOME TESTS FAILED]\n") + rep.report_text;
        },
        [](napi_env e, napi_status, void* data) {
            auto* c = static_cast<Poc04AsyncCtx*>(data);
            napi_resolve_deferred(e, c->deferred, MakeUtf8String(e, c->output));
            napi_delete_async_work(e, c->work);
            delete c;
        },
        ctx, &ctx->work);
    napi_queue_async_work(env, ctx->work);
    return promise;
}

// ----------------------------------------------------------------------------
// POC-03: Threadsafe Canvas Event Callback & Stress Buffer Async Loader
// ----------------------------------------------------------------------------
napi_threadsafe_function g_canvas_tsfn = nullptr;

void CallJsCanvasEvent(napi_env env, napi_value js_cb, void*, void* data) {
    auto* ev = static_cast<CanvasEvent*>(data);
    if (env && js_cb && ev) {
        napi_value obj = nullptr;
        napi_create_object(env, &obj);
        auto set_str = [&](const char* k, const std::string& v) {
            napi_set_named_property(env, obj, k, MakeUtf8String(env, v));
        };
        auto set_num = [&](const char* k, double v) {
            napi_value nv = nullptr;
            napi_create_double(env, v, &nv);
            napi_set_named_property(env, obj, k, nv);
        };
        set_str("type", ev->type);
        set_num("line", ev->line);
        set_num("col", ev->col);
        set_num("byteOffset", ev->byte_offset);
        set_num("xVp", ev->x_px);
        set_num("yVp", ev->y_px);
        set_str("token", ev->token);
        set_str("hitChar", ev->hit_char);
        set_str("selectedText", ev->selected_text);
        set_str("metrics", ev->metrics);

        napi_value undef = nullptr;
        napi_get_undefined(env, &undef);
        napi_call_function(env, undef, js_cb, 1, &obj, nullptr);
    }
    delete ev;
}

napi_value NapiRegisterCanvasEventCallback(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    if (argc < 1) return nullptr;

    if (g_canvas_tsfn) {
        napi_release_threadsafe_function(g_canvas_tsfn, napi_tsfn_release);
        g_canvas_tsfn = nullptr;
    }
    napi_value res_name = MakeUtf8String(env, "CanvasEventTSFN");
    napi_create_threadsafe_function(
        env, args[0], nullptr, res_name, 0, 1, nullptr, nullptr, nullptr, CallJsCanvasEvent, &g_canvas_tsfn);

    PocCodeCanvas::Instance().SetEventCallback([](const CanvasEvent& ev) {
        if (g_canvas_tsfn) {
            auto* copy = new CanvasEvent(ev);
            napi_call_threadsafe_function(g_canvas_tsfn, copy, napi_tsfn_nonblocking);
        }
    });
    return nullptr;
}

napi_value NapiCanvasLoadPrecisionSample(napi_env env, napi_callback_info) {
    return MakeUtf8String(env, PocCodeCanvas::Instance().LoadPrecisionSample());
}

napi_value NapiCanvasLoadFileFromPath(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    return MakeUtf8String(env, PocCodeCanvas::Instance().LoadFileFromPath(argc >= 1 ? GetStringArg(env, args[0]) : ""));
}

struct StressLoadAsyncCtx {
    napi_async_work work = nullptr;
    napi_deferred deferred = nullptr;
    uint32_t size_mb = 5;
    std::string summary;
};

napi_value NapiCanvasLoadStressBuffer(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    int32_t mb = 5;
    if (argc >= 1) {
        napi_get_value_int32(env, args[0], &mb);
    }
    auto* ctx = new StressLoadAsyncCtx();
    ctx->size_mb = static_cast<uint32_t>(mb > 0 ? mb : 5);

    napi_value promise = nullptr;
    napi_create_promise(env, &ctx->deferred, &promise);
    napi_value res_name = MakeUtf8String(env, "CanvasStressLoad");
    napi_create_async_work(
        env, nullptr, res_name,
        [](napi_env, void* data) {
            auto* c = static_cast<StressLoadAsyncCtx*>(data);
            c->summary = PocCodeCanvas::Instance().LoadSyntheticStressDocument(c->size_mb);
        },
        [](napi_env e, napi_status, void* data) {
            auto* c = static_cast<StressLoadAsyncCtx*>(data);
            napi_resolve_deferred(e, c->deferred, MakeUtf8String(e, c->summary));
            napi_delete_async_work(e, c->work);
            delete c;
        },
        ctx, &ctx->work);
    napi_queue_async_work(env, ctx->work);
    return promise;
}

napi_value NapiCanvasSetSoftWrap(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    bool en = false;
    if (argc >= 1) napi_get_value_bool(env, args[0], &en);
    return MakeUtf8String(env, PocCodeCanvas::Instance().SetSoftWrap(en));
}

napi_value NapiCanvasAdjustFontSize(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    double delta = 0.0;
    if (argc >= 1) napi_get_value_double(env, args[0], &delta);
    return MakeUtf8String(env, PocCodeCanvas::Instance().AdjustFontSize(delta));
}

napi_value NapiCanvasJumpToLine(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] {};
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    uint32_t line = 1;
    if (argc >= 1) napi_get_value_uint32(env, args[0], &line);
    return MakeUtf8String(env, PocCodeCanvas::Instance().JumpToLine(line));
}

EXTERN_C_START
static napi_value InitModule(napi_env env, napi_value exports) {
    napi_property_descriptor desc[] = {
        {"probeDirectoryPosix", nullptr, NapiProbeDirectoryPosix, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"extractZipSafely", nullptr, NapiExtractZipSafely, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"runPoc04Suite", nullptr, NapiRunPoc04Suite, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"inspectSingleFile", nullptr, NapiInspectSingleFile, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"registerCanvasEventCallback", nullptr, NapiRegisterCanvasEventCallback, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"canvasLoadPrecisionSample", nullptr, NapiCanvasLoadPrecisionSample, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"canvasLoadFileFromPath", nullptr, NapiCanvasLoadFileFromPath, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"canvasLoadStressBuffer", nullptr, NapiCanvasLoadStressBuffer, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"canvasSetSoftWrap", nullptr, NapiCanvasSetSoftWrap, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"canvasAdjustFontSize", nullptr, NapiCanvasAdjustFontSize, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"canvasJumpToLine", nullptr, NapiCanvasJumpToLine, nullptr, nullptr, nullptr, napi_default, nullptr},
    };
    napi_define_properties(env, exports, sizeof(desc) / sizeof(desc[0]), desc);

    // Bind Native XComponent instance if loaded via XComponent(libraryname: 'codereader_poc')
    napi_value export_instance = nullptr;
    if (napi_get_named_property(env, exports, OH_NATIVE_XCOMPONENT_OBJ, &export_instance) == napi_ok && export_instance) {
        OH_NativeXComponent* native_xcomp = nullptr;
        if (napi_unwrap(env, export_instance, reinterpret_cast<void**>(&native_xcomp)) == napi_ok && native_xcomp) {
            PocCodeCanvas::Instance().BindXComponent(native_xcomp);
        }
    }
    return exports;
}
EXTERN_C_END

static napi_module g_poc_module = {
    .nm_version = 1,
    .nm_flags = 0,
    .nm_filename = nullptr,
    .nm_register_func = InitModule,
    .nm_modname = "codereader_poc",
    .nm_priv = nullptr,
    .reserved = {0},
};

extern "C" __attribute__((constructor)) void RegisterCodeReaderPocModule(void) {
    napi_module_register(&g_poc_module);
}

} // namespace
