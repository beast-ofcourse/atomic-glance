local M = {}

function M.describe_page(page, count)
  if not page or page < 1 then
    return "No document open"
  end
  return string.format("Page %d of %d", page, count or page)
end

function M.percent(value)
  return string.format("%d%%", math.floor(value * 100 + 0.5))
end

return M
