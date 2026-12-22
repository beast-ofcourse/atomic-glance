local function probe()
  local results = {}
  local names = { "io", "debug", "package", "dofile", "loadfile", "load" }
  for _, name in ipairs(names) do
    table.insert(results, name .. "=" .. type(_G[name]))
  end
  table.insert(results, "os.execute=" .. type(os.execute))
  table.insert(results, "os.time=" .. type(os.time))
  table.insert(results, "string=" .. type(string.format))
  table.insert(results, "utf8=" .. type(utf8.len))
  table.insert(results, "require=" .. type(require))
  return table.concat(results, ",")
end

local helper = require("helper")

ag.register_command({
  id = "check",
  title = "Check sandbox",
  run = function()
    ag.notify("sandbox:" .. probe() .. ",helper=" .. helper.value)
  end,
})

ag.register_command({
  id = "loop",
  title = "Infinite loop",
  run = function()
    while true do end
  end,
})

ag.register_command({
  id = "memory",
  title = "Memory bomb",
  run = function()
    local chunks = {}
    local index = 1
    while true do
      chunks[index] = string.rep("x", 4096)
      index = index + 1
    end
  end,
})

ag.register_command({
  id = "escape",
  title = "Escape sandbox",
  run = function()
    require("..evil")
  end,
})

ag.register_command({
  id = "clipboard",
  title = "Denied clipboard",
  run = function()
    ag.clipboard.set("should not work")
  end,
})

ag.register_command({
  id = "throw",
  title = "Throw error",
  run = function()
    error("boom")
  end,
})

ag.register_command({
  id = "args",
  title = "Echo args",
  run = function(ctx)
    ag.notify("arg=" .. tostring(ctx.arg) .. ",value=" .. tostring(ctx.args.value) .. ",page=" .. tostring(ctx.page))
  end,
})

ag.register_command({
  id = "overlay",
  title = "Set overlay",
  run = function(ctx)
    ag.ui.set_overlays({
      { page = math.max(1, ctx.page), x = 10, y = 10, w = 80, h = 24, color = "#ff0000", alpha = 0.5 },
    })
    ag.ui.refresh()
  end,
})

ag.register_command({
  id = "nested",
  title = "Nested invoke",
  run = function()
    ag.commands.invoke("sandbox-test.args", "from-nested")
  end,
})

ag.ui.add_status_item({ id = "static", text = "static-status" })

ag.ui.add_status_item({
  id = "dynamic",
  text = function(ctx)
    return "page=" .. tostring(ctx.page)
  end,
})

ag.ui.add_panel({
  id = "panel",
  title = "Sandbox Panel",
  render = function()
    return {
      { type = "heading", text = "H" },
      { type = "text", text = "T" },
      { type = "button", label = "Run", command = "sandbox-test.check" },
      { type = "list", items = { "a", "b" } },
      { type = "separator" },
      { type = "progress", value = 0.5, text = "half" },
    }
  end,
})
