#pragma once

#include <gtk/gtk.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/document.hpp"
#include "core/extension.hpp"
#include "core/persistence.hpp"
#include "core/search.hpp"
#include "core/worker.hpp"
#include "ui/page_view.hpp"
#include "ui/theme.hpp"

namespace ag::ui {

struct AsyncGate {
    std::atomic<bool> alive{true};
};

struct ParsedBinding {
    guint keyval = 0;
    GdkModifierType mods = static_cast<GdkModifierType>(0);
    std::string command;
};

struct OutlineEntry {
    std::string title;
    int page = -1;
    float x = 0.0F;
    float y = 0.0F;
    int depth = 0;
};

class AppWindow final : public ag::ExtensionHost {
public:
    explicit AppWindow(GtkApplication* app);
    ~AppWindow() override;

    AppWindow(const AppWindow&) = delete;
    AppWindow& operator=(const AppWindow&) = delete;

    GtkWindow* window() const { return GTK_WINDOW(window_); }
    // Called from the window's "destroy" signal before the window is finalized.
    void on_window_destroyed(GtkWidget* widget);
    void open_document_path(const std::string& path, const std::string& password = {});

    // ag::ExtensionHost
    void log(const std::string& extension_id, const std::string& level, const std::string& message) override;
    void notify(const std::string& message, const std::string& level) override;
    bool has_document() const override;
    std::string document_path() const override;
    std::string document_title() const override;
    int page_count() const override;
    int current_page() const override;
    void go_to_page(int page, double x, double y) override;
    double zoom() const override;
    void set_zoom(double zoom) override;
    void set_zoom_mode(const std::string& mode) override;
    void set_theme(const std::string& theme) override;
    void set_sidebar(const std::string& tab) override;
    void set_fullscreen(bool fullscreen) override;
    void search(const std::string& query) override;
    std::string selection_text() const override;
    void copy_to_clipboard(const std::string& text) override;
    void open_uri(const std::string& uri) override;
    std::vector<OutlineItem> document_outline() const override;
    void request_redraw() override;

private:
    // ---- Construction ------------------------------------------------------
    void build_ui();
    GtkWidget* build_header();
    GtkWidget* build_welcome();
    GtkWidget* build_find_bar();
    GtkWidget* build_status_bar();
    void build_sidebar();
    void build_panel();
    void build_palette();
    void register_actions();
    void install_accels();
    void rebuild_welcome_recent();
    void apply_theme(bool dark, bool persist);
    void update_action_states();
    void set_action_enabled(const char* name, bool enabled);
    void update_zoom_label();
    void update_page_indicator();
    void update_bookmark_button();
    void update_sidebar_controls();

    // ---- Document lifecycle ------------------------------------------------
    void show_open_dialog();
    void show_password_dialog(const std::string& path, const std::string& message);
    void submit_password();
    void close_document();
    void on_worker_result(ag::TaskResult result);
    void handle_render_result(const ag::TaskResult& result);
    void handle_text_result(const ag::TaskResult& result);
    void handle_thumb_result(const ag::TaskResult& result);
    void handle_search_result(const ag::TaskResult& result);
    void set_title_text();
    void show_error(const std::string& message);
    void show_about();

    // ---- Layout, zoom, scrolling ------------------------------------------
    struct Anchor {
        int page = 0;
        double pdf_x = 0.0;
        double pdf_y = 0.0;
        double offset_x = 0.0;
        double offset_y = 0.0;
    };
    double fit_width_zoom() const;
    double fit_page_zoom() const;
    bool read_viewport(int& width, int& height) const;
    Anchor capture_anchor(double content_x, double content_y) const;
    void restore_anchor(const Anchor& anchor);
    void recompute_layout();
    void on_viewport_changed();
    void on_scroll_changed();
    void apply_zoom(double new_zoom, double anchor_x, double anchor_y, bool keep_mode);
    void zoom_by(double factor);
    void set_fit_mode(const std::string& mode);
    void navigate_to_page(int page, double pdf_x, double pdf_y);
    void scroll_to(double content_x, double content_y);
    void scroll_by(double dx, double dy);
    void update_current_page(bool force);
    void update_visible_pages();
    int page_at_y(double content_y) const;
    int page_at_point(double x, double y) const;
    void ensure_text_requested(int page);

