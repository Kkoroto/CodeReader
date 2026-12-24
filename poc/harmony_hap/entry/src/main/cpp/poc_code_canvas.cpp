#include "poc_code_canvas.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <hilog/log.h>
#include <native_buffer/buffer_common.h>
#include <native_buffer/native_buffer.h>
#include <native_drawing/drawing_bitmap.h>
#include <native_drawing/drawing_brush.h>
#include <native_drawing/drawing_canvas.h>
#include <native_drawing/drawing_color.h>
#include <native_drawing/drawing_font_collection.h>
#include <native_drawing/drawing_pen.h>
#include <native_drawing/drawing_rect.h>
#include <native_drawing/drawing_text_typography.h>
#include <native_window/external_window.h>
#include <poll.h>
#include <sstream>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace codereader::poc {

namespace {

using Clock = std::chrono::steady_clock;

double ReadProcessRssMb() {
    FILE* fp = std::fopen("/proc/self/statm", "r");
    if (!fp) return 0.0;
    unsigned long total_pages = 0;
    unsigned long rss_pages = 0;
    if (std::fscanf(fp, "%lu %lu", &total_pages, &rss_pages) != 2) {
        rss_pages = 0;
    }
    std::fclose(fp);
    long page_size = ::sysconf(_SC_PAGESIZE);
    if (page_size <= 0) page_size = 4096;
    return (static_cast<double>(rss_pages) * static_cast<double>(page_size)) / (1024.0 * 1024.0);
}

bool IsIdentByte(uint8_t c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c >= 0x80;
}

bool IsKeywordToken(const std::string& tok) {
    static const char* kWords[] = {
        "class_name", "extends", "signal", "func", "var", "const", "return", "if", "else", "for", "while",
        "namespace", "public", "private", "protected", "partial", "class", "interface", "struct", "void",
        "int", "float", "double", "bool", "string", "override", "virtual", "async", "await", "true", "false", "null"
    };
    for (const char* w : kWords) {
        if (tok == w) return true;
    }
    return false;
}

void DrawSolidRect(OH_Drawing_Canvas* canvas, float l, float t, float r, float b, uint32_t argb) {
    if (r <= l || b <= t) return;
    OH_Drawing_Brush* brush = OH_Drawing_BrushCreate();
    OH_Drawing_BrushSetColor(brush, argb);
    OH_Drawing_CanvasAttachBrush(canvas, brush);
    OH_Drawing_Rect* rect = OH_Drawing_RectCreate(l, t, r, b);
    OH_Drawing_CanvasDrawRect(canvas, rect);
    OH_Drawing_RectDestroy(rect);
    OH_Drawing_CanvasDetachBrush(canvas);
    OH_Drawing_BrushDestroy(brush);
}

// Build an OH_Drawing_Typography for a single Tab-expanded UTF-8 code line with lightweight token coloring
OH_Drawing_Typography* BuildCodeLineTypography(
    OH_Drawing_FontCollection* font_col,
    const std::string& expanded_utf8,
    double font_size_px,
    double layout_max_width_px,
    bool lite_plain_color) {
    OH_Drawing_TypographyStyle* typo_style = OH_Drawing_CreateTypographyStyle();
    OH_Drawing_SetTypographyTextDirection(typo_style, TEXT_DIRECTION_LTR);
    OH_Drawing_SetTypographyTextAlign(typo_style, TEXT_ALIGN_LEFT);

    OH_Drawing_TypographyCreate* handler = OH_Drawing_CreateTypographyHandler(typo_style, font_col);
    const char* families[] = {"monospace", "HarmonyOS Sans"};

    auto push_span = [&](const char* slice_cstr, uint32_t color_argb) {
        OH_Drawing_TextStyle* ts = OH_Drawing_CreateTextStyle();
        OH_Drawing_SetTextStyleColor(ts, color_argb);
        OH_Drawing_SetTextStyleFontSize(ts, font_size_px);
        OH_Drawing_SetTextStyleFontHeight(ts, 1.35);
        OH_Drawing_SetTextStyleFontFamilies(ts, 2, families);
        OH_Drawing_TypographyHandlerPushTextStyle(handler, ts);
        OH_Drawing_TypographyHandlerAddText(handler, slice_cstr);
        OH_Drawing_TypographyHandlerPopTextStyle(handler);
        OH_Drawing_DestroyTextStyle(ts);
    };

    if (expanded_utf8.empty()) {
        push_span(" ", 0xFFD6DEEBU);
    } else if (lite_plain_color || expanded_utf8.size() > 512) {
        push_span(expanded_utf8.c_str(), 0xFFD6DEEBU);
    } else {
        size_t i = 0;
        const size_t n = expanded_utf8.size();
        while (i < n) {
            uint8_t c = static_cast<uint8_t>(expanded_utf8[i]);
            // Comment (# or //)
            if (c == '#' || (c == '/' && i + 1 < n && expanded_utf8[i + 1] == '/')) {
                std::string comment = expanded_utf8.substr(i);
                push_span(comment.c_str(), 0xFF6E7D96U);
                break;
            }
            // String literal
            if (c == '"' || c == '\'') {
                char q = static_cast<char>(c);
                size_t j = i + 1;
                while (j < n) {
                    if (expanded_utf8[j] == '\\' && j + 1 < n) {
                        j += 2;
                    } else if (expanded_utf8[j] == q) {
                        j++;
                        break;
                    } else {
                        j++;
                    }
                }
                std::string lit = expanded_utf8.substr(i, j - i);
                push_span(lit.c_str(), 0xFFC3E88DU);
                i = j;
                continue;
            }
            // Annotation @export
            if (c == '@') {
                size_t j = i + 1;
                while (j < n && IsIdentByte(static_cast<uint8_t>(expanded_utf8[j]))) j++;
                std::string ann = expanded_utf8.substr(i, j - i);
                push_span(ann.c_str(), 0xFFFFCB6BU);
                i = j;
                continue;
            }
            // Number
            if (c >= '0' && c <= '9') {
                size_t j = i + 1;
                while (j < n && (IsIdentByte(static_cast<uint8_t>(expanded_utf8[j])) || expanded_utf8[j] == '.')) j++;
                std::string num = expanded_utf8.substr(i, j - i);
                push_span(num.c_str(), 0xFFF78C6CU);
                i = j;
                continue;
            }
            // Identifier or keyword
            if (IsIdentByte(c)) {
                size_t j = i + 1;
                while (j < n && IsIdentByte(static_cast<uint8_t>(expanded_utf8[j]))) j++;
                std::string word = expanded_utf8.substr(i, j - i);
                uint32_t col = IsKeywordToken(word)
                    ? 0xFFC792EAU
                    : ((word[0] >= 'A' && word[0] <= 'Z') ? 0xFF82AAFFU : 0xFFD6DEEBU);
                push_span(word.c_str(), col);
                i = j;
                continue;
            }
            // Punctuation / whitespace batch
            size_t j = i + 1;
            while (j < n) {
                uint8_t nc = static_cast<uint8_t>(expanded_utf8[j]);
                if (nc == '#' || nc == '/' || nc == '"' || nc == '\'' || nc == '@' ||
                    (nc >= '0' && nc <= '9') || IsIdentByte(nc)) {
                    break;
                }
                j++;
            }
            std::string punct = expanded_utf8.substr(i, j - i);
            push_span(punct.c_str(), 0xFF89DDFFU);
            i = j;
        }
    }

    OH_Drawing_Typography* typo = OH_Drawing_CreateTypography(handler);
    OH_Drawing_TypographyLayout(typo, std::max(64.0, layout_max_width_px));
    OH_Drawing_DestroyTypographyHandler(handler);
    OH_Drawing_DestroyTypographyStyle(typo_style);
    return typo;
}

void OnSurfaceCreatedThunk(OH_NativeXComponent* c, void* w) { PocCodeCanvas::Instance().OnSurfaceCreated(c, w); }
void OnSurfaceChangedThunk(OH_NativeXComponent* c, void* w) { PocCodeCanvas::Instance().OnSurfaceChanged(c, w); }
void OnSurfaceDestroyedThunk(OH_NativeXComponent* c, void* w) { PocCodeCanvas::Instance().OnSurfaceDestroyed(c, w); }
void OnTouchEventThunk(OH_NativeXComponent* c, void* w) { PocCodeCanvas::Instance().OnTouchEvent(c, w); }
void OnMouseEventThunk(OH_NativeXComponent* c, void* w) { PocCodeCanvas::Instance().OnMouseEvent(c, w); }
void OnHoverEventThunk(OH_NativeXComponent*, bool) {}

OH_NativeXComponent_Callback g_surface_cb = {
    .OnSurfaceCreated = OnSurfaceCreatedThunk,
    .OnSurfaceChanged = OnSurfaceChangedThunk,
    .OnSurfaceDestroyed = OnSurfaceDestroyedThunk,
    .DispatchTouchEvent = OnTouchEventThunk,
};

OH_NativeXComponent_MouseEvent_Callback g_mouse_cb = {
    .DispatchMouseEvent = OnMouseEventThunk,
    .DispatchHoverEvent = OnHoverEventThunk,
};

// Optional API >= 20 modifier key inspection via dlsym (preserves backward binary load safety on API 12~19)
bool CheckMouseCtrlModifierPressed(OH_NativeXComponent* component) {
    using GetExtraFn = int32_t (*)(OH_NativeXComponent*, OH_NativeXComponent_ExtraMouseEventInfo**);
    using GetModFn = int32_t (*)(OH_NativeXComponent_ExtraMouseEventInfo*, uint64_t*);
    static GetExtraFn fn_extra = reinterpret_cast<GetExtraFn>(::dlsym(RTLD_DEFAULT, "OH_NativeXComponent_GetExtraMouseEventInfo"));
    static GetModFn fn_mod = reinterpret_cast<GetModFn>(::dlsym(RTLD_DEFAULT, "OH_NativeXComponent_GetMouseEventModifierKeyStates"));
    if (!fn_extra || !fn_mod || !component) return false;
    OH_NativeXComponent_ExtraMouseEventInfo* info = nullptr;
    if (fn_extra(component, &info) != 0 || !info) return false;
    uint64_t keys = 0;
    if (fn_mod(info, &keys) != 0) return false;
    // ArkUI ArkUI_ModifierKeyName: ARKUI_MODIFIER_KEY_CTRL = 1 << 0
    return (keys & 0x1ULL) != 0;
}

} // namespace

