#pragma once
#include <string>
#include <string_view>

namespace sci {
std::wstring quoteWindowsArg(std::wstring_view arg);
}
