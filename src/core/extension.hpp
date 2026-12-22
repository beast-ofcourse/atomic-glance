#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/document.hpp"

namespace ag {

struct ExtensionInfo {
    std::string id;
    std::string name;
    std::string version;
    std::string description;
    std::string author;
    std::string path;
    int api_version = 1;
    bool enabled = false;
    bool directory = false;
    std::string error;
};

struct CommandInfo {
    std::string id;
    std::string extension_id;
    std::string title;
    std::string description;
    std::string keybinding;
};

struct StatusItem {
    std::string extension_id;
    std::string id;
    std::string text;
    std::string level;
};

struct PanelInfo {
    std::string extension_id;
    std::string title;
    std::string id;
};

struct PanelBlock {
    std::string type;
    std::string text;
    std::string label;
    std::string command;
    std::string arg;
    std::vector<std::string> items;
    double value = 0.0;
};

struct OverlayRect {
    int page = 0;
    double x = 0.0;
    double y = 0.0;
    double width = 0.0;
    double height = 0.0;
    float r = 1.0F;
    float g = 0.8F;
    float b = 0.2F;
    float a = 0.35F;
    bool fill = true;
    std::string label;
};

struct EventContext {
    int page = 0;
    int page_count = 0;
    double zoom = 1.0;
    std::string text;
    std::string detail;
    std::string path;
    std::string title;
};

// All UI-facing hooks implemented by the host. Methods are always called from
// the thread that owns the host (the GTK main thread in the app).
class ExtensionHost {
public:
    virtual ~ExtensionHost() = default;
    virtual void log(const std::string& extension_id, const std::string& level, const std::string& message) {
        (void)extension_id;
        (void)level;
        (void)message;
    }
    virtual void notify(const std::string& message, const std::string& level) {
        (void)message;
        (void)level;
    }
    virtual bool has_document() const { return false; }
    virtual std::string document_path() const { return {}; }
    virtual std::string document_title() const { return {}; }
    virtual int page_count() const { return 0; }
    virtual int current_page() const { return 0; }
    virtual void go_to_page(int page, double x, double y) {
        (void)page;
        (void)x;
        (void)y;
    }
    virtual double zoom() const { return 1.0; }
    virtual void set_zoom(double zoom) { (void)zoom; }
    virtual void set_zoom_mode(const std::string& mode) { (void)mode; }
    virtual void set_theme(const std::string& theme) { (void)theme; }
    virtual void set_sidebar(const std::string& tab) { (void)tab; }
    virtual void set_fullscreen(bool fullscreen) { (void)fullscreen; }
    virtual void search(const std::string& query) { (void)query; }
    virtual std::string selection_text() const { return {}; }
    virtual void copy_to_clipboard(const std::string& text) { (void)text; }
    virtual void open_uri(const std::string& uri) { (void)uri; }
    virtual std::vector<OutlineItem> document_outline() const { return {}; }
    virtual void request_redraw() {}
};

// Loads and runs sandboxed Lua extensions. Each extension gets a private
// lua_State with its own memory cap, instruction budget, and curated API.
class ExtensionManager {
public:
    ExtensionManager();
    ~ExtensionManager();

    ExtensionManager(const ExtensionManager&) = delete;
    ExtensionManager& operator=(const ExtensionManager&) = delete;

    void set_host(ExtensionHost* host) { host_ = host; }
    ExtensionHost* host() const { return host_; }

    // Scans each root for extension directories (manifest.lua) and single-file
    // `.lua` extensions. Duplicate ids keep the first extension found.
    int load_from_roots(const std::vector<std::string>& roots);
    void reload();
    void unload_all();

    const std::vector<ExtensionInfo>& extensions() const { return infos_; }
    const ExtensionInfo* find_extension(const std::string& id) const;
    bool set_enabled(const std::string& id, bool enabled);

    const std::vector<CommandInfo>& commands() const { return commands_; }
    const CommandInfo* find_command(const std::string& id) const;
    bool invoke_command(const std::string& id, const std::string& arg = {});

    void emit_event(const std::string& event, const EventContext& context = {});

    std::vector<StatusItem> status_items();
    std::vector<PanelInfo> panels() const;
    bool render_panel(const std::string& extension_id, const std::string& panel_id, std::vector<PanelBlock>& blocks);
    std::vector<OverlayRect> overlays() const;

    std::string last_error(const std::string& extension_id) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::vector<ExtensionInfo> infos_;
    std::vector<CommandInfo> commands_;
    ExtensionHost* host_ = nullptr;
    std::vector<std::string> roots_;

    friend struct ExtensionAccess;
};

}  // namespace ag