PocCodeCanvas& PocCodeCanvas::Instance() {
    static PocCodeCanvas inst;
    return inst;
}

PocCodeCanvas::PocCodeCanvas() {
    LoadPrecisionSample();
    lp_thread_ = std::thread(&PocCodeCanvas::LongPressWorkerLoop, this);
}

PocCodeCanvas::~PocCodeCanvas() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_worker_ = true;
    }
    lp_cv_.notify_all();
    if (lp_thread_.joinable()) {
        lp_thread_.join();
    }
}

void PocCodeCanvas::BindXComponent(OH_NativeXComponent* xcomp) {
    if (!xcomp) return;
    std::lock_guard<std::mutex> lock(mutex_);
    xcomp_ = xcomp;
    OH_NativeXComponent_RegisterCallback(xcomp, &g_surface_cb);
    OH_NativeXComponent_RegisterMouseEventCallback(xcomp, &g_mouse_cb);
}

void PocCodeCanvas::SetEventCallback(std::function<void(const CanvasEvent&)> cb) {
    std::lock_guard<std::mutex> lock(cb_mutex_);
    event_cb_ = std::move(cb);
}

void PocCodeCanvas::EmitEvent(const CanvasEvent& ev) {
    std::function<void(const CanvasEvent&)> cb_copy;
    {
        std::lock_guard<std::mutex> lock(cb_mutex_);
        cb_copy = event_cb_;
    }
    if (cb_copy) {
        cb_copy(ev);
    }
}

void PocCodeCanvas::LongPressWorkerLoop() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stop_worker_) {
        if (!touch_down_ || touch_panning_ || touch_long_press_fired_ || pinch_active_) {
            lp_cv_.wait(lock, [&]() {
                return stop_worker_ || (touch_down_ && !touch_panning_ && !touch_long_press_fired_ && !pinch_active_);
            });
            if (stop_worker_) break;
        }
        uint64_t gen = press_generation_;
        bool interrupted = lp_cv_.wait_for(lock, std::chrono::milliseconds(350), [&]() {
            return stop_worker_ || !touch_down_ || touch_panning_ || pinch_active_ || press_generation_ != gen;
        });
        if (stop_worker_) break;
        if (!interrupted && touch_down_ && !touch_panning_ && !pinch_active_ && press_generation_ == gen) {
            touch_long_press_fired_ = true;
            uint32_t l_idx = 0, c_col = 0, b_off = 0;
            std::string h_char, tok;
            if (HitTestLocked(down_x_px_, down_y_px_, l_idx, c_col, b_off, h_char, tok)) {
                active_line_idx_ = static_cast<int32_t>(l_idx);
                sel_anchor_ = {l_idx, c_col};
                sel_focus_ = {l_idx, c_col};
                RenderFrameLocked();

                CanvasEvent ev;
                ev.type = "CONTEXT_MENU";
                ev.line = l_idx + 1;
                ev.col = c_col;
                ev.byte_offset = b_off;
                ev.x_px = down_x_px_;
                ev.y_px = down_y_px_;
                ev.hit_char = h_char;
                ev.token = tok;
                ev.selected_text = has_selection_ ? ExtractSelectedTextLocked() : tok;
                lock.unlock();
                EmitEvent(ev);
                lock.lock();
            }
        }
    }
}

