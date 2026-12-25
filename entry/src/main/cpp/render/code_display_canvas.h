#ifndef CODEREADER_RENDER_CODE_DISPLAY_CANVAS_H
#define CODEREADER_RENDER_CODE_DISPLAY_CANVAS_H

#include <ace/xcomponent/native_interface_xcomponent.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <native_drawing/drawing_text_declaration.h>
#include <native_drawing/drawing_types.h>
#include <native_vsync/native_vsync.h>
#include <native_window/external_window.h>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "parser/syntax_types.h"
#include "render/fold_projection_map.h"
#include "render/typography_lru_cache.h"
#include "text/document_buffer.h"
#include "text/line_column_mapper.h"

namespace codereader::render {

enum class GitMarkerKind : uint8_t { ADD = 0, MOD = 1, DEL = 2 };

struct GitGutterMarker {
    GitMarkerKind kind = GitMarkerKind::MOD;
    uint32_t start_line = 1; // 1-based physical line (0 allowed for DEL at top of file)
    uint32_t end_line = 1;   // 1-based inclusive
};

struct ViewportEvent {
    std::string type; // "TAP" | "CONTEXT_MENU" | "DRAG_SELECTING" | "SELECTION_READY" | "CTRL_CLICK" | "PINCH_ZOOM" | "SCROLL_STATE" | "FOLD_CHANGED" | "PANE_FOCUS"
    int32_t pane_id = 0;
    std::string doc_key;
    uint32_t line = 1;       // 1-based physical line
    uint32_t col = 0;        // 0-based Unicode char column
    uint32_t byte_offset = 0;
    double x_px = 0.0;
    double y_px = 0.0;
    double x_vp = 0.0;
    double y_vp = 0.0;
    std::string token;
    std::string hit_char;
    std::string selected_text;
    double font_size_fp = 14.0;
    uint32_t top_physical_line = 1; // 1-based
    double top_line_sub_px = 0.0;
    double scroll_x_px = 0.0;
    uint32_t active_line = 1; // 1-based
    std::string metrics;
    bool has_collapsed_ranges = false;
    std::vector<FoldRange> collapsed_ranges;

    std::string ToJson() const;
};

struct LineTypoCacheKey {
    uint64_t doc_epoch = 0;
    uint64_t syntax_epoch = 0;
    uint32_t line_idx = 0;
    uint32_t font_px_half_step = 0;
    uint32_t wrap_width_px_bucket = 0;
    bool is_dark_theme = true;
    bool lite_plain_color = false;
    uint32_t h_window_bucket = 0;

    bool operator==(const LineTypoCacheKey& o) const {
        return doc_epoch == o.doc_epoch &&
               syntax_epoch == o.syntax_epoch &&
               line_idx == o.line_idx &&
               font_px_half_step == o.font_px_half_step &&
               wrap_width_px_bucket == o.wrap_width_px_bucket &&
               is_dark_theme == o.is_dark_theme &&
               lite_plain_color == o.lite_plain_color &&
               h_window_bucket == o.h_window_bucket;
    }
};

struct LineTypoCacheKeyHash {
    size_t operator()(const LineTypoCacheKey& k) const {
        size_t h = std::hash<uint64_t>{}(k.doc_epoch);
        auto mix = [&h](size_t v) {
            h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        };
        mix(std::hash<uint64_t>{}(k.syntax_epoch));
        mix(std::hash<uint32_t>{}(k.line_idx));
        mix(std::hash<uint32_t>{}(k.font_px_half_step));
        mix(std::hash<uint32_t>{}(k.wrap_width_px_bucket));
        mix(std::hash<uint32_t>{}((k.is_dark_theme ? 1U : 0U) | (k.lite_plain_color ? 2U : 0U)));
        mix(std::hash<uint32_t>{}(k.h_window_bucket));
        return h;
    }
};

struct CachedLineTypography {
    OH_Drawing_Typography* code_typo = nullptr;
    OH_Drawing_Typography* gutter_typo = nullptr;
    double row_height_px = 0.0;
    double line_max_width_px = 0.0;
    uint32_t window_start_char_col = 0;
    uint32_t window_end_char_col = 0;
    double window_prefix_px = 0.0;
    text::ExpandedLineMapping mapping;