    // ---- Render cache ------------------------------------------------------
    RenderCacheKey page_key(int page) const;
    void ensure_page_requested(int page, int priority);
    GdkTexture* lookup_texture(const RenderCacheKey& key);
    void store_texture(const RenderCacheKey& key, GdkTexture* texture, std::size_t bytes);
    void clear_texture_cache();
    void clear_thumbnail_cache();
    const TextPage* page_text(int page) const;
    const std::vector<Link>& page_links(int page);

    // ---- Drawing -----------------------------------------------------------
    void draw_view(GtkSnapshot* snapshot, double width, double height);
    void draw_placeholder(GtkSnapshot* snapshot, double x, double y, double w, double h, const std::string& text);
    void draw_overlays(GtkSnapshot* snapshot, int page, double px, double py);
    void draw_search_hits(GtkSnapshot* snapshot, int page, double px, double py);
    void draw_selection(GtkSnapshot* snapshot, int page, double px, double py);
    void draw_label(GtkSnapshot* snapshot, double x, double y, const std::string& text, float size, float r,
                    float g, float b, float a, bool bold);

    // ---- Input and selection ----------------------------------------------
    void on_press(double x, double y, int n_press);
    void on_release(double x, double y);
    void on_motion(double x, double y);
    bool on_scroll_event(double dx, double dy, GdkModifierType state);
    bool on_key_pressed(guint keyval, guint keycode, GdkModifierType state);
    bool is_editing() const;
    bool hit_test_text(int page, double pdf_x, double pdf_y, int& line, int& ch) const;
    void begin_selection(int page, double pdf_x, double pdf_y, int mode);
    void update_selection_focus(double x, double y);
    void select_word(int page, double pdf_x, double pdf_y);
    void select_line(int page, double pdf_x, double pdf_y);
    void clear_selection(bool notify);
    std::vector<Rect> selection_rects(int page) const;
    void emit_selection_event();
    bool open_link_at(int page, double pdf_x, double pdf_y);
    bool link_at(int page, double pdf_x, double pdf_y);
    void update_cursor(double x, double y);
    void copy_selection();

    // ---- Search ------------------------------------------------------------
    void toggle_find_bar(bool show);
    void run_search();
    void set_current_hit(int index, bool scroll);
    void scroll_to_current_hit();
    void step_hit(int delta);
    void clear_search();
    void update_find_count();

    // ---- Sidebar -----------------------------------------------------------
    void toggle_sidebar(bool show);
    void show_sidebar_tab(const std::string& tab);
    void on_sidebar_tab_changed();
    void rebuild_outline();
    void rebuild_bookmarks();
    void rebuild_thumbnails();
    void rebuild_extensions_tab();
    void request_thumbnails();
    void toggle_bookmark();
    void remove_bookmark(int index);
    void activate_outline_row(int index);
    void activate_bookmark_row(int index);

    // ---- Extension panel ---------------------------------------------------
    void open_panel(const std::string& extension_id, const std::string& panel_id);
    void close_panel();
    void refresh_panel();
    void append_panel_blocks(const std::vector<PanelBlock>& blocks);

    // ---- Command palette ---------------------------------------------------
    void open_palette();
    void close_palette();
    bool palette_open() const;
    void rebuild_palette();
    void palette_move_selection(int delta);
    void palette_activate_current();
    void palette_activate_index(int index);

