#include "windows_args.h"

namespace sci {
std::wstring quoteWindowsArg(std::wstring_view arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\"") == arg.npos)
        return std::wstring(arg);

    std::wstring result = L"\"";
    size_t backslashes = 0;
    for (wchar_t ch : arg) {
        if (ch == L'\\') {
            ++backslashes;
            continue;
        }
        // The CRT consumes pairs of backslashes before both literal and closing quotes.
        result.append(ch == L'"' ? 2 * backslashes + 1 : backslashes, L'\\');
        result += ch;
        backslashes = 0;
    }
    result.append(2 * backslashes, L'\\');
    result += L'"';
    return result;
}
} // namespace sci