    CachedLineTypography() = default;
    CachedLineTypography(CachedLineTypography&& other) noexcept;
    CachedLineTypography& operator=(CachedLineTypography&& other) noexcept;
    CachedLineTypography(const CachedLineTypography&) = delete;
    CachedLineTypography& operator=(const CachedLineTypography&) = delete;
    ~CachedLineTypography();

    void Release();
};

class CodeDisplayCanvas {
public:
    explicit CodeDisplayCanvas(int32_t pane_id, std::string surface_id);
    ~CodeDisplayCanvas();
    CodeDisplayCanvas(const CodeDisplayCanvas&) = delete;
    CodeDisplayCanvas& operator=(const CodeDisplayCanvas&) = delete;
    CodeDisplayCanvas(CodeDisplayCanvas&&) = delete;
    CodeDisplayCanvas& operator=(CodeDisplayCanvas&&) = delete;

    static CodeDisplayCanvas& Instance();

    int32_t PaneId() const { return pane_id_; }
    const std::string& SurfaceId() const { return surface_id_; }

    void BindXComponent(OH_NativeXComponent* xcomp);
    void SetEventCallback(std::function<void(const ViewportEvent&)> cb);

    std::string BindDocument(
        const std::string& doc_key,
        uint32_t top_physical_line_1based,
        double top_line_sub_px,
        double scroll_x_px,
        uint32_t active_line_1based,
        bool soft_wrap,
        double font_size_fp,
        bool is_dark_theme,
        double density_px_per_vp);

    std::string SetConfig(
        bool soft_wrap,
        double font_size_fp,
        bool is_dark_theme,
        double density_px_per_vp);

    std::string ScrollByDelta(double delta_x_px, double delta_y_px);
    std::string GotoLine(uint32_t line_1based);
    std::string GotoLineAndCol(uint32_t line_1based, uint32_t col_0based);
    std::string GetSelectionText() const;
    void ClearSelection();

    // M3 Folding & Syntax Notifications
    void NotifySyntaxUpdated(const std::string& doc_key);
    std::string ToggleFoldAtLine(const std::string& doc_key, uint32_t start_line_1based);
    std::string SetCollapsedRanges(const std::string& doc_key, const std::string& ranges_json);
    std::string ExpandOrCollapseAll(const std::string& doc_key, bool collapse_all);
    void ClearFoldStateForDoc(const std::string& doc_key);
    void ClearFoldStateByPrefix(const std::string& prefix);

    // Phase 1 Git Gutter Change Markers
    void SetGitGutterMarkers(const std::string& doc_key, const std::string& markers_json);
    void ClearGitGutterMarkersForDoc(const std::string& doc_key);
    void ClearGitGutterMarkersByPrefix(const std::string& prefix);

    std::string CurrentDocKey() const;
    void CenterMatchIfCurrent(
        const std::string& doc_key,
        uint32_t line_idx_0based,
        uint32_t start_char_col,
        uint32_t end_char_col);
    void RefreshIfCurrent(const std::string& doc_key);
    void InvalidateDocumentEpoch(uint64_t doc_epoch);

    // XComponent callbacks
    void OnSurfaceCreated(OH_NativeXComponent* component, void* window);
    void OnSurfaceChanged(OH_NativeXComponent* component, void* window);
    void OnSurfaceDestroyed(OH_NativeXComponent* component, void* window);
    void OnTouchEvent(OH_NativeXComponent* component, void* window);
    void OnMouseEvent(OH_NativeXComponent* component, void* window);
    void OnVSyncFrame(long long timestamp);

private:
    struct TextPos {
        uint32_t line_idx = 0;
        uint32_t char_col = 0;
        bool operator<(const TextPos& o) const {
            return line_idx != o.line_idx ? line_idx < o.line_idx : char_col < o.char_col;
        }
        bool operator==(const TextPos& o) const {
            return line_idx == o.line_idx && char_col == o.char_col;
        }
    };

