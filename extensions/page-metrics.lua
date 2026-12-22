-- Single-file extension: the file name (without .lua) is the extension id.
local function count_outline(items)
  local total = 0
  for _, item in ipairs(items) do
    total = total + 1 + count_outline(item.children or {})
  end
  return total
end

ag.register_command({
  id = "report",
  title = "Report document metrics",
  description = "Notify page count, outline entries, zoom, and current page",
  keybinding = "Ctrl+Alt+M",
  run = function(ctx)
    if not ctx.has_document then
      ag.notify("Page Metrics: no document open", "warning")
      return
    end
    local entries = count_outline(ag.document.outline())
    ag.notify(string.format("Page %d/%d · %d outline entries · zoom %d%%", ctx.page, ctx.page_count, entries,
      math.floor(ctx.zoom * 100 + 0.5)), "info")
  end,
})

ag.ui.add_status_item({
  id = "zoom",
  text = function(ctx)
    if not ctx.has_document then
      return ""
    end
    return string.format("Zoom %d%%", math.floor(ctx.zoom * 100 + 0.5))
  end,
})

ag.ui.add_panel({
  id = "metrics",
  title = "Page Metrics",
  render = function(ctx)
    local outline = ag.document.outline()
    local items = {}
    for index, entry in ipairs(outline) do
      if index > 8 then
        table.insert(items, "…")
        break
      end
      table.insert(items, string.format("%s (page %s)", entry.title, tostring(entry.page or "?")))
    end
    return {
      { type = "heading", text = "Page Metrics" },
      { type = "text", text = string.format("Pages: %d\nCurrent page: %d\nZoom: %d%%\nTop-level outline entries: %d",
        ctx.page_count, ctx.page, math.floor(ctx.zoom * 100 + 0.5), #outline) },
      { type = "button", label = "Report metrics", command = "page-metrics.report" },
      { type = "separator" },
      { type = "list", items = items },
    }
  end,
})

return {
  name = "Page Metrics",
  version = "1.0.0",
  description = "Single-file extension that reports document metrics in a panel and the status bar.",
  author = "Atomic Glance",
  api_version = 1,
  default_enabled = true,
}