std::string PocCodeCanvas::LoadPrecisionSample() {
    const char* sample =
        "// [POC-03 精准命中与手势消歧测试画布] 永不弹起系统软键盘 (IME)\r\n"
        "// 1. 单击任意标识符(如 HeroController / current_hp / 中文变量) -> 同词高亮 + 0列误差坐标检验\r\n"
        "// 2. 长按350ms不拖动 (或右键单击) -> 弹出 ArkTS 顶层上下文操作浮层\r\n"
        "// 3. 长按350ms后滑动 (或鼠标左右键拖动) -> 跨行字符级自由选区并可复制\r\n"
        "// 4. 键盘 Ctrl + 鼠标左键单击 -> 直接触发 [跳转到定义] 信号\r\n"
        "class_name HeroController\r\n"
        "extends CharacterBody2D\r\n"
        "signal health_changed(current_hp: int, max_hp: int)\r\n"
        "\r\n"
        "@export var move_speed: float = 360.0\r\n"
        "var current_hp: int = 100\r\n"
        "\r\n"
        "func apply_damage(amount: int, 来源标签: String) -> void:\r\n"
        "\t# 注意本行起始为真实 Tab (\\t = 4列制表位) + 中英文混排 + CRLF 换行:\r\n"
        "\tif amount <= 0:\r\n"
        "\t\treturn\r\n"
        "\tcurrent_hp = max(0, current_hp - amount)\r\n"
        "\temit_signal(\"health_changed\", current_hp, 100)\r\n"
        "\tvar 调试信息: String = \"受击来源:\" + 来源标签 + \" -> SuperLongLinePreview_0123456789_ABCDEFGHIJKLMNOPQRSTUVWXYZ_abcdefghijklmnopqrstuvwxyz_EndMarker\"\r\n"
        "\tprint(调试信息, current_hp, move_speed)\r\n";

    std::lock_guard<std::mutex> lock(mutex_);
    doc_ = DecodeBufferStrict(reinterpret_cast<const uint8_t*>(sample), std::strlen(sample));
    large_file_lite_mode_ = false;
    scroll_line_float_ = 0.0;
    scroll_x_px_ = 0.0;
    active_line_idx_ = 13;
    highlighted_token_ = "current_hp";
    has_selection_ = false;
    RenderFrameLocked();
    return "已加载 Tab + 中文 + CRLF 混排精准命中样本（共 " + std::to_string(doc_.line_byte_starts.size()) + " 行）";
}

std::string PocCodeCanvas::LoadFileFromPath(const std::string& path) {
    int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return "只读打开文件失败: " + path;
    }
    struct stat st {};
    if (::fstat(fd, &st) != 0) {
        ::close(fd);
        return "获取文件大小失败";
    }
    if (st.st_size > 50LL * 1024LL * 1024LL) {
        ::close(fd);
        return "文件超过 50 MB 上限，按 PRD 三级保护已拦截 (" + std::to_string(st.st_size / (1024 * 1024)) + " MB)";
    }

    auto t0 = Clock::now();
    std::vector<uint8_t> buf(static_cast<size_t>(st.st_size));
    size_t off = 0;
    while (off < buf.size()) {
        ssize_t n = ::read(fd, buf.data() + off, buf.size() - off);
        if (n <= 0) break;
        off += static_cast<size_t>(n);
    }
    ::close(fd);

    DecodedDocument decoded = DecodeBufferStrict(buf.data(), off);
    if (decoded.is_binary) {
        return "二进制文件拦截：该文件包含二进制特征，不渲染乱码文本";
    }

    double load_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    double paint_ms = 0.0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        doc_ = std::move(decoded);
        large_file_lite_mode_ = (off > 5ULL * 1024ULL * 1024ULL);
        scroll_line_float_ = 0.0;
        scroll_x_px_ = 0.0;
        active_line_idx_ = 0;
        highlighted_token_.clear();
        has_selection_ = false;
        RenderFrameLocked(&paint_ms);
    }

    std::ostringstream oss;
    oss << "只读加载完成: " << doc_.line_byte_starts.size() << " 行 (" << (off / 1024) << " KB)"
        << (doc_.has_encoding_Errors ? " [警告: 含非法编码字节已替换 U+FFFD]" : "")
        << " | 解码耗时 " << load_ms << " ms, 首屏渲染 " << paint_ms << " ms";
    return oss.str();
}

std::string PocCodeCanvas::LoadSyntheticStressDocument(uint32_t size_mb) {
    if (size_mb < 1) size_mb = 5;
    if (size_mb > 50) size_mb = 50;

    double rss_before = ReadProcessRssMb();
    auto t0 = Clock::now();

    const size_t target_bytes = static_cast<size_t>(size_mb) * 1024ULL * 1024ULL;
    DecodedDocument synthetic;
    synthetic.encoding = DetectedEncoding::UTF8;
    synthetic.normalized_utf8.reserve(target_bytes + 32768);

    // Line 1~3: Benchmark header
    auto append_line = [&](const std::string& line_no_eol) {
        uint32_t start = static_cast<uint32_t>(synthetic.normalized_utf8.size());
        uint32_t len = static_cast<uint32_t>(line_no_eol.size());
        synthetic.normalized_utf8 += line_no_eol;
        synthetic.normalized_utf8.push_back('\n');
        synthetic.line_byte_starts.push_back(start);
        synthetic.line_byte_lengths.push_back(len);
    };

    append_line("// [POC-03 大文件压测模式] 目标大小: " + std::to_string(size_mb) + " MB (含第4行 15,000 字符超长单行 + 中英混排)");
    append_line("namespace StressBench.Engine;");
    append_line("public partial class MegaSymbolTable {");

    // Line 4: 15,000-character ultra-long single line!
    std::string ultra_long = "\tpublic const string UltraLongMinifiedPayload = \"START_15000_CHARS_";
    while (ultra_long.size() < 15000) {
        ultra_long += "Seg_" + std::to_string(ultra_long.size()) + "_中文锚点_";
    }
    ultra_long += "_END\";";
    append_line(ultra_long);

    // Remaining lines up to target_bytes
    uint32_t idx = 5;
    char row_buf[160];
    while (synthetic.normalized_utf8.size() < target_bytes) {
        int n = std::snprintf(row_buf, sizeof(row_buf),
            "\tpublic int ComputeMetric_%06u(int inputVal) { return inputVal * %u + /* 中文注释_%06u */ 42; }",
            idx, (idx % 97), idx);
        uint32_t start = static_cast<uint32_t>(synthetic.normalized_utf8.size());
        synthetic.normalized_utf8.append(row_buf, static_cast<size_t>(n));
        synthetic.normalized_utf8.push_back('\n');
        synthetic.line_byte_starts.push_back(start);
        synthetic.line_byte_lengths.push_back(static_cast<uint32_t>(n));
        idx++;
    }
    append_line("}");

    double build_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    double paint_ms = 0.0;
    size_t total_lines = synthetic.line_byte_starts.size();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        doc_ = std::move(synthetic);
        large_file_lite_mode_ = (size_mb > 5);
        scroll_line_float_ = 0.0;
        scroll_x_px_ = 0.0;
        active_line_idx_ = 0;
        highlighted_token_.clear();
        has_selection_ = false;
        RenderFrameLocked(&paint_ms);
    }
    double rss_after = ReadProcessRssMb();
    double rss_delta = std::max(0.0, rss_after - rss_before);

    std::ostringstream oss;
    oss.setf(std::ios::fixed);
    oss.precision(1);
    oss << size_mb << " MB 压测文档就绪: 共 " << total_lines << " 行 (含 15,000 字符超长行) | "
        << "行表构建 " << build_ms << " ms | 首屏 OH_Drawing 渲染 " << paint_ms << " ms | "
        << "进程 RSS " << rss_after << " MB (净增 +" << rss_delta << " MB)";
    return oss.str();
}