    struct VisibleLineEntry {
        uint32_t line_idx = 0;
        double top_y = 0.0;
        double height = 0.0;
        uint32_t window_start_char_col = 0;
        double window_prefix_px = 0.0;
    };

    struct ShadowFrameState {
        bool valid = false;
        uint64_t doc_epoch = 0;
        uint64_t syntax_epoch = 0;
        uint64_t state_mutation_seq = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        double gutter_width_px = 0.0;
        double scroll_x_px = 0.0;
        double overscroll_x_px = 0.0;
        double font_size_px = 0.0;
        bool is_dark_theme = true;
        bool soft_wrap = false;
        const void* search_index_ptr = nullptr;
        int32_t search_active_index = -1;
        std::vector<std::pair<uint32_t, int32_t>> line_y_entries;
    };

    struct MappedBufferEntry {
        void* ptr = nullptr;
        size_t size = 0;
        int fd = -1;
        int32_t stride = 0;
    };

    void ApplyHighRefreshRateLocked();
    bool EnsureShadowBufferLocked(uint32_t w, uint32_t h);
    void DestroyShadowBufferLocked();
    void UnmapAllBuffersLocked();
    void EnsureReusableDrawingPrimitivesLocked();
    void DestroyReusableDrawingPrimitivesLocked();
    void SetReusableRectLocked(float l, float t, float r, float b);
    void DrawSolidRectLocked(OH_Drawing_Canvas* canvas, float l, float t, float r, float b, uint32_t argb);
    void DrawBorderRectLocked(
        OH_Drawing_Canvas* canvas,
        float l,
        float t,
        float r,
        float b,
        uint32_t argb,
        float width_px);
    void PaintTextBoxesForCharRangeLocked(
        OH_Drawing_Canvas* canvas,
        OH_Drawing_Typography* typo,
        const text::ExpandedLineMapping& mapping,
        uint32_t window_start_col,
        uint32_t global_start_col,
        uint32_t global_end_col,
        double draw_x,
        double cur_y,
        uint32_t fill_argb,
        uint32_t border_argb = 0,
        float border_width = 0.0f);
    void EnsureCachedChevronsLocked(OH_Drawing_FontCollection* font_col);
    void DestroyCachedChevronsLocked();

    void RequestVSyncLocked();
    void RenderFrameLocked();
    void StopFlingLocked();
    void ResetOverscrollLocked();
    bool HasOverscrollLocked() const;
    bool StepFlingLocked(double dt_sec);
    bool StepSpringLocked(double dt_sec);
    void UpdateFontMetricsLocked();
    void UpdateGutterWidthLocked();
    void ClampScrollLocked();
    double ComputeMaxScrollXLocked() const;
    double ComputeAvailableDownScrollPxLocked(double code_viewport_w, double max_needed_px);
    void ScrollVerticalLocked(double delta_y_px);
    double ScrollVerticalWithOverflowLocked(double delta_y_px);
    double ScrollHorizontalWithOverflowLocked(double delta_x_px);
    void ApplyTouchPanDeltaLocked(double finger_dx_px, double finger_dy_px);
    void CenterTargetLocked(uint32_t line_idx_0, uint32_t start_col, uint32_t end_col);
    void SyncSyntaxAndFoldMapLocked();
    const FoldRange* FindFoldableRangeLocked(uint32_t start_line_1based) const;
    bool ToggleFoldLocked(uint32_t start_line_1based, std::vector<FoldRange>& out_collapsed);
    std::string BuildFoldResultJsonLocked(bool ok, const std::vector<FoldRange>& collapsed) const;
    void UpdateBracketHighlightLocked(uint32_t line_idx_0, uint32_t char_col_0);
    bool TryHandleFoldChevronTapLocked(double x_px, double y_px, ViewportEvent& out_ev);

    CachedLineTypography* GetOrBuildCachedLineLocked(uint32_t line_idx, double code_viewport_w);
    double GetLineRowHeightLocked(uint32_t line_idx, double code_viewport_w);