    // ---- Extensions --------------------------------------------------------
    void load_extensions();
    void reload_extensions();
    void rebuild_keybindings();
    bool try_extension_keybinding(guint keyval, GdkModifierType state);
    void invoke_extension_command(const std::string& id, const std::string& arg = {});
    void refresh_extension_ui(bool rebuild_lists);
    void refresh_status_items();
    void emit_host_event(const std::string& event, EventContext context = {});
    EventContext make_event_context() const;
    void append_log(const std::string& line);
    void show_notification(const std::string& message, const std::string& level);
    void clear_notification();

    // ---- Static GTK callbacks ---------------------------------------------
    static void on_adjustment_changed(GtkAdjustment* adjustment, gpointer data);
    static void on_adjustment_value_changed(GtkAdjustment* adjustment, gpointer data);
    static void on_sidebar_stack_changed(GObject* object, GParamSpec* pspec, gpointer data);
    static gboolean on_drop_file(GtkDropTarget* target, const GValue* value, double x, double y, gpointer data);
    static void on_find_changed(GtkSearchEntry* entry, gpointer data);
    static void on_find_activate(GtkSearchEntry* entry, gpointer data);
    static void on_find_stop(GtkSearchEntry* entry, gpointer data);

    // ---- Widgets -----------------------------------------------------------
    GtkApplication* app_ = nullptr;
    GtkWidget* window_ = nullptr;
    GtkWidget* root_overlay_ = nullptr;
    GtkWidget* title_label_ = nullptr;
    GtkWidget* sidebar_toggle_ = nullptr;
    GtkWidget* bookmark_button_ = nullptr;
    GtkWidget* zoom_label_ = nullptr;

    GtkWidget* find_revealer_ = nullptr;
    GtkWidget* find_entry_ = nullptr;
    GtkWidget* find_count_ = nullptr;
    GtkWidget* find_prev_ = nullptr;
    GtkWidget* find_next_ = nullptr;

    GtkWidget* content_stack_ = nullptr;
    GtkWidget* recent_list_ = nullptr;
    GtkWidget* main_overlay_ = nullptr;
    GtkWidget* viewer_scroll_ = nullptr;
    GtkWidget* page_widget_ = nullptr;
    std::unique_ptr<PageView> page_view_;
    GtkAdjustment* hadj_ = nullptr;
    GtkAdjustment* vadj_ = nullptr;

    GtkWidget* page_status_ = nullptr;
    GtkWidget* ext_status_box_ = nullptr;
    GtkWidget* notify_label_ = nullptr;
    guint notify_timeout_ = 0;

    GtkWidget* sidebar_revealer_ = nullptr;
    GtkWidget* sidebar_stack_ = nullptr;
    GtkWidget* outline_list_ = nullptr;
    GtkWidget* thumbs_list_ = nullptr;
    GtkWidget* bookmarks_list_ = nullptr;
    GtkWidget* extensions_list_ = nullptr;
    GtkWidget* extensions_log_view_ = nullptr;
    GtkTextBuffer* extensions_log_buffer_ = nullptr;

    GtkWidget* panel_revealer_ = nullptr;
    GtkWidget* panel_title_ = nullptr;
    GtkWidget* panel_body_ = nullptr;
    std::string panel_extension_;
    std::string panel_id_;

    GtkWidget* palette_backdrop_ = nullptr;
    GtkWidget* palette_card_ = nullptr;
    GtkWidget* palette_entry_ = nullptr;
    GtkWidget* palette_list_ = nullptr;
    int palette_current_ = 0;

    struct PaletteItem {
        std::string title;
        std::string detail;
        std::string hint;
        std::string action;
        std::string ext_command;
        bool is_extension = false;
    };
    std::vector<PaletteItem> palette_filtered_;

    GtkWidget* password_window_ = nullptr;
    GtkWidget* password_entry_ = nullptr;
    GtkWidget* password_error_ = nullptr;
    std::string pending_password_path_;

    GtkCssProvider* css_provider_ = nullptr;
    GdkDisplay* display_ = nullptr;