std::string PocCodeCanvas::SetSoftWrap(bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    soft_wrap_ = enabled;
    if (soft_wrap_) {
        scroll_x_px_ = 0.0;
    }
    double paint_ms = 0.0;
    RenderFrameLocked(&paint_ms);
    return std::string("软换行已") + (soft_wrap_ ? "开启（续行行号自动留空，命中坐标保持 0 误差）" : "关闭（支持横向平滑滚动）");
}

std::string PocCodeCanvas::AdjustFontSize(double delta_px) {
    std::lock_guard<std::mutex> lock(mutex_);
    font_size_px_ = std::clamp(font_size_px_ + delta_px, 20.0, 68.0);
    RenderFrameLocked();
    return "当前渲染字号: " + std::to_string(static_cast<int>(font_size_px_)) + " px";
}

std::string PocCodeCanvas::JumpToLine(uint32_t line_1based) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (doc_.line_byte_starts.empty()) return "当前无文档";
    if (line_1based < 1 || line_1based > doc_.line_byte_starts.size()) {
        return "行号越界: 有效范围 1 ~ " + std::to_string(doc_.line_byte_starts.size());
    }
    active_line_idx_ = static_cast<int32_t>(line_1based - 1);
    scroll_line_float_ = std::max(0.0, static_cast<double>(active_line_idx_) - 3.0);
    ClampScrollLocked();
    RenderFrameLocked();
    return "已精准跳转至第 " + std::to_string(line_1based) + " 行";
}

void PocCodeCanvas::ClampScrollLocked() {
    if (doc_.line_byte_starts.empty()) {
        scroll_line_float_ = 0.0;
    } else {
        double max_line = std::max(0.0, static_cast<double>(doc_.line_byte_starts.size()) - 3.0);
        scroll_line_float_ = std::clamp(scroll_line_float_, 0.0, max_line);
    }
    if (soft_wrap_ || scroll_x_px_ < 0.0) {
        scroll_x_px_ = 0.0;
    }
}

void PocCodeCanvas::OnSurfaceCreated(OH_NativeXComponent* component, void* window) {
    std::lock_guard<std::mutex> lock(mutex_);
    xcomp_ = component;
    native_window_ = window;
    OH_NativeXComponent_GetXComponentSize(component, window, &width_px_, &height_px_);
    if (native_window_ && width_px_ > 0 && height_px_ > 0) {
        auto* nw = static_cast<OHNativeWindow*>(native_window_);
        OH_NativeWindow_NativeWindowHandleOpt(nw, SET_USAGE,
            NATIVEBUFFER_USAGE_CPU_READ | NATIVEBUFFER_USAGE_CPU_WRITE | NATIVEBUFFER_USAGE_MEM_DMA);
        OH_NativeWindow_NativeWindowHandleOpt(nw, SET_FORMAT, NATIVEBUFFER_PIXEL_FMT_RGBA_8888);
        OH_NativeWindow_NativeWindowHandleOpt(nw, SET_BUFFER_GEOMETRY,
            static_cast<int32_t>(width_px_), static_cast<int32_t>(height_px_));
    }
    RenderFrameLocked();
}

void PocCodeCanvas::OnSurfaceChanged(OH_NativeXComponent* component, void* window) {
    std::lock_guard<std::mutex> lock(mutex_);
    xcomp_ = component;
    native_window_ = window;
    OH_NativeXComponent_GetXComponentSize(component, window, &width_px_, &height_px_);
    if (native_window_ && width_px_ > 0 && height_px_ > 0) {
        auto* nw = static_cast<OHNativeWindow*>(native_window_);
        OH_NativeWindow_NativeWindowHandleOpt(nw, SET_BUFFER_GEOMETRY,
            static_cast<int32_t>(width_px_), static_cast<int32_t>(height_px_));
    }
    RenderFrameLocked();
}

void PocCodeCanvas::OnSurfaceDestroyed(OH_NativeXComponent*, void*) {
    std::lock_guard<std::mutex> lock(mutex_);
    native_window_ = nullptr;
    width_px_ = 0;
    height_px_ = 0;
}