    bool HitTestLocked(
        double x_px,
        double y_px,
        uint32_t& out_line_idx,
        uint32_t& out_char_col,
        uint32_t& out_byte_off,
        std::string& out_hit_char,
        std::string& out_token);

    std::string ExtractSelectedTextLocked() const;
    std::string BuildStateSummaryJsonLocked(bool ok = true) const;
    ViewportEvent BuildScrollStateEventLocked() const;
    void EmitEvent(const ViewportEvent& ev);
    void LongPressWorkerLoop();

    int32_t pane_id_ = 0;
    std::string surface_id_;

    mutable std::mutex mutex_;
    OH_NativeXComponent* xcomp_ = nullptr;
    void* native_window_ = nullptr;
    uint64_t width_px_ = 0;
    uint64_t height_px_ = 0;

    OH_NativeVSync* vsync_ = nullptr;
    std::atomic<bool> vsync_requested_{false};

    std::shared_ptr<const text::DocumentBuffer> doc_;
    std::string doc_key_;

    bool soft_wrap_ = false;
    bool is_dark_theme_ = true;
    double font_size_fp_ = 14.0;
    double density_px_per_vp_ = 3.0;
    double font_size_px_ = 42.0;
    double gutter_width_px_ = 120.0;

    uint32_t top_line_idx_ = 0;
    double top_line_sub_px_ = 0.0;
    double scroll_x_px_ = 0.0;
    int32_t active_line_idx_ = 0;

    std::string highlighted_token_;
    bool has_selection_ = false;
    TextPos sel_anchor_{0, 0};
    TextPos sel_focus_{0, 0};

    // M3 Fold & Bracket Matching state
    double chevron_reserve_px_ = 28.0;
    std::vector<FoldRange> foldable_ranges_;
    std::unordered_map<std::string, std::vector<FoldRange>> collapsed_by_doc_;
    FoldProjectionMap fold_map_;

    // Phase 1 Git Gutter Change Markers keyed by docKey
    std::unordered_map<std::string, std::vector<GitGutterMarker>> git_markers_by_doc_;

    bool has_bracket_highlight_ = false;
    TextPos bracket_primary_{0, 0};
    TextPos bracket_partner_{0, 0};
    bool bracket_is_matched_ = false;

    LruCache256<LineTypoCacheKey, CachedLineTypography, LineTypoCacheKeyHash> typo_cache_{512};
    std::vector<VisibleLineEntry> visible_lines_;

    // Plan A Pillar 1: Cached CPU RAM shadow framebuffer (eliminates DMA CPU reads)
    std::vector<uint8_t> shadow_pixels_;
    uint32_t shadow_width_ = 0;
    uint32_t shadow_height_ = 0;
    uint32_t shadow_stride_ = 0;
    OH_Drawing_Bitmap* shadow_bitmap_ = nullptr;
    OH_Drawing_Canvas* shadow_canvas_ = nullptr;

    // Plan A Pillar 2: Integer-snapped incremental vertical scroll pixel reuse
    uint64_t state_mutation_seq_ = 1;
    ShadowFrameState last_shadow_state_;

    // Plan A Pillar 3: Persistent mmap cache per OHNativeWindowBuffer*
    std::unordered_map<OHNativeWindowBuffer*, MappedBufferEntry> mapped_buffers_;

    // Plan A Pillar 4: Reusable drawing primitives & cached fold chevrons / badge
    OH_Drawing_Brush* reusable_brush_ = nullptr;
    OH_Drawing_Pen* reusable_pen_ = nullptr;
    OH_Drawing_Rect* reusable_rect_ = nullptr;
    OH_Drawing_Typography* chevron_expanded_typo_ = nullptr;
    OH_Drawing_Typography* chevron_collapsed_typo_ = nullptr;
    OH_Drawing_Typography* chevron_expanded_active_typo_ = nullptr;
    OH_Drawing_Typography* chevron_collapsed_active_typo_ = nullptr;
    OH_Drawing_Typography* fold_badge_typo_ = nullptr;
    double cached_chevron_font_px_ = -1.0;
    bool cached_chevron_dark_ = true;

