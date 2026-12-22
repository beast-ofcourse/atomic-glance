# Atomic Glance Extension SDK

Extensions add commands, workflows, UI, and automation to Atomic Glance in Lua 5.4. They are discovered at runtime, run in a sandboxed state, and can be enabled, disabled, reloaded, installed, and distributed without rebuilding the C++ core.

- [Quick start](#quick-start)
- [Extension formats](#extension-formats)
- [Manifest reference](#manifest-reference)
- [Discovery, lifecycle, and state](#discovery-lifecycle-and-state)
- [Configuration](#configuration)
- [Sandbox and limits](#sandbox-and-limits)
- [Lua API reference](#lua-api-reference)
- [Events](#events)
- [UI building blocks](#ui-building-blocks)
- [Keybindings](#keybindings)
- [Packaging and distribution](#packaging-and-distribution)
- [Debugging](#debugging)
- [Bundled reference extensions](#bundled-reference-extensions)

## Quick start

A single-file extension is the fastest way to start. Save this as `page-badge.lua` in your user extension directory:

```lua
ag.register_command({
  id = "announce",
  title = "Announce current page",
  description = "Notify with the current page number",
  keybinding = "Ctrl+Alt+P",
  run = function(ctx)
    if not ctx.has_document then
      ag.notify("Open a document first", "warning")
      return
    end
    ag.notify(string.format("Page %d of %d", ctx.page, ctx.page_count), "info")
  end,
})

ag.ui.add_status_item({
  id = "badge",
  text = function(ctx)
    return ctx.has_document and string.format("P%d/%d", ctx.page, ctx.page_count) or ""
  end,
})

return {
  name = "Page Badge",
  version = "1.0.0",
  description = "Announces the current page.",
  api_version = 1,
}
```

Install it from the command line and verify that it loads:

```bash
./build/atomic-glance-cli install-extension page-badge.lua
./build/atomic-glance-cli extensions
./build/atomic-glance-cli run-command tests/fixtures/sample.pdf page-badge.announce
```

In the application, open the Extensions tab in the sidebar (`win.sidebar-extensions`), press **Reload extensions**, and run the command from the command palette (`Ctrl+K`), its keybinding, or the extension's panel.

> Page numbers in the Lua API are **1-based**. Page numbers in the C++ core are 0-based. `ctx.page` is 1-based and is `0` when no document is open.

## Extension formats

### Directory extension

```
my-extension/
  manifest.lua     -- required; returns the manifest table
  init.lua         -- entry script (or the file named by manifest.main)
  util.lua         -- optional modules loaded with require("util")
  ...
```

`manifest.lua` is evaluated in an isolated state before the API is installed, so it must only return a table:

```lua
return {
  id = "my-extension",          -- required; must be a valid identifier
  name = "My Extension",
  version = "1.0.0",
  description = "What this extension does",
  author = "Your Name",
  main = "init.lua",            -- optional; default "init.lua"
  api_version = 1,
  default_enabled = true,
  permissions = { "clipboard" },
}
```

### Single-file extension

A `.lua` file in an extension root whose name is not `manifest.lua`, `init.lua`, or `config.lua` is loaded as a single-file extension:

- The extension id is the file name without `.lua`. It must be a valid identifier.
- The file is executed with the full API installed and must `return` its manifest table.
- `id` is optional in the returned table; if present it must equal the file name.
- `ag.extension.path` is the file path; `require` resolves modules relative to the file's directory.

## Manifest reference

| Field | Type | Default | Notes |
| --- | --- | --- | --- |
| `id` | string | required for directories; file stem for single files | 1–64 characters: letters, digits, `.`, `_`, `-`; must not start with `.`, `_`, or `-` |
| `name` | string | `id` | Display name |
| `version` | string | `"0.0.0"` | Free-form version string |
| `description` | string | `""` | Shown in the Extensions tab |
| `author` | string | `""` | Shown in the CLI listing |
| `main` | string | `"init.lua"` | Directory extensions only; relative path inside the extension, no `..`, no absolute paths |
| `api_version` | integer | `1` | Host supports `1`; anything else fails to load |
| `default_enabled` | boolean | `true` | Overridden by saved enabled state |
| `permissions` | array of strings | `{}` | Currently `"clipboard"` and `"open"` |

Invalid manifest fields (wrong type, bad id, bad `main`, unknown `api_version`) produce a load error. The extension stays listed as inactive with the error in its `error` field and in the extension log.

## Discovery, lifecycle, and state

Extension roots are scanned in this order:

1. `<executable dir>/extensions`
2. `<executable dir>/../share/atomic-glance/extensions`
3. `<executable dir>/../Resources/extensions`
4. `<user config dir>/extensions`

`<user config dir>` is `~/.config/atomic-glance` on Linux (respecting `XDG_CONFIG_HOME`), `~/Library/Application Support/atomic-glance` on macOS, and `%APPDATA%\atomic-glance` on Windows.

Within a root:

- If the root itself contains `manifest.lua`, the root is loaded as one directory extension.
- Otherwise entries are sorted by name. Entries starting with `.` or `_` are skipped.
- Subdirectories containing `manifest.lua` are directory extensions.
- `.lua` files other than `manifest.lua`, `init.lua`, and `config.lua` are single-file extensions.
- The first extension with a given id wins; later duplicates are ignored with a warning.

Lifecycle:

1. **Load** — on application startup and on every reload. For each enabled extension the host creates a private Lua state, installs the API, loads configuration, and runs the entry script. Commands, status items, panels, and event hooks are registered during that execution.
2. **Run** — commands run on the UI thread from the palette, a keybinding, a panel button, another extension (`ag.commands.invoke`), or the CLI (`run-command`). Events are delivered synchronously to every registered handler. Status item functions and panel render functions are called when the UI refreshes.
3. **Disable / enable** — the toggle in the Extensions tab calls `set_enabled(id, enabled)`: the state is persisted and all extensions are reloaded. Disabled extensions are listed but not executed.
4. **Reload** — the reload button, the main menu, or the CLI/API reloads every root and rebuilds the Lua states, commands, panels, and status items. Open panels that no longer exist are closed.
5. **Unload** — closing the document releases page resources but keeps extensions loaded. Closing the window emits `shutdown` and unloads all Lua states.

Enabled state is stored in `<user config dir>/atomic-glance/extensions.state`:

```
# Atomic Glance extension state: id=1 enabled, id=0 disabled
hello=1
page-metrics=1
```

A saved entry overrides `default_enabled`. The file is written atomically.

Load errors and runtime errors are reported through the host log. A failing extension does not crash the host: the error is trapped, recorded as `last_error`, and logged; when a command fails, the UI shows "Command failed — see the extension log".

## Configuration

Users configure an extension with a Lua file at:

```
<user config dir>/extensions/<extension-id>/config.lua
```

The file is evaluated before the entry script runs and must return a table. It is read once per load; edit it and reload extensions to apply changes.

```lua
-- ~/.config/atomic-glance/extensions/hello/config.lua
return {
  greeting = "Hello from my config!",
  overlay = {
    color = "#38bdf8",
    alpha = 0.35,
  },
}
```

Read values with dotted paths and optional defaults:

```lua
local greeting = ag.config.get("greeting", "Hello from Lua!")
local alpha = ag.config.get("overlay.alpha", 0.28)
local all = ag.config.all()  -- the whole table, or {} if none
```

A missing file yields an empty table. If `config.lua` fails to load or returns a non-table, a warning is logged and an empty table is used. Configuration is data only — it runs with the same sandbox as the extension.

## Sandbox and limits

Each extension runs in its own `lua_State` with a private allocator, instruction hook, and restricted globals. Extensions cannot read or write files, spawn processes, access the network, load native libraries, or inspect other extensions' states.

Available standard libraries: `base`, `table`, `string`, `math`, `utf8`, `coroutine`, and a reduced `os` containing only `clock`, `date`, `difftime`, and `time`.

Not available:

- `io`, `package`, `debug`
- `dofile`, `loadfile`, `load`, `loadstring`
- `os.execute`, `os.exit`, `os.remove`, `os.rename`, `os.tmpname`, `os.setlocale`, `os.getenv`
- unrestricted `require`

`print(...)` is redirected to the extension log at `info` level.

`require(name)` (also `ag.require`) loads Lua modules from the extension's own directory:

- Module names may contain letters, digits, `_`, `-`, and `.`; dots map to directory separators.
- `require("util")` resolves `util.lua` or `util/init.lua` next to the extension.
- Resolved paths are canonicalized and must stay inside the extension directory; escapes raise an error.
- Modules are cached per extension.
- For directory extensions the base is the extension directory; for single-file extensions it is the file's parent directory.

Hard limits:

| Limit | Value |
| --- | --- |
| Lua memory per extension | 16 MiB |
| Instructions per call / hook / event handler | 5,000,000 |
| Instruction hook interval | every 10,000 instructions |
| Nested command invocation depth | 8 |
| Script file size | 4 MiB |
| Overlays per `ag.ui.set_overlays` call | 2,000 |
| Panel blocks per render / items per list | 200 |

Exceeding the instruction budget raises `"instruction budget exceeded"`; exceeding memory makes Lua allocations fail; runaway recursion in `ag.commands.invoke` is rejected with `"command recursion limit exceeded"`.

Permissions gate the two host capabilities that cross the sandbox boundary:

| Permission | Required by |
| --- | --- |
| `clipboard` | `ag.clipboard.set(text)` |
| `open` | `ag.open_uri(uri)` |

Calling a gated function without its permission raises a Lua error that the host reports in the log. `ag.open_uri` additionally accepts only `http://`, `https://`, and `mailto:` URIs.

## Lua API reference

Global table `ag`:

| Field / function | Description |
| --- | --- |
| `ag.api_version` | Host extension API version (`1`) |
| `ag.host_version` | Application version string |
| `ag.extension.id/name/version/path` | Identity of the running extension |
| `ag.log(message)` / `ag.log(level, message)` | Append to the extension log. `level` is `"info"`, `"warning"`, or `"error"` |
| `ag.notify(message, level)` | Show a transient status-bar notification. `level` defaults to `"info"`; also `"warning"`, `"error"` |
| `ag.register_command(spec)` | Register a command (see below) |
| `ag.on(event, handler)` | Register an event handler (see [Events](#events)) |
| `ag.open_uri(uri)` | Open an `http`, `https`, or `mailto` URI in the system handler. Requires `"open"` |
| `ag.require(name)` | Load an extension-local Lua module (same as global `require`) |

### Commands

```lua
ag.register_command({
  id = "report",                     -- suffix; full id becomes "<extension>.<id>"
  title = "Report document metrics", -- shown in palette, panels, Extensions tab
  description = "What it does",      -- optional; shown in palette and CLI
  keybinding = "Ctrl+Alt+M",         -- optional
  run = function(ctx) ... end,       -- required
})
```

- `id` must be 1–64 characters of letters, digits, `_`, `-`, `.`, and must be unique within the extension. The registered command id is `<extension-id>.<id>`.
- `run` receives a context table `ctx` (see [Context table](#context-table)).
- Commands appear in the command palette, the Extensions tab, and `atomic-glance-cli extensions`.
- A command that throws is logged and reported to the user; it does not stop other commands.

### Context table

Command callbacks receive:

| Field | Type | Description |
| --- | --- | --- |
| `has_document` | boolean | Whether a document is open |
| `page` | integer | Current page, 1-based; `0` when no document is open |
| `page_count` | integer | Number of pages, `0` when no document is open |
| `zoom` | number | Current zoom factor (`1.0` = 100%) |
| `selection` | string | Current selected text (empty if none) |
| `command` | string | Full command id being run |
| `arg` | string | Argument string passed to the command (empty if none) |
| `args` | table | `{ value = arg }` |

Status item text functions and panel render functions receive the same base fields without `command`/`arg`/`args`.

Event handlers receive the base fields plus `event`, `text`, `detail`, `path`, and `title`; `page` and `page_count` reflect the event context when available. See [Events](#events).

### Document

| Function | Returns | Description |
| --- | --- | --- |
| `ag.document.has_document()` | boolean | True when a document is open |
| `ag.document.path()` | string | Absolute file path, or `""` |
| `ag.document.title()` | string | Document title metadata, or `""` |
| `ag.document.page_count()` | integer | Page count, or `0` |
| `ag.document.outline()` | array | Top-level outline entries; each entry has `title`, `page` (1-based, absent if the entry has no destination), `x`, `y` (PDF points), and `children` (nested array) |

### View

| Function | Description |
| --- | --- |
| `ag.view.current_page()` | Current page, 1-based; `0` when no document is open |
| `ag.view.go_to_page(page, x, y)` | Scroll to 1-based `page` and PDF point `(x, y)` (defaults `0, 0`). Errors if `page < 1` |
| `ag.view.next_page()` / `prev_page()` | Move one page forward / backward, clamped to the document |
| `ag.view.first_page()` / `last_page()` | Jump to the first / last page |
| `ag.view.zoom()` | Current zoom factor |
| `ag.view.set_zoom(factor)` | Set zoom; must satisfy `0 < factor <= 64` |
| `ag.view.zoom_in()` / `zoom_out()` | Multiply zoom by `1.15` / divide by `1.15` |
| `ag.view.fit_width()` / `fit_page()` | Switch to fit-width / fit-page mode |
| `ag.view.set_theme(theme)` | `"dark"`, `"light"`, or `"system"` |
| `ag.view.set_sidebar(tab)` | `"none"`, `"outline"`, `"thumbnails"`, `"bookmarks"`, or `"extensions"` |
| `ag.view.set_fullscreen(flag)` | Boolean; enter or leave fullscreen |
| `ag.view.search(query)` | Run a document search and show results |
| `ag.view.selection_text()` | Current selected text (also `ag.selection.text()`) |

View changes made from a command take effect immediately in the UI.

### Commands, configuration, clipboard

| Function | Description |
| --- | --- |
| `ag.commands.invoke(id, arg)` | Invoke any registered command by full id. `arg` may be a string or `{ value = "..." }`. Returns `true` on success. Nested calls are limited to depth 8 |
| `ag.commands.list()` | Array of `{ id, title, description, extension, keybinding }` for all active commands |
| `ag.config.get(key, default)` | Read a configuration value by dotted path; returns `default` (or `nil`) when missing |
| `ag.config.all()` | The full configuration table (empty table if none) |
| `ag.clipboard.set(text)` | Copy text to the system clipboard. Requires `"clipboard"` |
| `ag.open_uri(uri)` | Open `http`, `https`, or `mailto` URI. Requires `"open"` |

### UI

| Function | Description |
| --- | --- |
| `ag.ui.add_status_item{ id = "...", text = "..." or function(ctx) ... end }` | Add or replace a status bar item. Empty text hides the item; long text is ellipsized at 36 characters in the UI. Re-adding the same `id` replaces it |
| `ag.ui.add_panel{ id = "...", title = "...", render = function(ctx) return blocks end }` | Add or replace a side panel. `render` returns an array of [panel blocks](#panel-blocks) |
| `ag.ui.set_overlays(array)` | Replace this extension's [page overlays](#overlays) |
| `ag.ui.clear_overlays()` | Remove this extension's overlays |
| `ag.ui.refresh()` | Re-evaluate status items, open panel, and page overlays, and redraw |
| `ag.ui.notify(message, level)` | Same as `ag.notify` |

## Events

Subscribe with `ag.on(event, function(ctx) ... end)`. Multiple handlers per event are allowed. Handlers run synchronously on the UI thread; nested event emission from inside a handler is suppressed to prevent recursion.

| Event | When | Context fields |
| --- | --- | --- |
| `startup` | Window and extensions are ready | base context |
| `shutdown` | Window is closing, before Lua states are released | base context |
| `document_opened` | A document finishes opening and is displayed | `page` = 1, `page_count`, `zoom`, `path`, `title` |
| `page_changed` | The current page changes while scrolling or navigating | `page`, `page_count`, `zoom`, `path`, `title` |
| `selection_changed` | Text selection changes or is cleared | `page`, `page_count`, `zoom`, `path`, `title`, `text` (selected text; empty when cleared) |
| `theme_changed` | Theme is applied (user toggle or `ag.view.set_theme`) | `page`, `page_count`, `zoom`, `path`, `title`, `detail` = `"dark"` or `"light"` |
| `zoom_changed` | Zoom factor changes | `page`, `page_count`, `zoom`, `path`, `title` |
| `search_completed` | A search finishes | `page`, `page_count`, `zoom`, `path`, `title`, `text` = query, `detail` = hit count as a string |
| `command_invoked` | A command finished successfully | `page`, `page_count`, `zoom`, `path`, `title`, `detail` = full command id, `text` = argument |

`ctx.event` contains the event name. `ctx.page` is 1-based. `ctx.has_document`, `ctx.selection` are always present.

Example:

```lua
ag.on("document_opened", function(ctx)
  ag.log(string.format("Opened %s (%d pages)", ctx.title ~= "" and ctx.title or ctx.path, ctx.page_count))
end)

ag.on("selection_changed", function(ctx)
  if ctx.text ~= "" then
    ag.log("Selected " .. #ctx.text .. " bytes")
  end
end)
```

## UI building blocks

### Status bar items

```lua
ag.ui.add_status_item({
  id = "progress",
  text = function(ctx)
    if not ctx.has_document then return "" end
    return string.format("%d / %d", ctx.page, ctx.page_count)
  end,
})
```

Items are placed on the right side of the status bar in registration order, after the transient notification area. `text` may be a plain string or a function receiving the base context. Non-string return values are converted to strings (numbers, booleans); `nil` hides the item. Empty text hides the item.

### Panels

```lua
ag.ui.add_panel({
  id = "tools",
  title = "My Tools",
  render = function(ctx)
    return {
      { type = "heading", text = "My Tools" },
      { type = "text", text = "Current page: " .. tostring(ctx.page) },
      { type = "button", label = "Announce", command = "my-ext.announce", arg = "hello" },
      { type = "separator" },
      { type = "progress", value = ctx.page_count > 0 and ctx.page / ctx.page_count or 0, text = "Progress" },
      { type = "list", items = { "First note", "Second note" } },
    }
  end,
})
```

A panel is listed in the Extensions tab under its extension. Clicking it opens a right-hand panel; its `render` function runs every time the panel is shown or the UI refreshes.

#### Panel blocks

An array of up to 200 blocks. Unknown block types are ignored.

| `type` | Fields | Rendering |
| --- | --- | --- |
| `"heading"` | `text` | Bold section heading |
| `"text"` | `text` | Selectable wrapping paragraph (wrapped at 38 characters) |
| `"button"` | `label`, `command`, optional `arg` | Button that invokes the command with `arg`; disabled when no command is given |
| `"separator"` | — | Horizontal rule |
| `"progress"` | `value` (0–1), optional `text` | Progress bar; `text` overrides the percentage label |
| `"list"` | `items` (array of strings) | Bulleted list of up to 200 items |

`command` must be a full command id such as `"hello.greeting"`.

### Overlays

Overlays draw rectangles over page content, in PDF points, with a top-left origin. Coordinates are independent of zoom and scroll.

```lua
ag.ui.set_overlays({
  {
    page = ctx.page,        -- 1-based page number
    x = 42, y = 42,         -- top-left in PDF points
    w = 240, h = 34,        -- size in PDF points
    color = "#f59e0b",      -- "#rgb" or "#rrggbb"; default "#ffcc33"
    alpha = 0.28,           -- fill opacity 0–1
    fill = true,            -- fill rectangle (true) or stroke outline (false)
    label = "Marked",       -- optional text drawn inside the rectangle
  },
})
ag.ui.refresh()
```

- `page` is 1-based; entries with `page < 1`, `w <= 0`, or `h <= 0` are ignored.
- Up to 2,000 rectangles per call. `set_overlays` replaces the extension's previous set.
- Overlays are kept per extension and persist across document changes until replaced, cleared with `ag.ui.clear_overlays()`, or the extension is reloaded or disabled. The `reading-mode` extension clears its overlays on `document_opened`.
- `ag.ui.refresh()` is required for panels/status items if you change state that their functions read.

## Keybindings

Command keybindings use `+`-separated modifier and key tokens:

```lua
keybinding = "Ctrl+Alt+H"
keybinding = "Ctrl+Shift+P"
keybinding = "F8"
keybinding = "Ctrl+plus"   -- or "Ctrl++"
```

- Modifiers: `Ctrl`/`Control`, `Shift`, `Alt`/`Option`, `Super`/`Meta`/`Cmd`/`Win`.
- The key token is a single character (`A`–`Z`, digits, symbols) or a GDK key name (`F1`–`F12`, `space`, `Return`, `Escape`, `Page_Up`, `plus`, `minus`, ...).
- Matching requires the exact modifier set; `Ctrl+Alt+H` does not fire for `Ctrl+Alt+Shift+H`.
- Keybindings are checked before the viewer's built-in single-key shortcuts. While a text field is focused, only bindings that include `Ctrl`, `Alt`, or `Super` are considered.
- Invalid keybinding strings are ignored; the command remains available from the palette and panels.
- A keybinding that conflicts with a built-in shortcut or another extension is not detected; avoid reserved combinations listed in the README.

## Packaging and distribution

An extension is distributable as either a directory or a single `.lua` file. To share a directory extension, archive the directory; to install it, copy it into the user extension root or run:

```bash
./build/atomic-glance-cli install-extension path/to/my-extension
```

The CLI copies directories recursively and single files into `<user config dir>/extensions/`, replacing an existing item with the same name. Restart the application or press **Reload extensions**.

Guidelines:

- Keep `id` stable; enabled state and configuration are keyed by id.
- Bump `version` on releases and set `api_version = 1`.
- Request only the permissions you use; users can audit them in the manifest.
- Do not assume a document is open; check `ctx.has_document` or `ag.document.has_document()`.
- Guard against empty documents and large outlines.
- Test headlessly with `atomic-glance-cli extensions` and `atomic-glance-cli run-command <file> <id> [arg]` before shipping.
- User configuration belongs in `<config>/extensions/<id>/config.lua`, not in the extension directory.

## Debugging

- Logs from `ag.log` and `print` appear in the Extensions tab's log pane (last 200 lines, mirrored to stderr as `[log:<extension>:<level>] ...` by the CLI) and are prefixed with the extension id in the UI.
- Load errors mark the extension inactive and appear in the log and CLI listing.
- `atomic-glance-cli extensions [--root <dir>]` lists every discovered extension with its status, path, commands, and panels. Without `--root` it scans the same default roots as the application (the `extensions/` directory next to the CLI binary plus user extensions). Passing one or more `--root` options replaces those roots, which is useful for testing an extension before installing it.
- `atomic-glance-cli run-command <file|-> <id> [arg]` runs a command against a document (or `-` for no document) and prints notifications, logs, status items, and the result. It uses the same default roots as `extensions` unless `--root` is given.
- A Lua error in an event handler or status item is trapped and logged; it does not crash the application.

## Bundled reference extensions

| Extension | Format | Demonstrates |
| --- | --- | --- |
| `hello` | Directory (`extensions/hello/`) | `manifest.lua`, `require("util")` module, config values, commands, keybinding, status item, panel with all block types, overlays, notifications, event hooks, clipboard permission |
| `page-metrics` | Single file (`extensions/page-metrics.lua`) | Returned manifest table, outline traversal, panel, status item, zoom-aware formatting |
| `reading-mode` | Single file (`extensions/reading-mode.lua`) | Multi-step workflow commands, focus mode (`set_sidebar` + `set_fullscreen`), outline navigation, clipboard export, clearing overlays on `document_opened` |

Read their source alongside this document for complete working examples.