bool PocCodeCanvas::HitTestLocked(
    double x_px, double y_px,
    uint32_t& out_line_idx, uint32_t& out_char_col,
    uint32_t& out_byte_off, std::string& out_hit_char, std::string& out_token) {
    if (visible_layouts_.empty() || doc_.line_byte_starts.empty()) return false;

    const RenderedLineLayout* target = &visible_layouts_.back();
    for (const auto& lay : visible_layouts_) {
        if (y_px < lay.top_y + lay.height) {
            target = &lay;
            break;
        }
    }
    out_line_idx = target->line_idx;

    static OH_Drawing_FontCollection* shared_fc = OH_Drawing_CreateSharedFontCollection();
    double code_viewport_w = std::max(80.0, static_cast<double>(width_px_) - gutter_width_px_ - 16.0);
    double layout_w = soft_wrap_ ? code_viewport_w : 200000.0;

    // For ultra-long > 4000-byte lines in non-wrap mode, slice first 4096 bytes for interactive typography
    const uint32_t raw_start = doc_.line_byte_starts[out_line_idx];
    const uint32_t raw_len = doc_.line_byte_lengths[out_line_idx];
    const uint32_t capped_len = (!soft_wrap_ && raw_len > 4096) ? 4096 : raw_len;
    ExpandedLineMapping map = BuildExpandedLineMapping(doc_.normalized_utf8.data() + raw_start, capped_len, 4);

    OH_Drawing_Typography* typo = BuildCodeLineTypography(shared_fc, map.expanded_utf8, font_size_px_, layout_w, large_file_lite_mode_);
    double local_x = std::max(0.0, x_px - gutter_width_px_ - 8.0 + (soft_wrap_ ? 0.0 : scroll_x_px_));
    double local_y = std::max(0.0, y_px - target->top_y);

    OH_Drawing_PositionAndAffinity* pa = OH_Drawing_TypographyGetGlyphPositionAtCoordinateWithCluster(typo, local_x, local_y);
    size_t u16_pos = pa ? OH_Drawing_GetPositionFromPositionAndAffinity(pa) : 0;
    if (pa) {
        OH_Drawing_DestroyPositionAndAffinity(pa);
    }
    OH_Drawing_DestroyTypography(typo);

    if (u16_pos >= map.u16_to_raw_char_col.size()) {
        u16_pos = map.u16_to_raw_char_col.size() - 1;
    }
    out_char_col = map.u16_to_raw_char_col[u16_pos];
    out_byte_off = (out_char_col < map.raw_char_col_to_raw_byte.size())
        ? map.raw_char_col_to_raw_byte[out_char_col]
        : capped_len;

    out_hit_char.clear();
    out_token.clear();
    const char* line_ptr = doc_.normalized_utf8.data() + raw_start;
    if (out_char_col < map.total_raw_chars && out_char_col + 1 < map.raw_char_col_to_raw_byte.size()) {
        uint32_t b0 = map.raw_char_col_to_raw_byte[out_char_col];
        uint32_t b1 = map.raw_char_col_to_raw_byte[out_char_col + 1];
        std::string ch(line_ptr + b0, b1 - b0);
        out_hit_char = (ch == "\t") ? "\\t(Tab)" : ch;

        // Extract identifier token around b0
        if (b0 < raw_len && IsIdentByte(static_cast<uint8_t>(line_ptr[b0]))) {
            uint32_t ts = b0;
            while (ts > 0 && IsIdentByte(static_cast<uint8_t>(line_ptr[ts - 1]))) ts--;
            uint32_t te = b1;
            while (te < raw_len && IsIdentByte(static_cast<uint8_t>(line_ptr[te]))) te++;
            out_token.assign(line_ptr + ts, te - ts);
        }
    } else {
        out_hit_char = "<EOL>";
    }
    return true;
}

std::string PocCodeCanvas::ExtractSelectedTextLocked() const {
    if (!has_selection_ || doc_.line_byte_starts.empty()) return "";
    TextPos p0 = std::min(sel_anchor_, sel_focus_);
    TextPos p1 = std::max(sel_anchor_, sel_focus_);
    if (p0 == p1) return "";

    std::string out;
    uint32_t max_lines = std::min<uint32_t>(p1.line_idx, static_cast<uint32_t>(doc_.line_byte_starts.size() - 1));
    for (uint32_t l = p0.line_idx; l <= max_lines; ++l) {
        const char* lp = doc_.normalized_utf8.data() + doc_.line_byte_starts[l];
        uint32_t llen = doc_.line_byte_lengths[l];
        ExpandedLineMapping m = BuildExpandedLineMapping(lp, std::min<uint32_t>(llen, 8192), 4);
        uint32_t c_start = (l == p0.line_idx) ? std::min(p0.char_col, m.total_raw_chars) : 0;
        uint32_t c_end = (l == p1.line_idx) ? std::min(p1.char_col, m.total_raw_chars) : m.total_raw_chars;
        if (c_end > c_start) {
            uint32_t b_start = m.raw_char_col_to_raw_byte[c_start];
            uint32_t b_end = m.raw_char_col_to_raw_byte[c_end];
            out.append(lp + b_start, b_end - b_start);
        }
        if (l < max_lines) out.push_back('\n');
        if (out.size() > 65536) break;
    }
    return out;
}