    uint32_t last_emitted_top_line_ = 0;
    std::chrono::steady_clock::time_point last_scroll_event_emit_{};
    double last_frame_ms_ = 0.0;
    double avg_frame_ms_ = 0.0;
    uint32_t frame_sample_count_ = 0;

    // Touch & mouse state machine
    struct TouchVelocitySample {
        std::chrono::steady_clock::time_point time;
        double x_px = 0.0;
        double y_px = 0.0;
    };

    bool touch_down_ = false;
    bool touch_panning_ = false;
    bool touch_long_press_fired_ = false;
    bool touch_drag_selecting_ = false;
    bool pinch_active_ = false;
    bool touch_stopped_active_fling_ = false;
    double down_x_px_ = 0.0;
    double down_y_px_ = 0.0;
    double last_x_px_ = 0.0;
    double last_y_px_ = 0.0;
    double pinch_start_dist_ = 0.0;
    double pinch_start_font_fp_ = 14.0;
    uint64_t press_generation_ = 0;

    // Single-finger touch inertial fling state (wheel scroll always stops immediately)
    std::deque<TouchVelocitySample> touch_velocity_samples_;
    bool fling_active_ = false;
    double fling_vx_px_per_sec_ = 0.0;
    double fling_vy_px_per_sec_ = 0.0;
    std::chrono::steady_clock::time_point last_fling_tick_;

    // Boundary overscroll & critically-damped spring-back state (4 edges: top/bottom/left/right)
    double overscroll_x_px_ = 0.0;
    double overscroll_y_px_ = 0.0;
    double spring_vx_px_per_sec_ = 0.0;
    double spring_vy_px_per_sec_ = 0.0;
    bool spring_active_ = false;
    double max_measured_line_width_px_ = 0.0;

    bool mouse_dragging_ = false;
    uint32_t mouse_drag_button_ = 0;

    std::condition_variable lp_cv_;
    bool stop_worker_ = false;
    std::thread lp_thread_;

    std::mutex cb_mutex_;
    std::function<void(const ViewportEvent&)> event_cb_;
};

class CodeDisplayCanvasManager {
public:
    static CodeDisplayCanvasManager& Instance();

    CodeDisplayCanvas& Primary(); // pane 0 ("cr_code_surface")
    CodeDisplayCanvas& GetByPaneId(int32_t pane_id); // 0 or 1 (clamps unknown to 0)
    CodeDisplayCanvas* FindByXComponent(OH_NativeXComponent* xcomp);

    void BindXComponent(const std::string& surface_id, OH_NativeXComponent* xcomp);
    void SetEventCallback(std::function<void(const ViewportEvent&)> cb);

    // Broadcast helpers across all instantiated panes
    void NotifySyntaxUpdated(const std::string& doc_key);
    void RefreshIfCurrent(const std::string& doc_key);
    void InvalidateDocumentEpoch(uint64_t doc_epoch);
    void ClearFoldStateForDoc(const std::string& doc_key);
    void ClearFoldStateByPrefix(const std::string& prefix);
    void ClearGitGutterMarkersForDoc(const std::string& doc_key);
    void ClearGitGutterMarkersByPrefix(const std::string& prefix);
    void CenterMatchIfCurrent(
        const std::string& doc_key,
        uint32_t line_idx_0based,
        uint32_t start_char_col,
        uint32_t end_char_col,
        int32_t preferred_pane_id = -1);

private:
    CodeDisplayCanvasManager() = default;
    int32_t ResolvePaneIdForSurface(const std::string& surface_id) const;
    CodeDisplayCanvas* GetOrCreateLocked(int32_t pane_id);

    mutable std::mutex mgr_mu_;
    std::unordered_map<int32_t, std::unique_ptr<CodeDisplayCanvas>> panes_;
    std::unordered_map<OH_NativeXComponent*, int32_t> xcomp_to_pane_;
    std::function<void(const ViewportEvent&)> shared_event_cb_;
};

} // namespace codereader::render

#endif // CODEREADER_RENDER_CODE_DISPLAY_CANVAS_H