    // ---- Document state ----------------------------------------------------
    std::shared_ptr<ag::Document> document_;
    std::unique_ptr<ag::DocumentWorker> worker_;
    std::shared_ptr<AsyncGate> lifetime_;
    std::shared_ptr<AsyncGate> gate_;
    std::uint64_t generation_ = 0;
    std::vector<PageSize> page_sizes_;
    std::vector<double> page_x_;
    std::vector<double> page_y_;
    std::vector<double> page_w_;
    std::vector<double> page_h_;
    double max_page_width_ = 0.0;
    double max_page_height_ = 0.0;
    double content_width_ = 0.0;
    double content_height_ = 0.0;
    double zoom_ = 1.0;
    std::string zoom_mode_ = "fit-width";
    int viewport_width_ = 1000;
    int viewport_height_ = 700;
    int current_page_ = 0;
    bool adjusting_scroll_ = false;
    bool in_viewport_change_ = false;
    int keep_first_ = -1;
    int keep_last_ = -1;

    // ---- Pointer / selection state ----------------------------------------
    double last_pointer_x_ = -1.0;
    double last_pointer_y_ = -1.0;
    bool pointer_down_ = false;
    bool sel_dragging_ = false;
    bool press_moved_ = false;
    double press_x_ = 0.0;
    double press_y_ = 0.0;
    int press_page_ = -1;
    double press_pdf_x_ = 0.0;
    double press_pdf_y_ = 0.0;
    int press_mode_ = 1;
    bool press_on_link_ = false;
    std::string cursor_name_;

    struct TextPos {
        int line = -1;
        int ch = 0;
    };
    int sel_page_ = -1;
    TextPos sel_anchor_;
    TextPos sel_focus_;
    bool sel_active_ = false;
    bool sel_caret_ = false;
    bool pending_sel_valid_ = false;
    int pending_sel_mode_ = 1;
    double pending_sel_pdf_x_ = 0.0;
    double pending_sel_pdf_y_ = 0.0;
    std::string last_selection_text_;

    // ---- Caches ------------------------------------------------------------
    struct TextureEntry {
        GdkTexture* texture = nullptr;
        std::size_t bytes = 0;
        std::uint64_t last_used = 0;
    };
    std::unordered_map<RenderCacheKey, TextureEntry, RenderCacheKeyHash> textures_;
    std::size_t texture_bytes_ = 0;
    std::uint64_t texture_clock_ = 0;
    std::unordered_map<int, RenderCacheKey> pending_pages_;
    std::unordered_map<int, RenderCacheKey> failed_pages_;
    std::unordered_map<int, std::shared_ptr<const TextPage>> text_pages_;
    std::unordered_set<int> pending_text_;
    std::unordered_map<int, GdkTexture*> thumb_textures_;
    std::vector<GtkWidget*> thumb_pictures_;
    bool thumbs_requested_ = false;
    std::unordered_map<int, std::vector<Link>> links_cache_;

    // ---- Search state ------------------------------------------------------
    std::string search_query_;
    std::vector<SearchHit> search_hits_;
    std::unordered_map<int, std::vector<int>> hits_by_page_;
    int current_hit_ = -1;
    bool search_pending_ = false;
    bool search_truncated_ = false;

    // ---- Sidebar data ------------------------------------------------------
    std::vector<Bookmark> bookmarks_;
    std::vector<OutlineEntry> outline_entries_;
    std::vector<OutlineItem> outline_tree_;
    bool sidebar_visible_ = false;
    std::string active_sidebar_tab_ = "outline";

    // ---- Extensions --------------------------------------------------------
    ag::ExtensionManager extensions_;
    std::vector<ParsedBinding> bindings_;
    std::deque<std::string> log_lines_;
    bool emitting_event_ = false;
    bool in_refresh_ = false;
    bool in_status_refresh_ = false;

    // ---- Theme / window state ----------------------------------------------
    std::string theme_pref_ = "system";
    bool system_dark_ = false;
    bool dark_ = false;
    UiPalette palette_;
};

}  // namespace ag::ui