void PocCodeCanvas::OnTouchEvent(OH_NativeXComponent* component, void* window) {
    OH_NativeXComponent_TouchEvent tev {};
    if (OH_NativeXComponent_GetTouchEvent(component, window, &tev) != OH_NATIVEXCOMPONENT_RESULT_SUCCESS) {
        return;
    }

    CanvasEvent pending_event;
    bool has_event = false;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (tev.numPoints >= 2) {
            double dx = tev.touchPoints[0].x - tev.touchPoints[1].x;
            double dy = tev.touchPoints[0].y - tev.touchPoints[1].y;
            double dist = std::hypot(dx, dy);
            if (!pinch_active_ && dist > 20.0) {
                pinch_active_ = true;
                touch_panning_ = false;
                touch_drag_selecting_ = false;
                pinch_start_dist_ = dist;
                pinch_start_font_px_ = font_size_px_;
                press_generation_++;
                lp_cv_.notify_all();
            } else if (pinch_active_ && tev.type == OH_NATIVEXCOMPONENT_MOVE && pinch_start_dist_ > 20.0) {
                double ratio = dist / pinch_start_dist_;
                font_size_px_ = std::clamp(pinch_start_font_px_ * ratio, 20.0, 68.0);
                RenderFrameLocked();
            }
            if (tev.type == OH_NATIVEXCOMPONENT_UP || tev.type == OH_NATIVEXCOMPONENT_CANCEL) {
                pinch_active_ = false;
                touch_down_ = false;
            }
            return;
        }

        if (tev.type == OH_NATIVEXCOMPONENT_DOWN) {
            pinch_active_ = false;
            touch_down_ = true;
            touch_panning_ = false;
            touch_long_press_fired_ = false;
            touch_drag_selecting_ = false;
            down_x_px_ = tev.x;
            down_y_px_ = tev.y;
            last_x_px_ = tev.x;
            last_y_px_ = tev.y;
            press_generation_++;
            lp_cv_.notify_all();
        } else if (tev.type == OH_NATIVEXCOMPONENT_MOVE && touch_down_ && !pinch_active_) {
            double move_dist = std::hypot(tev.x - down_x_px_, tev.y - down_y_px_);
            if (touch_long_press_fired_) {
                if (move_dist > 14.0 || touch_drag_selecting_) {
                    touch_drag_selecting_ = true;
                    uint32_t l_idx = 0, c_col = 0, b_off = 0;
                    std::string h_char, tok;
                    if (HitTestLocked(tev.x, tev.y, l_idx, c_col, b_off, h_char, tok)) {
                        sel_focus_ = {l_idx, c_col};
                        has_selection_ = !(sel_anchor_ == sel_focus_);
                        RenderFrameLocked();
                        pending_event.type = "DRAG_SELECTING";
                        pending_event.line = l_idx + 1;
                        pending_event.col = c_col;
                        has_event = true;
                    }
                }
            } else {
                if (move_dist > 14.0 || touch_panning_) {
                    touch_panning_ = true;
                    double dy = tev.y - last_y_px_;
                    double dx = tev.x - last_x_px_;
                    double approx_line_h = font_size_px_ * 1.4;
                    scroll_line_float_ -= (dy / std::max(16.0, approx_line_h));
                    if (!soft_wrap_) {
                        scroll_x_px_ = std::max(0.0, scroll_x_px_ - dx);
                    }
                    ClampScrollLocked();
                    double f_ms = 0.0;
                    RenderFrameLocked(&f_ms);
                    pending_event.type = "METRICS";
                    std::ostringstream ms;
                    ms.setf(std::ios::fixed);
                    ms.precision(2);
                    ms << "滚动渲染: 当前帧 " << last_frame_ms_ << " ms | 均值 " << avg_frame_ms_
                       << " ms (~" << static_cast<int>(1000.0 / std::max(1.0, avg_frame_ms_)) << " FPS) | 首行 #"
                       << (static_cast<uint32_t>(scroll_line_float_) + 1);
                    pending_event.metrics = ms.str();
                    has_event = true;
                }
            }
            last_x_px_ = tev.x;
            last_y_px_ = tev.y;
        } else if (tev.type == OH_NATIVEXCOMPONENT_UP || tev.type == OH_NATIVEXCOMPONENT_CANCEL) {
            bool was_tap = (touch_down_ && !touch_panning_ && !touch_long_press_fired_ && !pinch_active_);
            bool was_drag_sel = (touch_down_ && touch_drag_selecting_ && has_selection_);
            touch_down_ = false;
            touch_panning_ = false;
            pinch_active_ = false;
            press_generation_++;
            lp_cv_.notify_all();

            if (was_tap && tev.type == OH_NATIVEXCOMPONENT_UP) {
                uint32_t l_idx = 0, c_col = 0, b_off = 0;
                std::string h_char, tok;
                if (HitTestLocked(tev.x, tev.y, l_idx, c_col, b_off, h_char, tok)) {
                    active_line_idx_ = static_cast<int32_t>(l_idx);
                    highlighted_token_ = tok;
                    has_selection_ = false;
                    RenderFrameLocked();

                    pending_event.type = "TAP";
                    pending_event.line = l_idx + 1;
                    pending_event.col = c_col;
                    pending_event.byte_offset = b_off;
                    pending_event.hit_char = h_char;
                    pending_event.token = tok;
                    has_event = true;
                }
            } else if (was_drag_sel) {
                pending_event.type = "SELECTION_READY";
                pending_event.line = sel_focus_.line_idx + 1;
                pending_event.col = sel_focus_.char_col;
                pending_event.selected_text = ExtractSelectedTextLocked();
                has_event = true;
            }
            touch_long_press_fired_ = false;
            touch_drag_selecting_ = false;
        }
    }

    if (has_event) {
        EmitEvent(pending_event);
    }
}

void PocCodeCanvas::OnMouseEvent(OH_NativeXComponent* component, void* window) {
    OH_NativeXComponent_MouseEvent mev {};
    if (OH_NativeXComponent_GetMouseEvent(component, window, &mev) != OH_NATIVEXCOMPONENT_RESULT_SUCCESS) {
        return;
    }

    CanvasEvent pending_event;
    bool has_event = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (mev.action == OH_NATIVEXCOMPONENT_MOUSE_PRESS) {
            uint32_t l_idx = 0, c_col = 0, b_off = 0;
            std::string h_char, tok;
            bool hit = HitTestLocked(mev.x, mev.y, l_idx, c_col, b_off, h_char, tok);
            down_x_px_ = mev.x;
            down_y_px_ = mev.y;
            mouse_dragging_ = false;
            mouse_drag_button_ = mev.button;

            if (hit) {
                active_line_idx_ = static_cast<int32_t>(l_idx);
                sel_anchor_ = {l_idx, c_col};
                sel_focus_ = {l_idx, c_col};

                if (mev.button == OH_NATIVEXCOMPONENT_LEFT_BUTTON && CheckMouseCtrlModifierPressed(component)) {
                    highlighted_token_ = tok;
                    has_selection_ = false;
                    RenderFrameLocked();
                    pending_event.type = "CTRL_CLICK";
                    pending_event.line = l_idx + 1;
                    pending_event.col = c_col;
                    pending_event.byte_offset = b_off;
                    pending_event.token = tok;
                    pending_event.hit_char = h_char;
                    has_event = true;
                    mouse_drag_button_ = 0;
                }
            }
        } else if (mev.action == OH_NATIVEXCOMPONENT_MOUSE_MOVE &&
                   (mouse_drag_button_ == OH_NATIVEXCOMPONENT_LEFT_BUTTON ||
                    mouse_drag_button_ == OH_NATIVEXCOMPONENT_RIGHT_BUTTON)) {
            if (std::hypot(mev.x - down_x_px_, mev.y - down_y_px_) > 8.0 || mouse_dragging_) {
                mouse_dragging_ = true;
                uint32_t l_idx = 0, c_col = 0, b_off = 0;
                std::string h_char, tok;
                if (HitTestLocked(mev.x, mev.y, l_idx, c_col, b_off, h_char, tok)) {
                    sel_focus_ = {l_idx, c_col};
                    has_selection_ = !(sel_anchor_ == sel_focus_);
                    RenderFrameLocked();
                }
            }
        } else if (mev.action == OH_NATIVEXCOMPONENT_MOUSE_RELEASE) {
            uint32_t l_idx = 0, c_col = 0, b_off = 0;
            std::string h_char, tok;
            bool hit = HitTestLocked(mev.x, mev.y, l_idx, c_col, b_off, h_char, tok);
            if (mouse_dragging_ && has_selection_) {
                pending_event.type = "SELECTION_READY";
                pending_event.line = sel_focus_.line_idx + 1;
                pending_event.col = sel_focus_.char_col;
                pending_event.selected_text = ExtractSelectedTextLocked();
                has_event = true;
            } else if (hit && mouse_drag_button_ == OH_NATIVEXCOMPONENT_RIGHT_BUTTON) {
                RenderFrameLocked();
                pending_event.type = "CONTEXT_MENU";
                pending_event.line = l_idx + 1;
                pending_event.col = c_col;
                pending_event.byte_offset = b_off;
                pending_event.x_px = mev.x;
                pending_event.y_px = mev.y;
                pending_event.token = tok;
                pending_event.hit_char = h_char;
                pending_event.selected_text = has_selection_ ? ExtractSelectedTextLocked() : tok;
                has_event = true;
            } else if (hit && mouse_drag_button_ == OH_NATIVEXCOMPONENT_LEFT_BUTTON) {
                highlighted_token_ = tok;
                has_selection_ = false;
                RenderFrameLocked();
                pending_event.type = "TAP";
                pending_event.line = l_idx + 1;
                pending_event.col = c_col;
                pending_event.byte_offset = b_off;
                pending_event.token = tok;
                pending_event.hit_char = h_char;
                has_event = true;
            }
            mouse_dragging_ = false;
            mouse_drag_button_ = 0;
        }
    }
    if (has_event) {
        EmitEvent(pending_event);
    }
}

