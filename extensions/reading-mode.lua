-- Single-file workflow extension. The file name is the extension id.
local function flatten(items, depth, out)
  for _, item in ipairs(items) do
    table.insert(out, { title = item.title, page = item.page, depth = depth })
    flatten(item.children or {}, depth + 1, out)
  end
  return out
end

ag.register_command({
  id = "toggle-focus",
  title = "Start focus mode",
  description = "Hide the sidebar and enter fullscreen for distraction-free reading",
  keybinding = "Ctrl+Alt+F",
  run = function()
    ag.view.set_sidebar("none")
    ag.view.set_fullscreen(true)
    ag.notify("Focus mode: press F11 to leave fullscreen", "info")
  end,
})

ag.register_command({
  id = "next-section",
  title = "Jump to next section",
  description = "Navigate to the next top-level outline entry after the current page",
  keybinding = "Ctrl+Alt+N",
  run = function(ctx)
    if not ctx.has_document then
      return
    end
    local sections = {}
    for _, entry in ipairs(ag.document.outline()) do
      if entry.page and entry.page > ctx.page then
        table.insert(sections, entry)
      end
    end
    if #sections == 0 then
      ag.notify("No later section in the outline", "info")
      return
    end
    ag.view.go_to_page(sections[1].page, sections[1].x or 0, sections[1].y or 0)
  end,
})

ag.register_command({
  id = "copy-outline",
  title = "Copy outline as text",
  description = "Copy the full outline tree to the clipboard",
  run = function()
    local entries = flatten(ag.document.outline(), 0, {})
    if #entries == 0 then
      ag.notify("This document has no outline", "warning")
      return
    end
    local lines = {}
    for _, entry in ipairs(entries) do
      table.insert(lines, string.rep("  ", entry.depth) .. entry.title ..
        (entry.page and (" (page " .. entry.page .. ")") or ""))
    end
    ag.clipboard.set(table.concat(lines, "\n"))
    ag.notify(string.format("Copied %d outline entries", #entries), "info")
  end,
})

ag.on("document_opened", function()
  ag.ui.clear_overlays()
end)

return {
  name = "Reading Mode",
  version = "1.0.0",
  description = "Focus mode, outline navigation, and outline export workflows.",
  author = "Atomic Glance",
  api_version = 1,
  default_enabled = true,
  permissions = { "clipboard" },
}
