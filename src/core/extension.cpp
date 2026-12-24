#include "core/extension.hpp"

#include <lua.hpp>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "core/config.hpp"
#include "core/platform_paths.hpp"

namespace ag {
namespace {

constexpr std::size_t kMemoryLimit = 16ULL << 20;
constexpr std::int64_t kInstructionBudget = 5'000'000;
constexpr int kHookCount = 10'000;
constexpr std::size_t kMaxLuaFileSize = 4ULL << 20;
constexpr int kMaxCallDepth = 8;

namespace fs = std::filesystem;

struct AllocState {
    std::size_t used = 0;
    std::size_t limit = kMemoryLimit;
};

struct Extension;

struct CommandEntry {
    std::string id;
    std::string title;
    std::string description;
    std::string keybinding;
    int callback_ref = LUA_NOREF;
};

struct StatusEntry {
    std::string id;
    int value_ref = LUA_NOREF;
    bool is_function = false;
};

struct PanelEntry {
    std::string id;
    std::string title;
    int render_ref = LUA_NOREF;
};

struct Extension {
    ExtensionManager* manager = nullptr;
    ExtensionInfo info;
    std::string dir;
    lua_State* state = nullptr;
    AllocState alloc;
    std::int64_t instructions = 0;
    std::unordered_set<std::string> permissions;
    int config_ref = LUA_NOREF;
    std::vector<CommandEntry> commands;
    std::unordered_map<std::string, std::vector<int>> hooks;
    std::vector<StatusEntry> status_items;
    std::vector<PanelEntry> panels;
    std::vector<OverlayRect> overlays;
    std::string last_error;

    ~Extension() {
        if (state != nullptr) {
            lua_sethook(state, nullptr, 0, 0);
            lua_close(state);
            state = nullptr;
        }
    }
};

struct Manifest {
    std::string id;
    std::string name;
    std::string version = "0.0.0";
    std::string description;
    std::string author;
    std::string main = "init.lua";
    int api_version = 1;
    bool default_enabled = true;
    std::vector<std::string> permissions;
};

void* lua_allocator(void* user, void* ptr, std::size_t old_size, std::size_t new_size) {
    auto* alloc = static_cast<AllocState*>(user);
    if (new_size == 0) {
        if (ptr != nullptr) {
            std::free(ptr);
            alloc->used = alloc->used >= old_size ? alloc->used - old_size : 0;
        }
        return nullptr;
    }
    const std::size_t base = ptr != nullptr ? (alloc->used >= old_size ? alloc->used - old_size : 0) : alloc->used;
    if (base + new_size > alloc->limit) return nullptr;
    void* result = std::realloc(ptr, new_size);
    if (result == nullptr) return nullptr;
    alloc->used = base + new_size;
    return result;
}

Extension* current_extension(lua_State* state) {
    return *static_cast<Extension**>(lua_getextraspace(state));
}

void instruction_hook(lua_State* state, lua_Debug*) {
    Extension* ext = current_extension(state);
    if (ext == nullptr) return;
    ext->instructions -= kHookCount;
    if (ext->instructions <= 0) {
        ext->instructions = 0;
        luaL_error(state, "extension instruction budget exceeded");
    }
}

void host_log(Extension& ext, const std::string& level, const std::string& message) {
    if (ext.manager != nullptr && ext.manager->host() != nullptr) {
        ext.manager->host()->log(ext.info.id, level, message);
    }
}

void log_error(Extension& ext, const std::string& message) {
    ext.last_error = message;
    host_log(ext, "error", message);
}

bool protected_call(Extension& ext, int nargs, int nresults) {
    lua_State* L = ext.state;
    ext.instructions = kInstructionBudget;
    const int status = lua_pcall(L, nargs, nresults, 0);
    if (status == LUA_OK) return true;
    const char* message = lua_tostring(L, -1);
    std::string text = message != nullptr ? message : "unknown Lua error";
    lua_pop(L, 1);
    log_error(ext, text);
    return false;
}

bool read_file(const fs::path& path, std::string& out, std::string& error) {
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec) {
        error = "unable to read " + path.generic_string();
        return false;
    }
    if (size > kMaxLuaFileSize) {
        error = "Lua file is too large: " + path.generic_string();
        return false;
    }
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = "unable to open " + path.generic_string();
        return false;
    }
    out.resize(static_cast<std::size_t>(size));
    if (size > 0) file.read(out.data(), static_cast<std::streamsize>(size));
    if (!file && size > 0) {
        error = "failed reading " + path.generic_string();
        return false;
    }
    return true;
}

bool load_chunk(Extension& ext, const fs::path& path, std::string& error) {
    std::string source;
    if (!read_file(path, source, error)) return false;
    const std::string chunk_name = "@" + path.generic_string();
    const int status = luaL_loadbufferx(ext.state, source.data(), source.size(), chunk_name.c_str(), "t");
    if (status != LUA_OK) {
        const char* message = lua_tostring(ext.state, -1);
        error = message != nullptr ? message : "syntax error";
        lua_pop(ext.state, 1);
        return false;
    }
    return true;
}

bool valid_identifier(const std::string& id) {
    if (id.empty() || id.size() > 64) return false;
    for (std::size_t i = 0; i < id.size(); ++i) {
        const auto c = static_cast<unsigned char>(id[i]);
        const bool ok = std::isalnum(c) != 0 || c == '.' || c == '_' || c == '-';
        if (!ok) return false;
        if (i == 0 && (c == '.' || c == '-' || c == '_')) return false;
    }
    return true;
}

bool valid_relative_script(const std::string& name) {
    if (name.empty() || name.size() > 200) return false;
    if (name.front() == '/' || name.front() == '\\' || name.find(':') != std::string::npos) return false;
    const fs::path p(name);
    if (p.is_absolute()) return false;
    for (const auto& part : p) {
        if (part == "..") return false;
    }
    return true;
}

bool is_lua_module_name(const std::string& name) {
    if (name.empty() || name.size() > 128) return false;
    if (name.front() == '.' || name.back() == '.') return false;
    for (char ch : name) {
        const auto c = static_cast<unsigned char>(ch);
        if (c == '.') continue;
        if (std::isalnum(c) == 0 && c != '_' && c != '-') return false;
    }
    return true;
}

bool get_string_field(lua_State* L, int table, const char* key, std::string& out, bool& present,
                      std::string& error) {
    lua_getfield(L, table, key);
    present = !lua_isnil(L, -1);
    if (present) {
        if (lua_type(L, -1) != LUA_TSTRING) {
            error = std::string("manifest field '") + key + "' must be a string";
            lua_pop(L, 1);
            return false;
        }
        out = lua_tostring(L, -1);
    }
    lua_pop(L, 1);
    return true;
}

