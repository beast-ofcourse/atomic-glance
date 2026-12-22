#pragma once

#include <string>
#include <string_view>

namespace ag {

std::string utf8_from_u32(std::u32string_view text);
std::u32string u32_from_utf8(std::string_view text);

}  // namespace ag