void PocCodeCanvas::RenderFrameLocked(double* out_paint_ms) {
    if (!native_window_ || width_px_ == 0 || height_px_ == 0) return;

    auto t0 = Clock::now();
    auto* nw = static_cast<OHNativeWindow*>(native_window_);
    OHNativeWindowBuffer* nw_buf = nullptr;
    int fence_fd = -1;
    if (OH_NativeWindow_NativeWindowRequestBuffer(nw, &nw_buf, &fence_fd) != 0 || !nw_buf) {
        return;
    }
    if (fence_fd >= 0) {
        struct pollfd pfd {fence_fd, POLLIN, 0};
        ::poll(&pfd, 1, 3000);
        ::close(fence_fd);
    }

    BufferHandle* bh = OH_NativeWindow_GetBufferHandleFromNative(nw_buf);
    if (!bh || bh->fd < 0 || bh->size <= 0 || bh->stride <= 0) {
        OH_NativeWindow_NativeWindowAbortBuffer(nw, nw_buf);
        return;
    }

    void* pixels = ::mmap(bh->virAddr, static_cast<size_t>(bh->size), PROT_READ | PROT_WRITE, MAP_SHARED, bh->fd, 0);
    if (pixels == MAP_FAILED || !pixels) {
        OH_NativeWindow_NativeWindowAbortBuffer(nw, nw_buf);
        return;
    }

    OH_Drawing_Image_Info img_info {
        .width = bh->width,
        .height = bh->height,
        .colorType = COLOR_FORMAT_RGBA_8888,
        .alphaType = ALPHA_FORMAT_PREMUL
    };
    OH_Drawing_Bitmap* bitmap = OH_Drawing_BitmapCreateFromPixels(&img_info, pixels, static_cast<uint32_t>(bh->stride));
    OH_Drawing_Canvas* canvas = OH_Drawing_CanvasCreate();
    OH_Drawing_CanvasBind(canvas, bitmap);

    // 1. Background & fixed gutter background
    OH_Drawing_CanvasClear(canvas, 0xFF0F141BU);
    size_t total_lines = doc_.line_byte_starts.size();
    uint32_t digits = std::max<uint32_t>(3, static_cast<uint32_t>(std::to_string(total_lines).size()));
    gutter_width_px_ = std::max(108.0, digits * (font_size_px_ * 0.62) + 32.0);
    DrawSolidRect(canvas, 0.0f, 0.0f, static_cast<float>(gutter_width_px_), static_cast<float>(bh->height), 0xFF161D27U);
    DrawSolidRect(canvas, static_cast<float>(gutter_width_px_ - 1.5), 0.0f,
                  static_cast<float>(gutter_width_px_), static_cast<float>(bh->height), 0xFF283445U);

    static OH_Drawing_FontCollection* shared_fc = OH_Drawing_CreateSharedFontCollection();
    const char* families[] = {"monospace", "HarmonyOS Sans"};

    visible_layouts_.clear();
    if (total_lines > 0) {
        uint32_t first_line = std::min<uint32_t>(static_cast<uint32_t>(scroll_line_float_),
                                                 static_cast<uint32_t>(total_lines - 1));
        double code_x_base = gutter_width_px_ + 8.0;
        double code_viewport_w = std::max(80.0, static_cast<double>(bh->width) - code_x_base - 8.0);
        double layout_w = soft_wrap_ ? code_viewport_w : 200000.0;

        TextPos sel_min = std::min(sel_anchor_, sel_focus_);
        TextPos sel_max = std::max(sel_anchor_, sel_focus_);

        double cur_y = 6.0;
        for (uint32_t l = first_line; l < total_lines && cur_y < static_cast<double>(bh->height); ++l) {
            const uint32_t raw_start = doc_.line_byte_starts[l];
            const uint32_t raw_len = doc_.line_byte_lengths[l];
            const uint32_t capped_len = (!soft_wrap_ && raw_len > 4096) ? 4096 : raw_len;
            const char* line_ptr = doc_.normalized_utf8.data() + raw_start;

            ExpandedLineMapping map = BuildExpandedLineMapping(line_ptr, capped_len, 4);
            OH_Drawing_Typography* typo = BuildCodeLineTypography(shared_fc, map.expanded_utf8, font_size_px_, layout_w, large_file_lite_mode_);
            double row_h = std::max(font_size_px_ * 1.35, OH_Drawing_TypographyGetHeight(typo));

            // Active physical line highlight bar
            if (static_cast<int32_t>(l) == active_line_idx_) {
                DrawSolidRect(canvas, 0.0f, static_cast<float>(cur_y),
                              static_cast<float>(bh->width), static_cast<float>(cur_y + row_h), 0xFF1D293AU);
                DrawSolidRect(canvas, 0.0f, static_cast<float>(cur_y),
                              6.0f, static_cast<float>(cur_y + row_h), 0xFF38BDF8U);
            }

            // Draw physical line number ONLY on the first visual line of this physical line
            // (When soft-wrap wraps into multiple visual rows, row_h expands automatically while gutter prints once at top!)
            {
                OH_Drawing_TypographyStyle* gs = OH_Drawing_CreateTypographyStyle();
                OH_Drawing_SetTypographyTextAlign(gs, TEXT_ALIGN_RIGHT);
                OH_Drawing_TypographyCreate* gh = OH_Drawing_CreateTypographyHandler(gs, shared_fc);
                OH_Drawing_TextStyle* gts = OH_Drawing_CreateTextStyle();
                OH_Drawing_SetTextStyleColor(gts, static_cast<int32_t>(l) == active_line_idx_ ? 0xFF38BDF8U : 0xFF6B7B93U);
                OH_Drawing_SetTextStyleFontSize(gts, font_size_px_ * 0.88);
                OH_Drawing_SetTextStyleFontHeight(gts, 1.35);
                OH_Drawing_SetTextStyleFontFamilies(gts, 2, families);
                OH_Drawing_TypographyHandlerPushTextStyle(gh, gts);
                std::string num_str = std::to_string(l + 1);
                OH_Drawing_TypographyHandlerAddText(gh, num_str.c_str());
                OH_Drawing_TypographyHandlerPopTextStyle(gh);
                OH_Drawing_Typography* gtypo = OH_Drawing_CreateTypography(gh);
                OH_Drawing_TypographyLayout(gtypo, gutter_width_px_ - 16.0);
                OH_Drawing_TypographyPaint(gtypo, canvas, 4.0, cur_y + 2.0);
                OH_Drawing_DestroyTypography(gtypo);
                OH_Drawing_DestroyTextStyle(gts);
                OH_Drawing_DestroyTypographyHandler(gh);
                OH_Drawing_DestroyTypographyStyle(gs);
            }

            // Clip code viewport to the right of the fixed line-number gutter!
            OH_Drawing_CanvasSave(canvas);
            OH_Drawing_Rect* clip = OH_Drawing_RectCreate(
                static_cast<float>(gutter_width_px_), static_cast<float>(cur_y),
                static_cast<float>(bh->width), static_cast<float>(cur_y + row_h));
            OH_Drawing_CanvasClipRect(canvas, clip, INTERSECT, false);
            OH_Drawing_RectDestroy(clip);

            double draw_x = code_x_base - (soft_wrap_ ? 0.0 : scroll_x_px_);

            // Highlight all same-token occurrences in current file viewport (PRD 9.2 single-tap behavior!)
            if (!highlighted_token_.empty() && capped_len >= highlighted_token_.size()) {
                size_t search_pos = 0;
                std::string raw_slice(line_ptr, capped_len);
                while ((search_pos = raw_slice.find(highlighted_token_, search_pos)) != std::string::npos) {
                    size_t end_pos = search_pos + highlighted_token_.size();
                    bool left_ok = (search_pos == 0 || !IsIdentByte(static_cast<uint8_t>(raw_slice[search_pos - 1])));
                    bool right_ok = (end_pos == raw_slice.size() || !IsIdentByte(static_cast<uint8_t>(raw_slice[end_pos])));
                    if (left_ok && right_ok) {
                        // Convert byte offsets -> raw_char_col -> UTF-16 range
                        auto it_s = std::lower_bound(map.raw_char_col_to_raw_byte.begin(),
                                                     map.raw_char_col_to_raw_byte.end(), static_cast<uint32_t>(search_pos));
                        auto it_e = std::lower_bound(map.raw_char_col_to_raw_byte.begin(),
                                                     map.raw_char_col_to_raw_byte.end(), static_cast<uint32_t>(end_pos));
                        size_t c_s = static_cast<size_t>(it_s - map.raw_char_col_to_raw_byte.begin());
                        size_t c_e = static_cast<size_t>(it_e - map.raw_char_col_to_raw_byte.begin());
                        if (c_e > c_s && c_e < map.raw_char_col_to_u16.size()) {
                            OH_Drawing_TextBox* tb = OH_Drawing_TypographyGetRectsForRange(
                                typo, map.raw_char_col_to_u16[c_s], map.raw_char_col_to_u16[c_e],
                                RECT_HEIGHT_STYLE_MAX, RECT_WIDTH_STYLE_TIGHT);
                            if (tb) {
                                size_t n_box = OH_Drawing_GetSizeOfTextBox(tb);
                                for (size_t bi = 0; bi < n_box; ++bi) {
                                    DrawSolidRect(canvas,
                                        static_cast<float>(draw_x + OH_Drawing_GetLeftFromTextBox(tb, static_cast<int>(bi))),
                                        static_cast<float>(cur_y + OH_Drawing_GetTopFromTextBox(tb, static_cast<int>(bi))),
                                        static_cast<float>(draw_x + OH_Drawing_GetRightFromTextBox(tb, static_cast<int>(bi))),
                                        static_cast<float>(cur_y + OH_Drawing_GetBottomFromTextBox(tb, static_cast<int>(bi))),
                                        0x6638BDF8U);
                                }
                                OH_Drawing_TypographyDestroyTextBox(tb);
                            }
                        }
                    }
                    search_pos = end_pos;
                }
            }

            // Highlight cross-line character-level drag selection via GetRectsForRange
            if (has_selection_ && l >= sel_min.line_idx && l <= sel_max.line_idx) {
                uint32_t cs = (l == sel_min.line_idx) ? std::min(sel_min.char_col, map.total_raw_chars) : 0;
                uint32_t ce = (l == sel_max.line_idx) ? std::min(sel_max.char_col, map.total_raw_chars) : map.total_raw_chars;
                if (ce > cs) {
                    OH_Drawing_TextBox* tb = OH_Drawing_TypographyGetRectsForRange(
                        typo, map.raw_char_col_to_u16[cs], map.raw_char_col_to_u16[ce],
                        RECT_HEIGHT_STYLE_MAX, RECT_WIDTH_STYLE_TIGHT);
                    if (tb) {
                        size_t n_box = OH_Drawing_GetSizeOfTextBox(tb);
                        for (size_t bi = 0; bi < n_box; ++bi) {
                            DrawSolidRect(canvas,
                                static_cast<float>(draw_x + OH_Drawing_GetLeftFromTextBox(tb, static_cast<int>(bi))),
                                static_cast<float>(cur_y + OH_Drawing_GetTopFromTextBox(tb, static_cast<int>(bi))),
                                static_cast<float>(draw_x + OH_Drawing_GetRightFromTextBox(tb, static_cast<int>(bi))),
                                static_cast<float>(cur_y + OH_Drawing_GetBottomFromTextBox(tb, static_cast<int>(bi))),
                                0x882563EBU);
                        }
                        OH_Drawing_TypographyDestroyTextBox(tb);
                    }
                }
            }

            OH_Drawing_TypographyPaint(typo, canvas, draw_x, cur_y);
            OH_Drawing_CanvasRestore(canvas);
            OH_Drawing_DestroyTypography(typo);

            visible_layouts_.push_back({l, cur_y, row_h, std::move(map)});
            cur_y += row_h;
        }
    }

    OH_Drawing_CanvasDestroy(canvas);
    OH_Drawing_BitmapDestroy(bitmap);
    ::munmap(pixels, static_cast<size_t>(bh->size));

    Region dirty {nullptr, 0};
    OH_NativeWindow_NativeWindowFlushBuffer(nw, nw_buf, -1, dirty);

    double elapsed = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    last_frame_ms_ = elapsed;
    frame_sample_count_++;
    avg_frame_ms_ = (frame_sample_count_ == 1)
        ? elapsed
        : (avg_frame_ms_ * 0.85 + elapsed * 0.15);
    if (out_paint_ms) {
        *out_paint_ms = elapsed;
    }
}

} // namespace codereader::poc