bool parse_manifest(lua_State* L, int table, Manifest& manifest, bool require_id, std::string& error) {
    if (!lua_istable(L, table)) {
        error = "manifest must return a table";
        return false;
    }
    const int abs = lua_absindex(L, table);
    bool present = false;
    if (!get_string_field(L, abs, "id", manifest.id, present, error)) return false;
    if (require_id && (!present || manifest.id.empty())) {
        error = "manifest is missing required 'id'";
        return false;
    }
    if (present && !valid_identifier(manifest.id)) {
        error = "manifest 'id' contains invalid characters";
        return false;
    }
    if (!get_string_field(L, abs, "name", manifest.name, present, error)) return false;
    if (!get_string_field(L, abs, "version", manifest.version, present, error)) return false;
    if (!get_string_field(L, abs, "description", manifest.description, present, error)) return false;
    if (!get_string_field(L, abs, "author", manifest.author, present, error)) return false;
    if (!get_string_field(L, abs, "main", manifest.main, present, error)) return false;
    if (manifest.name.empty()) manifest.name = manifest.id;
    if (!valid_relative_script(manifest.main)) {
        error = "manifest 'main' must be a relative path inside the extension";
        return false;
    }

    lua_getfield(L, abs, "api_version");
    if (!lua_isnil(L, -1)) {
        if (!lua_isinteger(L, -1)) {
            lua_pop(L, 1);
            error = "manifest 'api_version' must be an integer";
            return false;
        }
        manifest.api_version = static_cast<int>(lua_tointeger(L, -1));
    }
    lua_pop(L, 1);
    if (manifest.api_version < 1 || manifest.api_version > kExtensionApiVersion) {
        error = "extension requires API version " + std::to_string(manifest.api_version) +
                ", host supports up to " + std::to_string(kExtensionApiVersion);
        return false;
    }

    lua_getfield(L, abs, "default_enabled");
    if (!lua_isnil(L, -1)) {
        if (!lua_isboolean(L, -1)) {
            lua_pop(L, 1);
            error = "manifest 'default_enabled' must be a boolean";
            return false;
        }
        manifest.default_enabled = lua_toboolean(L, -1) != 0;
    }
    lua_pop(L, 1);

    lua_getfield(L, abs, "permissions");
    if (!lua_isnil(L, -1)) {
        if (!lua_istable(L, -1)) {
            lua_pop(L, 1);
            error = "manifest 'permissions' must be an array of strings";
            return false;
        }
        const lua_Integer count = luaL_len(L, -1);
        for (lua_Integer i = 1; i <= count; ++i) {
            lua_geti(L, -1, i);
            if (lua_type(L, -1) != LUA_TSTRING) {
                lua_pop(L, 2);
                error = "manifest 'permissions' must contain only strings";
                return false;
            }
            manifest.permissions.emplace_back(lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);
    return true;
}

void push_ctx_table(lua_State* L, ExtensionHost* host) {
    lua_newtable(L);
    const bool has_doc = host != nullptr && host->has_document();
    lua_pushboolean(L, has_doc ? 1 : 0);
    lua_setfield(L, -2, "has_document");
    lua_pushinteger(L, has_doc ? host->current_page() + 1 : 0);
    lua_setfield(L, -2, "page");
    lua_pushinteger(L, host != nullptr ? host->page_count() : 0);
    lua_setfield(L, -2, "page_count");
    lua_pushnumber(L, host != nullptr ? host->zoom() : 1.0);
    lua_setfield(L, -2, "zoom");
    const std::string selection = host != nullptr ? host->selection_text() : std::string();
    lua_pushlstring(L, selection.data(), selection.size());
    lua_setfield(L, -2, "selection");
}

std::string table_string(lua_State* L, int index, const char* key) {
    const int abs = lua_absindex(L, index);
    lua_getfield(L, abs, key);
    std::string out;
    if (lua_type(L, -1) == LUA_TSTRING) {
        std::size_t len = 0;
        const char* s = lua_tolstring(L, -1, &len);
        out.assign(s, len);
    }
    lua_pop(L, 1);
    return out;
}

std::string value_to_string(lua_State* L, int index) {
    const int type = lua_type(L, index);
    if (type == LUA_TSTRING) {
        std::size_t len = 0;
        const char* s = lua_tolstring(L, index, &len);
        return std::string(s, len);
    }
    if (type == LUA_TNUMBER) {
        if (lua_isinteger(L, index)) return std::to_string(lua_tointeger(L, index));
        return std::to_string(lua_tonumber(L, index));
    }
    if (type == LUA_TBOOLEAN) return lua_toboolean(L, index) != 0 ? "true" : "false";
    return {};
}

bool parse_hex_color(const std::string& text, float& r, float& g, float& b) {
    std::string hex = text;
    if (!hex.empty() && hex.front() == '#') hex.erase(hex.begin());
    if (hex.size() == 3) {
        hex = std::string{hex[0], hex[0], hex[1], hex[1], hex[2], hex[2]};
    }
    if (hex.size() != 6) return false;
    for (char ch : hex) {
        if (std::isxdigit(static_cast<unsigned char>(ch)) == 0) return false;
    }
    const auto component = [&hex](std::size_t offset) {
        return static_cast<float>(std::strtol(hex.substr(offset, 2).c_str(), nullptr, 16)) / 255.0F;
    };
    r = component(0);
    g = component(2);
    b = component(4);
    return true;
}

bool has_permission(Extension& ext, const char* permission) {
    return ext.permissions.find(permission) != ext.permissions.end();
}

// ---- Lua API functions ----------------------------------------------------

int api_log(lua_State* L) {
    Extension* ext = current_extension(L);
    const char* level = "info";
    int message_index = 1;
    if (lua_gettop(L) >= 2) {
        level = luaL_checkstring(L, 1);
        message_index = 2;
    }
    const char* message = luaL_tolstring(L, message_index, nullptr);
    host_log(*ext, level, message != nullptr ? message : "");
    lua_pop(L, 1);
    return 0;
}

int api_print(lua_State* L) {
    Extension* ext = current_extension(L);
    std::string line;
    const int count = lua_gettop(L);
    for (int i = 1; i <= count; ++i) {
        if (i > 1) line.push_back('\t');
        const char* part = luaL_tolstring(L, i, nullptr);
        if (part != nullptr) line += part;
        lua_pop(L, 1);
    }
    host_log(*ext, "info", line);
    return 0;
}

int api_notify(lua_State* L) {
    Extension* ext = current_extension(L);
    const char* message = luaL_checkstring(L, 1);
    const char* level = lua_gettop(L) >= 2 ? luaL_optstring(L, 2, "info") : "info";
    if (ext->manager != nullptr && ext->manager->host() != nullptr) {
        ext->manager->host()->notify(message, level);
    }
    return 0;
}

int api_register_command(lua_State* L) {
    Extension* ext = current_extension(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    const std::string short_id = table_string(L, 1, "id");
    if (short_id.empty() || short_id.size() > 64 ||
        !std::all_of(short_id.begin(), short_id.end(), [](char ch) {
            const auto c = static_cast<unsigned char>(ch);
            return std::isalnum(c) != 0 || c == '_' || c == '-' || c == '.';
        })) {
        return luaL_error(L, "register_command: 'id' must contain only letters, digits, '_', '-', '.'");
    }
    const std::string full_id = ext->info.id + "." + short_id;
    for (const auto& existing : ext->commands) {
        if (existing.id == full_id) return luaL_error(L, "register_command: duplicate command id");
    }
    lua_getfield(L, 1, "run");
    if (!lua_isfunction(L, -1)) return luaL_error(L, "register_command: 'run' must be a function");
    const int callback_ref = luaL_ref(L, LUA_REGISTRYINDEX);

    CommandEntry entry;
    entry.id = full_id;
    entry.title = table_string(L, 1, "title");
    if (entry.title.empty()) entry.title = short_id;
    entry.description = table_string(L, 1, "description");
    entry.keybinding = table_string(L, 1, "keybinding");
    entry.callback_ref = callback_ref;
    ext->commands.push_back(std::move(entry));
    return 0;
}

int api_on(lua_State* L) {
    Extension* ext = current_extension(L);
    const char* event = luaL_checkstring(L, 1);
    if (event[0] == '\0') return luaL_error(L, "on: event name must not be empty");
    luaL_checktype(L, 2, LUA_TFUNCTION);
    lua_pushvalue(L, 2);
    const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    ext->hooks[event].push_back(ref);
    return 0;
}

int api_commands_invoke(lua_State* L) {
    Extension* ext = current_extension(L);
    const char* id = luaL_checkstring(L, 1);
    std::string arg;
    if (lua_gettop(L) >= 2 && !lua_isnil(L, 2)) {
        if (lua_istable(L, 2)) {
            lua_getfield(L, 2, "value");
            if (lua_isstring(L, -1)) arg = lua_tostring(L, -1);
            lua_pop(L, 1);
        } else if (lua_isstring(L, 2)) {
            arg = lua_tostring(L, 2);
        }
    }
    const bool ok = ext->manager != nullptr && ext->manager->invoke_command(id, arg);
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int api_commands_list(lua_State* L) {
    Extension* ext = current_extension(L);
    const auto& commands = ext->manager->commands();
    lua_createtable(L, static_cast<int>(commands.size()), 0);
    int index = 1;
    for (const auto& command : commands) {
        lua_createtable(L, 0, 5);
        lua_pushlstring(L, command.id.data(), command.id.size());
        lua_setfield(L, -2, "id");
        lua_pushlstring(L, command.title.data(), command.title.size());
        lua_setfield(L, -2, "title");
        lua_pushlstring(L, command.description.data(), command.description.size());
        lua_setfield(L, -2, "description");
        lua_pushlstring(L, command.extension_id.data(), command.extension_id.size());
        lua_setfield(L, -2, "extension");
        lua_pushlstring(L, command.keybinding.data(), command.keybinding.size());
        lua_setfield(L, -2, "keybinding");
        lua_seti(L, -2, index++);
    }
    return 1;
}

int api_ui_add_status_item(lua_State* L) {
    Extension* ext = current_extension(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    const std::string id = table_string(L, 1, "id");
    if (id.empty()) return luaL_error(L, "ui.add_status_item: 'id' is required");
    lua_getfield(L, 1, "text");
    if (!lua_isstring(L, -1) && !lua_isfunction(L, -1)) {
        return luaL_error(L, "ui.add_status_item: 'text' must be a string or function");
    }
    const bool is_function = lua_isfunction(L, -1) != 0;
    const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    bool replaced = false;
    for (auto& item : ext->status_items) {
        if (item.id == id) {
            if (item.value_ref != LUA_NOREF) luaL_unref(L, LUA_REGISTRYINDEX, item.value_ref);
            item.value_ref = ref;
            item.is_function = is_function;
            replaced = true;
            break;
        }
    }
    if (!replaced) ext->status_items.push_back(StatusEntry{id, ref, is_function});
    return 0;
}

int api_ui_add_panel(lua_State* L) {
    Extension* ext = current_extension(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    const std::string id = table_string(L, 1, "id");
    if (id.empty()) return luaL_error(L, "ui.add_panel: 'id' is required");
    lua_getfield(L, 1, "render");
    if (!lua_isfunction(L, -1)) return luaL_error(L, "ui.add_panel: 'render' must be a function");
    const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    std::string title = table_string(L, 1, "title");
    if (title.empty()) title = id;
    bool replaced = false;
    for (auto& panel : ext->panels) {
        if (panel.id == id) {
            if (panel.render_ref != LUA_NOREF) luaL_unref(L, LUA_REGISTRYINDEX, panel.render_ref);
            panel.render_ref = ref;
            panel.title = title;
            replaced = true;
            break;
        }
    }
    if (!replaced) ext->panels.push_back(PanelEntry{id, title, ref});
    return 0;
}

int api_ui_set_overlays(lua_State* L) {
    Extension* ext = current_extension(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    std::vector<OverlayRect> overlays;
    const lua_Integer count = luaL_len(L, 1);
    for (lua_Integer i = 1; i <= count && i <= 2000; ++i) {
        lua_geti(L, 1, i);
        if (lua_istable(L, -1)) {
            lua_getfield(L, -1, "page");
            const lua_Integer page = lua_isinteger(L, -1) ? lua_tointeger(L, -1) : 0;
            lua_pop(L, 1);
            lua_getfield(L, -1, "x");
            const double x = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : 0.0;
            lua_pop(L, 1);
            lua_getfield(L, -1, "y");
            const double y = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : 0.0;
            lua_pop(L, 1);
            lua_getfield(L, -1, "w");
            const double w = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : 0.0;
            lua_pop(L, 1);
            lua_getfield(L, -1, "h");
            const double h = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : 0.0;
            lua_pop(L, 1);
            if (page >= 1 && w > 0.0 && h > 0.0) {
                OverlayRect overlay;
                overlay.page = static_cast<int>(page - 1);
                overlay.x = x;
                overlay.y = y;
                overlay.width = w;
                overlay.height = h;
                overlay.label = table_string(L, -1, "label");
                lua_getfield(L, -1, "color");
                if (lua_isstring(L, -1)) {
                    parse_hex_color(lua_tostring(L, -1), overlay.r, overlay.g, overlay.b);
                }
                lua_pop(L, 1);
                lua_getfield(L, -1, "alpha");
                if (lua_isnumber(L, -1)) {
                    overlay.a = static_cast<float>(std::clamp(lua_tonumber(L, -1), 0.0, 1.0));
                }
                lua_pop(L, 1);
                lua_getfield(L, -1, "fill");
                if (lua_isboolean(L, -1)) overlay.fill = lua_toboolean(L, -1) != 0;
                lua_pop(L, 1);
                overlays.push_back(std::move(overlay));
            }
        }
        lua_pop(L, 1);
    }
    ext->overlays = std::move(overlays);
    if (ext->manager != nullptr && ext->manager->host() != nullptr) ext->manager->host()->request_redraw();
    return 0;
}

int api_ui_clear_overlays(lua_State* L) {
    Extension* ext = current_extension(L);
    ext->overlays.clear();
    if (ext->manager != nullptr && ext->manager->host() != nullptr) ext->manager->host()->request_redraw();
    return 0;
}

int api_ui_refresh(lua_State* L) {
    Extension* ext = current_extension(L);
    if (ext->manager != nullptr && ext->manager->host() != nullptr) ext->manager->host()->request_redraw();
    return 0;
}

int api_config_get(lua_State* L) {
    Extension* ext = current_extension(L);
    const std::string key = luaL_checkstring(L, 1);
    const bool has_default = lua_gettop(L) >= 2;
    lua_rawgeti(L, LUA_REGISTRYINDEX, ext->config_ref);
    std::size_t start = 0;
    while (true) {
        if (!lua_istable(L, -1)) {
            lua_pop(L, 1);
            if (has_default) lua_pushvalue(L, 2); else lua_pushnil(L);
            return 1;
        }
        const std::size_t dot = key.find('.', start);
        const std::string part = key.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
        lua_getfield(L, -1, part.c_str());
        lua_remove(L, -2);
        if (dot == std::string::npos) {
            if (lua_isnil(L, -1)) {
                lua_pop(L, 1);
                if (has_default) lua_pushvalue(L, 2); else lua_pushnil(L);
            }
            return 1;
        }
        start = dot + 1;
    }
}

int api_config_all(lua_State* L) {
    Extension* ext = current_extension(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, ext->config_ref);
    return 1;
}

int api_document_has(lua_State* L) {
    Extension* ext = current_extension(L);
    ExtensionHost* host = ext->manager != nullptr ? ext->manager->host() : nullptr;
    lua_pushboolean(L, host != nullptr && host->has_document() ? 1 : 0);
    return 1;
}

int api_document_path(lua_State* L) {
    Extension* ext = current_extension(L);
    ExtensionHost* host = ext->manager != nullptr ? ext->manager->host() : nullptr;
    const std::string value = host != nullptr ? host->document_path() : std::string();
    lua_pushlstring(L, value.data(), value.size());
    return 1;
}

int api_document_title(lua_State* L) {
    Extension* ext = current_extension(L);
    ExtensionHost* host = ext->manager != nullptr ? ext->manager->host() : nullptr;
    const std::string value = host != nullptr ? host->document_title() : std::string();
    lua_pushlstring(L, value.data(), value.size());
    return 1;
}

int api_document_page_count(lua_State* L) {
    Extension* ext = current_extension(L);
    ExtensionHost* host = ext->manager != nullptr ? ext->manager->host() : nullptr;
    lua_pushinteger(L, host != nullptr ? host->page_count() : 0);
    return 1;
}

void push_outline(lua_State* L, const std::vector<OutlineItem>& items) {
    lua_createtable(L, static_cast<int>(items.size()), 0);
    int index = 1;
    for (const auto& item : items) {
        lua_createtable(L, 0, 4);
        lua_pushlstring(L, item.title.data(), item.title.size());
        lua_setfield(L, -2, "title");
        if (item.page >= 0) {
            lua_pushinteger(L, item.page + 1);
            lua_setfield(L, -2, "page");
        }
        lua_pushnumber(L, item.x);
        lua_setfield(L, -2, "x");
        lua_pushnumber(L, item.y);
        lua_setfield(L, -2, "y");
        push_outline(L, item.children);
        lua_setfield(L, -2, "children");
        lua_seti(L, -2, index++);
    }
}

int api_document_outline(lua_State* L) {
    Extension* ext = current_extension(L);
    ExtensionHost* host = ext->manager != nullptr ? ext->manager->host() : nullptr;
    push_outline(L, host != nullptr ? host->document_outline() : std::vector<OutlineItem>{});
    return 1;
}

int api_view_current_page(lua_State* L) {
    Extension* ext = current_extension(L);
    ExtensionHost* host = ext->manager != nullptr ? ext->manager->host() : nullptr;
    lua_pushinteger(L, host != nullptr && host->has_document() ? host->current_page() + 1 : 0);
    return 1;
}

int api_view_go_to_page(lua_State* L) {
    Extension* ext = current_extension(L);
    const lua_Integer page = luaL_checkinteger(L, 1);
    if (page < 1) return luaL_error(L, "go_to_page: page numbers are 1-based");
    const double x = lua_gettop(L) >= 2 && lua_isnumber(L, 2) ? lua_tonumber(L, 2) : 0.0;
    const double y = lua_gettop(L) >= 3 && lua_isnumber(L, 3) ? lua_tonumber(L, 3) : 0.0;
    ExtensionHost* host = ext->manager != nullptr ? ext->manager->host() : nullptr;
    if (host != nullptr) host->go_to_page(static_cast<int>(page - 1), x, y);
    return 0;
}

int api_view_next_page(lua_State* L) {
    Extension* ext = current_extension(L);
    ExtensionHost* host = ext->manager != nullptr ? ext->manager->host() : nullptr;
    if (host != nullptr && host->has_document()) {
        host->go_to_page(std::min(host->current_page() + 1, host->page_count() - 1), 0.0, 0.0);
    }
    return 0;
}

int api_view_prev_page(lua_State* L) {
    Extension* ext = current_extension(L);
    ExtensionHost* host = ext->manager != nullptr ? ext->manager->host() : nullptr;
    if (host != nullptr && host->has_document()) {
        host->go_to_page(std::max(host->current_page() - 1, 0), 0.0, 0.0);
    }
    return 0;
}

int api_view_first_page(lua_State* L) {
    Extension* ext = current_extension(L);
    ExtensionHost* host = ext->manager != nullptr ? ext->manager->host() : nullptr;
    if (host != nullptr && host->has_document()) host->go_to_page(0, 0.0, 0.0);
    return 0;
}

int api_view_last_page(lua_State* L) {
    Extension* ext = current_extension(L);
    ExtensionHost* host = ext->manager != nullptr ? ext->manager->host() : nullptr;
    if (host != nullptr && host->has_document()) host->go_to_page(std::max(host->page_count() - 1, 0), 0.0, 0.0);
    return 0;
}

int api_view_zoom(lua_State* L) {
    Extension* ext = current_extension(L);
    ExtensionHost* host = ext->manager != nullptr ? ext->manager->host() : nullptr;
    lua_pushnumber(L, host != nullptr ? host->zoom() : 1.0);
    return 1;
}

int api_view_set_zoom(lua_State* L) {
    Extension* ext = current_extension(L);
    const double zoom = luaL_checknumber(L, 1);
    if (!(zoom > 0.0) || zoom > 64.0) return luaL_error(L, "set_zoom: zoom must be between 0 and 64");
    ExtensionHost* host = ext->manager != nullptr ? ext->manager->host() : nullptr;
    if (host != nullptr) host->set_zoom(zoom);
    return 0;
}

int api_view_zoom_in(lua_State* L) {
    Extension* ext = current_extension(L);
    ExtensionHost* host = ext->manager != nullptr ? ext->manager->host() : nullptr;
    if (host != nullptr) host->set_zoom(host->zoom() * 1.15);
    return 0;
}

int api_view_zoom_out(lua_State* L) {
    Extension* ext = current_extension(L);
    ExtensionHost* host = ext->manager != nullptr ? ext->manager->host() : nullptr;
    if (host != nullptr) host->set_zoom(host->zoom() / 1.15);
    return 0;
}

int api_view_fit_width(lua_State* L) {
    Extension* ext = current_extension(L);
    ExtensionHost* host = ext->manager != nullptr ? ext->manager->host() : nullptr;
    if (host != nullptr) host->set_zoom_mode("fit-width");
    return 0;
}

int api_view_fit_page(lua_State* L) {
    Extension* ext = current_extension(L);
    ExtensionHost* host = ext->manager != nullptr ? ext->manager->host() : nullptr;
    if (host != nullptr) host->set_zoom_mode("fit-page");
    return 0;
}

int api_view_set_theme(lua_State* L) {
    Extension* ext = current_extension(L);
    const char* theme = luaL_checkstring(L, 1);
    if (std::strcmp(theme, "dark") != 0 && std::strcmp(theme, "light") != 0 &&
        std::strcmp(theme, "system") != 0) {
        return luaL_error(L, "set_theme: expected 'dark', 'light', or 'system'");
    }
    ExtensionHost* host = ext->manager != nullptr ? ext->manager->host() : nullptr;
    if (host != nullptr) host->set_theme(theme);
    return 0;
}

int api_view_set_sidebar(lua_State* L) {
    Extension* ext = current_extension(L);
    const char* tab = luaL_checkstring(L, 1);
    static const char* kTabs[] = {"none", "outline", "thumbnails", "bookmarks", "extensions"};
    bool valid = false;
    for (const char* candidate : kTabs) {
        if (std::strcmp(tab, candidate) == 0) valid = true;
    }
    if (!valid) return luaL_error(L, "set_sidebar: expected 'none', 'outline', 'thumbnails', 'bookmarks', or 'extensions'");
    ExtensionHost* host = ext->manager != nullptr ? ext->manager->host() : nullptr;
    if (host != nullptr) host->set_sidebar(tab);
    return 0;
}

int api_view_set_fullscreen(lua_State* L) {
    Extension* ext = current_extension(L);
    luaL_checktype(L, 1, LUA_TBOOLEAN);
    ExtensionHost* host = ext->manager != nullptr ? ext->manager->host() : nullptr;
    if (host != nullptr) host->set_fullscreen(lua_toboolean(L, 1) != 0);
    return 0;
}

int api_view_search(lua_State* L) {
    Extension* ext = current_extension(L);
    const char* query = luaL_checkstring(L, 1);
    ExtensionHost* host = ext->manager != nullptr ? ext->manager->host() : nullptr;
    if (host != nullptr) host->search(query);
    return 0;
}

int api_view_selection_text(lua_State* L) {
    Extension* ext = current_extension(L);
    ExtensionHost* host = ext->manager != nullptr ? ext->manager->host() : nullptr;
    const std::string text = host != nullptr ? host->selection_text() : std::string();
    lua_pushlstring(L, text.data(), text.size());
    return 1;
}

int api_clipboard_set(lua_State* L) {
    Extension* ext = current_extension(L);
    if (!has_permission(*ext, "clipboard")) {
        return luaL_error(L, "clipboard.set requires the 'clipboard' permission in the manifest");
    }
    std::size_t len = 0;
    const char* text = luaL_checklstring(L, 1, &len);
    ExtensionHost* host = ext->manager != nullptr ? ext->manager->host() : nullptr;
    if (host != nullptr) host->copy_to_clipboard(std::string(text, len));
    return 0;
}

int api_open_uri(lua_State* L) {
    Extension* ext = current_extension(L);
    if (!has_permission(*ext, "open")) {
        return luaL_error(L, "open_uri requires the 'open' permission in the manifest");
    }
    const char* uri = luaL_checkstring(L, 1);
    if (std::strncmp(uri, "https://", 8) != 0 && std::strncmp(uri, "http://", 7) != 0 &&
        std::strncmp(uri, "mailto:", 7) != 0) {
        return luaL_error(L, "open_uri: only http, https, and mailto URIs are allowed");
    }
    ExtensionHost* host = ext->manager != nullptr ? ext->manager->host() : nullptr;
    if (host != nullptr) host->open_uri(uri);
    return 0;
}

int api_require(lua_State* L) {
    Extension* ext = current_extension(L);
    const std::string module = luaL_checkstring(L, 1);
    if (!is_lua_module_name(module)) return luaL_error(L, "require: invalid module name");

    lua_getfield(L, LUA_REGISTRYINDEX, "ag.require.cache");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setfield(L, LUA_REGISTRYINDEX, "ag.require.cache");
    }
    lua_getfield(L, -1, module.c_str());
    if (!lua_isnil(L, -1)) {
        lua_remove(L, -2);
        return 1;
    }
    lua_pop(L, 2);

    std::string relative = module;
    std::replace(relative.begin(), relative.end(), '.', '/');
    const fs::path base(ext->dir);
    fs::path candidate = base / (relative + ".lua");
    std::error_code ec;
    if (!fs::is_regular_file(candidate, ec)) candidate = base / relative / "init.lua";
    if (!fs::is_regular_file(candidate, ec)) return luaL_error(L, "require: module not found");
    const fs::path canon_base = fs::weakly_canonical(base, ec);
    const fs::path canon_file = fs::weakly_canonical(candidate, ec);
    const fs::path rel = canon_file.lexically_relative(canon_base);
    if (rel.empty() || rel.generic_string().rfind("..", 0) == 0) {
        return luaL_error(L, "require: module escapes the extension directory");
    }

    std::string error;
    if (!load_chunk(*ext, candidate, error)) {
        lua_pushlstring(L, error.data(), error.size());
        return lua_error(L);
    }
    if (!protected_call(*ext, 0, 1)) {
        lua_pushlstring(L, ext->last_error.data(), ext->last_error.size());
        return lua_error(L);
    }
    lua_getfield(L, LUA_REGISTRYINDEX, "ag.require.cache");
    lua_pushvalue(L, -2);
    lua_setfield(L, -2, module.c_str());
    lua_pop(L, 1);
    return 1;
}

void set_fn(lua_State* L, const char* name, lua_CFunction fn) {
    lua_pushcfunction(L, fn);
    lua_setfield(L, -2, name);
}

void open_subtable(lua_State* L, int parent, const char* name) {
    lua_newtable(L);
    lua_pushvalue(L, -1);
    lua_setfield(L, parent, name);
}

void install_api(Extension& ext) {
    lua_State* L = ext.state;
    lua_newtable(L);
    const int ag = lua_gettop(L);

    lua_pushinteger(L, kExtensionApiVersion);
    lua_setfield(L, ag, "api_version");
    lua_pushlstring(L, kVersion, std::strlen(kVersion));
    lua_setfield(L, ag, "host_version");
    set_fn(L, "log", api_log);
    set_fn(L, "notify", api_notify);
    set_fn(L, "register_command", api_register_command);
    set_fn(L, "on", api_on);
    set_fn(L, "open_uri", api_open_uri);
    set_fn(L, "require", api_require);

    lua_newtable(L);
    lua_pushlstring(L, ext.info.id.data(), ext.info.id.size());
    lua_setfield(L, -2, "id");
    lua_pushlstring(L, ext.info.name.data(), ext.info.name.size());
    lua_setfield(L, -2, "name");
    lua_pushlstring(L, ext.info.version.data(), ext.info.version.size());
    lua_setfield(L, -2, "version");
    lua_pushlstring(L, ext.info.path.data(), ext.info.path.size());
    lua_setfield(L, -2, "path");
    lua_setfield(L, ag, "extension");

    open_subtable(L, ag, "ui");
    set_fn(L, "add_status_item", api_ui_add_status_item);
    set_fn(L, "add_panel", api_ui_add_panel);
    set_fn(L, "set_overlays", api_ui_set_overlays);
    set_fn(L, "clear_overlays", api_ui_clear_overlays);
    set_fn(L, "refresh", api_ui_refresh);
    set_fn(L, "notify", api_notify);
    lua_pop(L, 1);

    open_subtable(L, ag, "commands");
    set_fn(L, "invoke", api_commands_invoke);
    set_fn(L, "list", api_commands_list);
    lua_pop(L, 1);

    open_subtable(L, ag, "config");
    set_fn(L, "get", api_config_get);
    set_fn(L, "all", api_config_all);
    lua_pop(L, 1);

    open_subtable(L, ag, "document");
    set_fn(L, "has_document", api_document_has);
    set_fn(L, "path", api_document_path);
    set_fn(L, "title", api_document_title);
    set_fn(L, "page_count", api_document_page_count);
    set_fn(L, "outline", api_document_outline);
    lua_pop(L, 1);

    open_subtable(L, ag, "view");
    set_fn(L, "current_page", api_view_current_page);
    set_fn(L, "go_to_page", api_view_go_to_page);
    set_fn(L, "next_page", api_view_next_page);
    set_fn(L, "prev_page", api_view_prev_page);
    set_fn(L, "first_page", api_view_first_page);
    set_fn(L, "last_page", api_view_last_page);
    set_fn(L, "zoom", api_view_zoom);
    set_fn(L, "set_zoom", api_view_set_zoom);
    set_fn(L, "zoom_in", api_view_zoom_in);
    set_fn(L, "zoom_out", api_view_zoom_out);
    set_fn(L, "fit_width", api_view_fit_width);
    set_fn(L, "fit_page", api_view_fit_page);
    set_fn(L, "set_theme", api_view_set_theme);
    set_fn(L, "set_sidebar", api_view_set_sidebar);
    set_fn(L, "set_fullscreen", api_view_set_fullscreen);
    set_fn(L, "search", api_view_search);
    set_fn(L, "selection_text", api_view_selection_text);
    lua_pop(L, 1);

    open_subtable(L, ag, "clipboard");
    set_fn(L, "set", api_clipboard_set);
    lua_pop(L, 1);

    open_subtable(L, ag, "selection");
    set_fn(L, "text", api_view_selection_text);
    lua_pop(L, 1);

    lua_pushvalue(L, ag);
    lua_setglobal(L, "ag");
    lua_pop(L, 1);
}

void strip_globals(lua_State* L) {
    const char* removed[] = {"dofile", "loadfile", "load", "loadstring", "require"};
    for (const char* name : removed) {
        lua_pushnil(L);
        lua_setglobal(L, name);
    }
    lua_getglobal(L, "os");
    if (lua_istable(L, -1)) {
        const char* unsafe[] = {"execute", "exit", "remove", "rename", "tmpname", "setlocale", "getenv"};
        for (const char* name : unsafe) {
            lua_pushnil(L);
            lua_setfield(L, -2, name);
        }
    }
    lua_pop(L, 1);
    lua_pushcfunction(L, api_print);
    lua_setglobal(L, "print");
    lua_pushcfunction(L, api_require);
    lua_setglobal(L, "require");
}

bool create_state(Extension& ext, std::string& error) {
    ext.alloc = AllocState{};
#if LUA_VERSION_NUM >= 505
    ext.state = lua_newstate(lua_allocator, &ext.alloc, 0);
#else
    ext.state = lua_newstate(lua_allocator, &ext.alloc);
#endif
    if (ext.state == nullptr) {
        error = "failed to create Lua state (memory limit)";
        return false;
    }
    lua_State* L = ext.state;
    *static_cast<Extension**>(lua_getextraspace(L)) = &ext;
    lua_sethook(L, instruction_hook, LUA_MASKCOUNT, kHookCount);

    const struct {
        const char* name;
        lua_CFunction open;
    } libs[] = {
        {LUA_GNAME, luaopen_base},        {LUA_TABLIBNAME, luaopen_table}, {LUA_STRLIBNAME, luaopen_string},
        {LUA_MATHLIBNAME, luaopen_math},  {LUA_UTF8LIBNAME, luaopen_utf8}, {LUA_COLIBNAME, luaopen_coroutine},
        {LUA_OSLIBNAME, luaopen_os},
    };
    for (const auto& lib : libs) {
        luaL_requiref(L, lib.name, lib.open, 1);
        lua_pop(L, 1);
    }
    strip_globals(L);
    return true;
}

void apply_manifest(Extension& ext, const Manifest& manifest) {
    ext.info.name = manifest.name;
    ext.info.version = manifest.version;
    ext.info.description = manifest.description;
    ext.info.author = manifest.author;
    ext.info.api_version = manifest.api_version;
    ext.permissions.clear();
    ext.permissions.insert(manifest.permissions.begin(), manifest.permissions.end());
}

bool run_manifest_file(Extension& ext, const fs::path& path, Manifest& manifest, std::string& error) {
    if (!load_chunk(ext, path, error)) return false;
    if (!protected_call(ext, 0, 1)) {
        error = ext.last_error;
        return false;
    }
    lua_State* L = ext.state;
    const bool ok = parse_manifest(L, -1, manifest, true, error);
    lua_pop(L, 1);
    return ok;
}

bool run_entry_file(Extension& ext, const fs::path& path, std::string& error) {
    if (!load_chunk(ext, path, error)) return false;
    if (!protected_call(ext, 0, 0)) {
        error = ext.last_error;
        return false;
    }
    return true;
}

void load_config(Extension& ext) {
    lua_State* L = ext.state;
    int ref = LUA_NOREF;
    const fs::path config_path = fs::path(user_config_dir()) / "extensions" / ext.info.id / "config.lua";
    std::error_code ec;
    if (fs::is_regular_file(config_path, ec)) {
        std::string error;
        if (load_chunk(ext, config_path, error)) {
            if (protected_call(ext, 0, 1)) {
                if (lua_istable(L, -1)) {
                    ref = luaL_ref(L, LUA_REGISTRYINDEX);
                } else {
                    lua_pop(L, 1);
                    host_log(ext, "warning", "config.lua must return a table; using defaults");
                }
            }
        } else {
            host_log(ext, "warning", error);
        }
        ext.last_error.clear();
    }
    if (ref == LUA_NOREF) {
        lua_newtable(L);
        ref = luaL_ref(L, LUA_REGISTRYINDEX);
    }
    ext.config_ref = ref;
}

std::string state_file_path() { return join_path(user_config_dir(), "extensions.state"); }

void load_enabled_state(std::unordered_map<std::string, bool>& state) {
    state.clear();
    std::ifstream file(state_file_path());
    std::string line;
    while (std::getline(file, line)) {
        if (line.empty() || line.front() == '#') continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string id = line.substr(0, eq);
        const std::string value = line.substr(eq + 1);
        if (id.empty()) continue;
        if (value == "0") state[id] = false;
        else if (value == "1") state[id] = true;
    }
}

void save_enabled_state(const std::unordered_map<std::string, bool>& state) {
    std::error_code ec;
    fs::create_directories(user_config_dir(), ec);
    const fs::path path(state_file_path());
    const fs::path temp = path.string() + ".tmp";
    {
        std::ofstream file(temp, std::ios::trunc);
        if (!file) return;
        file << "# Atomic Glance extension state: id=1 enabled, id=0 disabled\n";
        std::vector<std::string> ids;
        ids.reserve(state.size());
        for (const auto& [id, enabled] : state) ids.push_back(id);
        std::sort(ids.begin(), ids.end());
        for (const auto& id : ids) file << id << '=' << (state.at(id) ? '1' : '0') << '\n';
    }
    fs::rename(temp, path, ec);
}

std::string panel_block_type(lua_State* L, int index) {
    const std::string type = table_string(L, index, "type");
    return type.empty() ? "text" : type;
}

void parse_panel_blocks(lua_State* L, int table, std::vector<PanelBlock>& blocks) {
    const int abs = lua_absindex(L, table);
    const lua_Integer count = luaL_len(L, abs);
    for (lua_Integer i = 1; i <= count && blocks.size() < 200; ++i) {
        lua_geti(L, abs, i);
        if (lua_istable(L, -1)) {
            PanelBlock block;
            block.type = panel_block_type(L, -1);
            if (block.type == "heading" || block.type == "text" || block.type == "note") {
                block.text = table_string(L, -1, "text");
                if (!block.text.empty()) blocks.push_back(std::move(block));
            } else if (block.type == "button") {
                block.label = table_string(L, -1, "label");
                block.command = table_string(L, -1, "command");
                block.arg = table_string(L, -1, "arg");
                if (!block.label.empty() && !block.command.empty()) blocks.push_back(std::move(block));
            } else if (block.type == "list") {
                lua_getfield(L, -1, "items");
                if (lua_istable(L, -1)) {
                    const lua_Integer item_count = luaL_len(L, -1);
                    for (lua_Integer k = 1; k <= item_count && block.items.size() < 200; ++k) {
                        lua_geti(L, -1, k);
                        std::string item = value_to_string(L, -1);
                        lua_pop(L, 1);
                        if (!item.empty()) block.items.push_back(std::move(item));
                    }
                }
                lua_pop(L, 1);
                if (!block.items.empty()) blocks.push_back(std::move(block));
            } else if (block.type == "progress") {
                lua_getfield(L, -1, "value");
                block.value = lua_isnumber(L, -1) ? std::clamp(lua_tonumber(L, -1), 0.0, 1.0) : 0.0;
                lua_pop(L, 1);
                block.text = table_string(L, -1, "text");
                blocks.push_back(std::move(block));
            } else if (block.type == "separator") {
                blocks.push_back(std::move(block));
            }
        }
        lua_pop(L, 1);
    }
}

}  // namespace

struct ExtensionManager::Impl {
    std::vector<std::unique_ptr<Extension>> active;
    std::unordered_map<std::string, Extension*> by_id;
    std::unordered_map<std::string, bool> enabled_state;
    int call_depth = 0;
};

struct ExtensionAccess {
    static ExtensionManager::Impl& impl(ExtensionManager& manager) { return *manager.impl_; }
    static std::vector<ExtensionInfo>& infos(ExtensionManager& manager) { return manager.infos_; }
    static Extension* find_active(ExtensionManager& manager, const std::string& id) {
        auto& active = manager.impl_->by_id;
        const auto it = active.find(id);
        return it == active.end() ? nullptr : it->second;
    }
    static void rebuild_commands(ExtensionManager& manager) {
        manager.commands_.clear();
        for (const auto& ext : manager.impl_->active) {
            for (const auto& command : ext->commands) {
                CommandInfo info;
                info.id = command.id;
                info.extension_id = ext->info.id;
                info.title = command.title;
                info.description = command.description;
                info.keybinding = command.keybinding;
                manager.commands_.push_back(std::move(info));
            }
        }
    }
};

namespace {

void add_inactive_info(ExtensionManager& manager, ExtensionInfo info, const std::string& error,
                       ExtensionHost* host) {
    info.enabled = false;
    info.error = error;
    if (host != nullptr && !error.empty()) host->log(info.id, "error", error);
    ExtensionAccess::infos(manager).push_back(std::move(info));
}

void load_extension_path(ExtensionManager& manager, const fs::path& path, bool is_directory) {
    auto& impl = ExtensionAccess::impl(manager);
    ExtensionHost* host = manager.host();
    auto ext = std::make_unique<Extension>();
    ext->manager = &manager;
    ext->info.path = path.generic_string();
    ext->info.directory = is_directory;
    ext->dir = is_directory ? path.generic_string() : path.parent_path().generic_string();
    std::string error;

    if (is_directory) {
        if (!create_state(*ext, error)) {
            add_inactive_info(manager, ext->info, error, host);
            return;
        }
        Manifest manifest;
        if (!run_manifest_file(*ext, path / "manifest.lua", manifest, error)) {
            ext->info.id = manifest.id.empty() ? path.filename().string() : manifest.id;
            if (!manifest.name.empty()) ext->info.name = manifest.name;
            add_inactive_info(manager, ext->info, error, host);
            return;
        }
        ext->info.id = manifest.id;
        apply_manifest(*ext, manifest);
        if (impl.by_id.find(manifest.id) != impl.by_id.end()) {
            if (host != nullptr) host->log(manifest.id, "warning", "duplicate extension id ignored");
            return;
        }
        bool enabled = manifest.default_enabled;
        const auto state = impl.enabled_state.find(manifest.id);
        if (state != impl.enabled_state.end()) enabled = state->second;
        if (!enabled) {
            ext->info.enabled = false;
            ExtensionAccess::infos(manager).push_back(ext->info);
            return;
        }
        install_api(*ext);
        load_config(*ext);
        if (!run_entry_file(*ext, path / manifest.main, error)) {
            add_inactive_info(manager, ext->info, error, host);
            return;
        }
    } else {
        const std::string id = path.stem().string();
        if (!valid_identifier(id)) {
            ExtensionInfo info;
            info.path = path.generic_string();
            add_inactive_info(manager, info, "file name is not a valid extension id", host);
            return;
        }
        ext->info.id = id;
        if (!create_state(*ext, error)) {
            add_inactive_info(manager, ext->info, error, host);
            return;
        }
        install_api(*ext);
        load_config(*ext);
        if (!load_chunk(*ext, path, error) || !protected_call(*ext, 0, 1)) {
            if (error.empty()) error = ext->last_error;
            add_inactive_info(manager, ext->info, error, host);
            return;
        }
        lua_State* L = ext->state;
        Manifest manifest;
        if (!parse_manifest(L, -1, manifest, false, error)) {
            lua_pop(L, 1);
            add_inactive_info(manager, ext->info, error, host);
            return;
        }
        lua_pop(L, 1);
        if (!manifest.id.empty() && manifest.id != id) {
            add_inactive_info(manager, ext->info, "manifest 'id' must match the file name for single-file extensions",
                              host);
            return;
        }
        manifest.id = id;
        apply_manifest(*ext, manifest);
        if (impl.by_id.find(id) != impl.by_id.end()) {
            if (host != nullptr) host->log(id, "warning", "duplicate extension id ignored");
            return;
        }
        bool enabled = manifest.default_enabled;
        const auto state = impl.enabled_state.find(id);
        if (state != impl.enabled_state.end()) enabled = state->second;
        if (!enabled) {
            ext->info.enabled = false;
            ExtensionAccess::infos(manager).push_back(ext->info);
            return;
        }
    }

    ext->info.enabled = true;
    ext->info.error.clear();
    ext->last_error.clear();
    ExtensionAccess::infos(manager).push_back(ext->info);
    impl.by_id[ext->info.id] = ext.get();
    impl.active.push_back(std::move(ext));
}

}  // namespace

ExtensionManager::ExtensionManager() : impl_(std::make_unique<Impl>()) {
    load_enabled_state(impl_->enabled_state);
}

ExtensionManager::~ExtensionManager() { unload_all(); }

void ExtensionManager::unload_all() {
    if (!impl_) return;
    impl_->by_id.clear();
    impl_->active.clear();
    impl_->call_depth = 0;
    commands_.clear();
    infos_.clear();
}

int ExtensionManager::load_from_roots(const std::vector<std::string>& roots) {
    roots_ = roots;
    unload_all();
    load_enabled_state(impl_->enabled_state);

    for (const auto& root_string : roots_) {
        const fs::path root(root_string);
        std::error_code ec;
        if (!fs::is_directory(root, ec)) continue;
        if (fs::is_regular_file(root / "manifest.lua", ec)) {
            load_extension_path(*this, root, true);
            continue;
        }
        std::vector<fs::path> entries;
        for (const auto& entry : fs::directory_iterator(root, ec)) {
            if (ec) break;
            entries.push_back(entry.path());
        }
        std::sort(entries.begin(), entries.end());
        for (const auto& entry : entries) {
            const std::string name = entry.filename().string();
            if (name.empty() || name.front() == '.' || name.front() == '_') continue;
            if (fs::is_directory(entry, ec)) {
                if (fs::is_regular_file(entry / "manifest.lua", ec)) load_extension_path(*this, entry, true);
            } else if (fs::is_regular_file(entry, ec) && entry.extension() == ".lua" && name != "manifest.lua" &&
                       name != "init.lua" && name != "config.lua") {
                load_extension_path(*this, entry, false);
            }
        }
    }
    ExtensionAccess::rebuild_commands(*this);
    return static_cast<int>(impl_->active.size());
}

void ExtensionManager::reload() { load_from_roots(roots_); }

const ExtensionInfo* ExtensionManager::find_extension(const std::string& id) const {
    for (const auto& info : infos_) {
        if (info.id == id) return &info;
    }
    return nullptr;
}

bool ExtensionManager::set_enabled(const std::string& id, bool enabled) {
    if (find_extension(id) == nullptr) return false;
    impl_->enabled_state[id] = enabled;
    save_enabled_state(impl_->enabled_state);
    reload();
    return true;
}

const CommandInfo* ExtensionManager::find_command(const std::string& id) const {
    for (const auto& command : commands_) {
        if (command.id == id) return &command;
    }
    return nullptr;
}

bool ExtensionManager::invoke_command(const std::string& id, const std::string& arg) {
    Extension* target = nullptr;
    CommandEntry* target_command = nullptr;
    for (const auto& ext : impl_->active) {
        for (auto& command : ext->commands) {
            if (command.id == id) {
                target = ext.get();
                target_command = &command;
                break;
            }
        }
        if (target != nullptr) break;
    }
    if (target == nullptr || target_command == nullptr) {
        if (host_ != nullptr) host_->log("core", "warning", "unknown command: " + id);
        return false;
    }
    if (impl_->call_depth >= kMaxCallDepth) {
        log_error(*target, "command recursion limit exceeded");
        return false;
    }
    ++impl_->call_depth;
    lua_State* L = target->state;
    lua_rawgeti(L, LUA_REGISTRYINDEX, target_command->callback_ref);
    push_ctx_table(L, host_);
    lua_pushlstring(L, id.data(), id.size());
    lua_setfield(L, -2, "command");
    lua_pushlstring(L, arg.data(), arg.size());
    lua_setfield(L, -2, "arg");
    lua_newtable(L);
    lua_pushlstring(L, arg.data(), arg.size());
    lua_setfield(L, -2, "value");
    lua_setfield(L, -2, "args");
    const bool ok = protected_call(*target, 1, 0);
    --impl_->call_depth;
    return ok;
}

void ExtensionManager::emit_event(const std::string& event, const EventContext& context) {
    for (const auto& ext : impl_->active) {
        const auto it = ext->hooks.find(event);
        if (it == ext->hooks.end()) continue;
        const std::vector<int> refs = it->second;
        for (int ref : refs) {
            lua_State* L = ext->state;
            lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
            push_ctx_table(L, host_);
            lua_pushlstring(L, event.data(), event.size());
            lua_setfield(L, -2, "event");
            lua_pushlstring(L, context.text.data(), context.text.size());
            lua_setfield(L, -2, "text");
            lua_pushlstring(L, context.detail.data(), context.detail.size());
            lua_setfield(L, -2, "detail");
            lua_pushlstring(L, context.path.data(), context.path.size());
            lua_setfield(L, -2, "path");
            lua_pushlstring(L, context.title.data(), context.title.size());
            lua_setfield(L, -2, "title");
            if (context.page_count > 0) {
                lua_pushinteger(L, context.page_count);
                lua_setfield(L, -2, "page_count");
                lua_pushinteger(L, context.page + 1);
                lua_setfield(L, -2, "page");
            }
            if (context.zoom > 0.0) {
                lua_pushnumber(L, context.zoom);
                lua_setfield(L, -2, "zoom");
            }
            protected_call(*ext, 1, 0);
        }
    }
}

std::vector<StatusItem> ExtensionManager::status_items() {
    std::vector<StatusItem> items;
    for (const auto& ext : impl_->active) {
        for (const auto& entry : ext->status_items) {
            lua_State* L = ext->state;
            std::string text;
            if (entry.is_function) {
                lua_rawgeti(L, LUA_REGISTRYINDEX, entry.value_ref);
                push_ctx_table(L, host_);
                if (!protected_call(*ext, 1, 1)) continue;
                text = value_to_string(L, -1);
                lua_pop(L, 1);
            } else {
                lua_rawgeti(L, LUA_REGISTRYINDEX, entry.value_ref);
                text = value_to_string(L, -1);
                lua_pop(L, 1);
            }
            if (text.empty()) continue;
            StatusItem item;
            item.extension_id = ext->info.id;
            item.id = entry.id;
            item.text = std::move(text);
            item.level = "info";
            items.push_back(std::move(item));
        }
    }
    return items;
}

std::vector<PanelInfo> ExtensionManager::panels() const {
    std::vector<PanelInfo> result;
    for (const auto& ext : impl_->active) {
        for (const auto& panel : ext->panels) {
            result.push_back(PanelInfo{ext->info.id, panel.title, panel.id});
        }
    }
    return result;
}

bool ExtensionManager::render_panel(const std::string& extension_id, const std::string& panel_id,
                                    std::vector<PanelBlock>& blocks) {
    blocks.clear();
    Extension* ext = ExtensionAccess::find_active(*this, extension_id);
    if (ext == nullptr) return false;
    const PanelEntry* entry = nullptr;
    for (const auto& panel : ext->panels) {
        if (panel.id == panel_id) {
            entry = &panel;
            break;
        }
    }
    if (entry == nullptr) return false;
    lua_State* L = ext->state;
    lua_rawgeti(L, LUA_REGISTRYINDEX, entry->render_ref);
    push_ctx_table(L, host_);
    if (!protected_call(*ext, 1, 1)) return false;
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        log_error(*ext, "panel render function must return a table of blocks");
        return false;
    }
    parse_panel_blocks(L, -1, blocks);
    lua_pop(L, 1);
    return true;
}

std::vector<OverlayRect> ExtensionManager::overlays() const {
    std::vector<OverlayRect> result;
    for (const auto& ext : impl_->active) {
        result.insert(result.end(), ext->overlays.begin(), ext->overlays.end());
    }
    return result;
}

std::string ExtensionManager::last_error(const std::string& extension_id) const {
    for (const auto& ext : impl_->active) {
        if (ext->info.id == extension_id) return ext->last_error;
    }
    if (const auto* info = find_extension(extension_id); info != nullptr) return info->error;
    return {};
}

}  // namespace ag
