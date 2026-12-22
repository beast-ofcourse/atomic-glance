local util = require("util")

local greeting = ag.config.get("greeting", "Hello from Lua!")
local accent = ag.config.get("overlay.color", "#f59e0b")
local overlay_alpha = ag.config.get("overlay.alpha", 0.28)

local function current_page()
  return ag.view.current_page()
end

local function page_count()
  return ag.document.page_count()
end

ag.register_command({
  id = "greeting",
  title = "Show greeting",
  description = "Notify with the configured greeting and the current page",
  keybinding = "Ctrl+Alt+H",
  run = function(ctx)
    local message = greeting
    if ctx.has_document then
      message = string.format("%s — %s", greeting, util.describe_page(ctx.page, ctx.page_count))
    end
    ag.notify(message, "info")
  end,
})

ag.register_command({
  id = "mark-page",
  title = "Mark this page",
  description = "Draw an overlay on the current page",
  run = function(ctx)
    if not ctx.has_document then
      ag.notify("Open a document first", "warning")
      return
    end
    local page = ctx.page
    ag.ui.set_overlays({
      {
        page = page,
        x = 42,
        y = 42,
        w = 240,
        h = 34,
        color = accent,
        alpha = overlay_alpha,
        label = "Marked by Hello & Tools",
      },
    })
    ag.ui.refresh()
    ag.notify("Marked page " .. page, "info")
  end,
})

ag.register_command({
  id = "clear-marks",
  title = "Clear page marks",
  description = "Remove overlays drawn by this extension",
  run = function()
    ag.ui.clear_overlays()
    ag.notify("Marks cleared", "info")
  end,
})

ag.register_command({
  id = "copy-page-info",
  title = "Copy page info",
  description = "Copy the current page label to the clipboard",
  run = function(ctx)
    if not ctx.has_document then
      ag.notify("Open a document first", "warning")
      return
    end
    local title = ag.document.title()
    if title == "" then
      title = ag.document.path()
    end
    local text = string.format("%s — %s (%s)", title, util.describe_page(ctx.page, ctx.page_count),
      util.percent(ctx.zoom))
    ag.clipboard.set(text)
    ag.notify("Copied page info to clipboard", "info")
  end,
})

ag.register_command({
  id = "go-to-middle",
  title = "Go to the middle page",
  description = "Workflow: jump to the midpoint of the document",
  run = function(ctx)
    if not ctx.has_document then
      return
    end
    local middle = math.max(1, math.ceil(ctx.page_count / 2))
    ag.view.go_to_page(middle)
  end,
})

ag.ui.add_status_item({
  id = "status",
  text = function(ctx)
    if not ctx.has_document then
      return "Hello ready"
    end
    return string.format("Hello · %s", util.describe_page(ctx.page, ctx.page_count))
  end,
})

ag.ui.add_panel({
  id = "tools",
  title = "Hello Tools",
  render = function(ctx)
    local blocks = {
      { type = "heading", text = "Hello & Tools" },
      { type = "text", text = greeting },
      {
        type = "text",
        text = ctx.has_document
          and ("Document: " .. (ag.document.title() ~= "" and ag.document.title() or ag.document.path()))
          or "No document is open.",
      },
      { type = "button", label = "Show greeting", command = "hello.greeting" },
      { type = "button", label = "Mark this page", command = "hello.mark-page" },
      { type = "button", label = "Clear marks", command = "hello.clear-marks" },
      { type = "button", label = "Go to middle page", command = "hello.go-to-middle" },
      { type = "separator" },
      { type = "heading", text = "Configuration" },
      {
        type = "text",
        text = string.format("greeting = %q\noverlay.color = %s\noverlay.alpha = %.2f", greeting, accent,
          overlay_alpha),
      },
      {
        type = "list",
        items = {
          "Ctrl+Alt+H runs hello.greeting",
          "ag.config.get reads config.lua from your user config directory",
          "ag.ui.set_overlays draws in PDF points on a 1-based page",
        },
      },
    }
    if ctx.has_document then
      table.insert(blocks, { type = "progress", value = ctx.page / ctx.page_count, text = "Reading progress" })
    end
    return blocks
  end,
})

ag.on("document_opened", function(ctx)
  ag.log(string.format("Opened %s (%d pages)", ctx.title ~= "" and ctx.title or ctx.path, ctx.page_count))
end)

ag.on("page_changed", function(ctx)
  ag.log("info", string.format("Page changed to %d/%d", ctx.page, ctx.page_count))
end)

ag.on("theme_changed", function(ctx)
  ag.log("info", "Theme is now " .. tostring(ctx.detail))
end)

ag.log("Hello & Tools loaded")
