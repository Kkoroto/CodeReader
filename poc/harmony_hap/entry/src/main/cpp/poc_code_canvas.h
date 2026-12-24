#pragma once

#include <ace/xcomponent/native_interface_xcomponent.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "poc_core.h"

namespace codereader::poc {

struct CanvasEvent {
    std::string type; // "TAP" | "CONTEXT_MENU" | "DRAG_SELECTING" | "SELECTION_READY" | "CTRL_CLICK" | "METRICS"
    uint32_t line = 1; // 1-based physical line
    uint32_t col = 0;  // 0-based Unicode char column
    uint32_t byte_offset = 0;
    double x_px = 0.0;
    double y_px = 0.0;
    std::string token;
    std::string hit_char;
    std::string selected_text;
    std::string metrics;
};

class PocCodeCanvas {
public:
    static PocCodeCanvas& Instance();

    void BindXComponent(OH_NativeXComponent* xcomp);
    void SetEventCallback(std::function<void(const CanvasEvent&)> cb);

    std::string LoadPrecisionSample();
    std::string LoadFileFromPath(const std::string& path);
    std::string LoadSyntheticStressDocument(uint32_t size_mb);

    std::string SetSoftWrap(bool enabled);
    std::string AdjustFontSize(double delta_px);
    std::string JumpToLine(uint32_t line_1based);

    // XComponent callbacks
    void OnSurfaceCreated(OH_NativeXComponent* component, void* window);
    void OnSurfaceChanged(OH_NativeXComponent* component, void* window);
    void OnSurfaceDestroyed(OH_NativeXComponent* component, void* window);
    void OnTouchEvent(OH_NativeXComponent* component, void* window);
    void OnMouseEvent(OH_NativeXComponent* component, void* window);

private:
    PocCodeCanvas();
    ~PocCodeCanvas();

    struct TextPos {
        uint32_t line_idx = 0; // 0-based line index
        uint32_t char_col = 0; // 0-based Unicode char column
        bool operator<(const TextPos& o) const {
            return line_idx != o.line_idx ? line_idx < o.line_idx : char_col < o.char_col;
        }
        bool operator==(const TextPos& o) const {
            return line_idx == o.line_idx && char_col == o.char_col;
        }
    };

    struct RenderedLineLayout {
        uint32_t line_idx = 0;
        double top_y = 0.0;
        double height = 0.0;
        ExpandedLineMapping mapping;
    };

    void RenderFrameLocked(double* out_paint_ms = nullptr);
    bool HitTestLocked(double x_px, double y_px, uint32_t& out_line_idx, uint32_t& out_char_col,
                       uint32_t& out_byte_off, std::string& out_hit_char, std::string& out_token);
    std::string ExtractSelectedTextLocked() const;
    void ClampScrollLocked();
    void EmitEvent(const CanvasEvent& ev);
    void LongPressWorkerLoop();

    mutable std::mutex mutex_;
    OH_NativeXComponent* xcomp_ = nullptr;
    void* native_window_ = nullptr;
    uint64_t width_px_ = 0;
    uint64_t height_px_ = 0;

    DecodedDocument doc_;
    bool large_file_lite_mode_ = false;
    bool soft_wrap_ = false;
    double font_size_px_ = 34.0;
    double gutter_width_px_ = 128.0;
    double scroll_line_float_ = 0.0;
    double scroll_x_px_ = 0.0;

    int32_t active_line_idx_ = 0;
    std::string highlighted_token_;
    bool has_selection_ = false;
    TextPos sel_anchor_{0, 0};
    TextPos sel_focus_{0, 0};

    std::vector<RenderedLineLayout> visible_layouts_;
    double last_frame_ms_ = 0.0;
    double avg_frame_ms_ = 0.0;
    uint32_t frame_sample_count_ = 0;

    // Touch & mouse state machine
    bool touch_down_ = false;
    bool touch_panning_ = false;
    bool touch_long_press_fired_ = false;
    bool touch_drag_selecting_ = false;
    bool pinch_active_ = false;
    double down_x_px_ = 0.0;
    double down_y_px_ = 0.0;
    double last_x_px_ = 0.0;
    double last_y_px_ = 0.0;
    double pinch_start_dist_ = 0.0;
    double pinch_start_font_px_ = 34.0;
    uint64_t press_generation_ = 0;

    bool mouse_dragging_ = false;
    uint32_t mouse_drag_button_ = 0;

    std::condition_variable lp_cv_;
    bool stop_worker_ = false;
    std::thread lp_thread_;

    std::mutex cb_mutex_;
    std::function<void(const CanvasEvent&)> event_cb_;
};

} // namespace codereader::poc
