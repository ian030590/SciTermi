#include "system_font.h"
#include <array>
#include <span>
#include <cstring>
#include <cstdlib>
#include <charconv>
#include <climits>
#include <cstdio>
#include <string>
#include <string_view>
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include <imgui/imstb_truetype.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <CoreText/CoreText.h>
#include <glob.h>
#endif
#endif

namespace sci {
SystemFont mapFont(const std::filesystem::path &path) {
    SystemFont result;
#ifdef _WIN32
    HANDLE fd = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (fd == INVALID_HANDLE_VALUE)
        return {};
    LARGE_INTEGER len{};
    HANDLE mapping = nullptr;
    if (GetFileSizeEx(fd, &len) && len.QuadPart >= 12 && len.QuadPart <= INT_MAX)
        mapping = CreateFileMappingW(fd, nullptr, PAGE_READONLY, 0, 0, nullptr);
    CloseHandle(fd);
    if (!mapping)
        return {};
    void *data = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    CloseHandle(mapping);
    if (!data)
        return {};
    result.data = {data, [](void *p) { UnmapViewOfFile(p); }};
    result.size = static_cast<int>(len.QuadPart);
#else
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return {};
    struct stat st{};
    void *data = MAP_FAILED;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size >= 12 && st.st_size <= INT_MAX)
        data = mmap(nullptr, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (data == MAP_FAILED)
        return {};
    result.data = {data, [size = st.st_size](void *p) { munmap(p, size); }};
    result.size = static_cast<int>(st.st_size);
#endif
    result.path = path;
    return result;
}

namespace {
// Only these fixed language tags are passed to fontconfig.
std::string_view cjkLanguage(std::string locale) {
    if (auto end = locale.find_first_of(".@"); end != locale.npos)
        locale.resize(end);
    for (auto &ch : locale) {
        if (ch == '_')
            ch = '-';
        else if (ch >= 'A' && ch <= 'Z')
            ch += 'a' - 'A';
    }
    auto language = locale.substr(0, locale.find('-'));
    if (language == "ja" || language == "ko")
        return language == "ja" ? "ja" : "ko";
    if (language != "zh")
        return {};
    if (locale.find("-hans") != locale.npos)
        return "zh-cn";
    if (locale.find("-hk") != locale.npos || locale.find("-mo") != locale.npos)
        return "zh-hk";
    if (locale.find("-hant") != locale.npos || locale.find("-tw") != locale.npos)
        return "zh-tw";
    return "zh-cn";
}

std::string postScriptName(const stbtt_fontinfo &face) {
    int length = 0;
    if (auto name = stbtt_GetFontNameString(&face, &length, 1, 0, 0, 6))
        return {name, size_t(length)};
    auto name = stbtt_GetFontNameString(&face, &length, 3, 1, 0x409, 6);
    if (!name)
        name = stbtt_GetFontNameString(&face, &length, 0, 3, 0, 6);
    std::string result;
    if (name)
        for (int i = 1; i < length; i += 2)
            result += name[i]; // PostScript names are ASCII, encoded here as UTF-16BE.
    return result;
}

struct Candidates {
    std::vector<SystemFont> fonts;
    bool han = false, kana = false, hangul = false;

    bool add(const std::filesystem::path &path, int index, char32_t required,
             std::string_view wanted = {}, std::span<const unsigned char> nameTable = {}) {
        auto file = mapFont(path);
        if (!file.data)
            return false;
        auto bytes = static_cast<const unsigned char *>(file.data.get());
        int count = stbtt_GetNumberOfFonts(bytes);
        for (int i = 0; i < count; ++i) {
            if (wanted.empty() && i != index)
                continue;
            int offset = stbtt_GetFontOffsetForIndex(bytes, i);
            stbtt_fontinfo face{};
            if (offset < 0 || offset >= file.size || !stbtt_InitFont(&face, bytes, offset))
                continue;
            auto ps = postScriptName(face);
            if (!wanted.empty() && ps != wanted) {
                auto name = stbtt__find_table(face.data, offset, "name");
                if (nameTable.empty() || !name || name > unsigned(file.size) || nameTable.size() > file.size - name ||
                    std::memcmp(bytes + name, nameTable.data(), nameTable.size()) != 0)
                    continue;
            }
            if (!stbtt_FindGlyphIndex(&face, required))
                continue;
            for (const auto &existing : fonts)
                if (existing.path == path && existing.index == i)
                    return false;
            han |= stbtt_FindGlyphIndex(&face, U'中') && stbtt_FindGlyphIndex(&face, U'測');
            kana |= stbtt_FindGlyphIndex(&face, U'あ') != 0;
            hangul |= stbtt_FindGlyphIndex(&face, U'한') != 0;
            file.index = i;
            file.faceName = wanted.empty() ? ps : std::string(wanted);
            fonts.push_back(std::move(file));
            return true;
        }
        return false;
    }

#ifdef __APPLE__
    bool namedFace(CFStringRef name, char32_t required) {
        CTFontRef font = CTFontCreateWithName(name, 16, nullptr);
        if (!font)
            return false;
        auto actual = CTFontCopyPostScriptName(font);
        auto names = CTFontCopyTable(font, kCTFontTableName, kCTFontTableOptionNoOptions);
        auto descriptor = CTFontCopyFontDescriptor(font);
        auto url = static_cast<CFURLRef>(CTFontDescriptorCopyAttribute(descriptor, kCTFontURLAttribute));
        UInt8 path[PATH_MAX];
        char ps[128]{};
        bool known = CFStringGetCString(name, ps, sizeof(ps), kCFStringEncodingASCII);
        bool found = known && actual && CFEqual(name, actual) && names && url &&
                     CFURLGetFileSystemRepresentation(url, true, path, sizeof(path)) &&
                     add(reinterpret_cast<const char *>(path), 0, required, ps,
                         {CFDataGetBytePtr(names), size_t(CFDataGetLength(names))});
        if (url)
            CFRelease(url);
        CFRelease(descriptor);
        if (names)
            CFRelease(names);
        if (actual)
            CFRelease(actual);
        CFRelease(font);
        if (!found && std::string_view(ps).starts_with("PingFang")) {
            // The system UI collection may expose only Apple's private outline format.
            // An installed desktop asset contains the same named faces with CFF outlines.
            found = add("/System/Library/Fonts/PingFang.ttc", 0, required, ps);
            if (!found) {
                glob_t assets{};
                if (glob("/System/Library/AssetsV2/com_apple_MobileAsset_Font*/*.asset/AssetData/PingFang.ttc",
                         0, nullptr, &assets) == 0)
                    for (size_t i = 0; !found && i < assets.gl_pathc; ++i)
                        found = add(assets.gl_pathv[i], 0, required, ps);
                globfree(&assets);
            }
        }
        return found;
    }
#elif !defined(_WIN32)
    bool fontconfig(std::string_view language, char32_t required) {
        std::string command = "fc-match -f '%{file}:%{index}' 'monospace:lang=";
        command += language;
        command += "' 2>/dev/null";
        auto pipe = popen(command.c_str(), "r");
        if (!pipe)
            return false;
        std::string match;
        char buf[512];
        while (fgets(buf, sizeof(buf), pipe))
            match += buf;
        if (pclose(pipe) != 0)
            return false;
        auto sep = match.rfind(':');
        int index = 0;
        if (sep == match.npos ||
            std::from_chars(match.data() + sep + 1, match.data() + match.size(), index).ec != std::errc{})
            return false;
        return add(match.substr(0, sep), index & 0xffff, required);
    }
#endif
};
} // namespace

std::string preferredFontLocale() {
#ifdef __APPLE__
    auto languages = CFLocaleCopyPreferredLanguages();
    std::string first;
    if (languages) {
        for (CFIndex i = 0; i < CFArrayGetCount(languages); ++i) {
            auto value = static_cast<CFStringRef>(CFArrayGetValueAtIndex(languages, i));
            char tag[128];
            if (!CFStringGetCString(value, tag, sizeof(tag), kCFStringEncodingUTF8))
                continue;
            if (first.empty())
                first = tag;
            if (!cjkLanguage(tag).empty()) {
                first = tag;
                break;
            }
        }
        CFRelease(languages);
    }
    if (!first.empty())
        return first;
#elif defined(_WIN32)
    wchar_t tag[LOCALE_NAME_MAX_LENGTH];
    if (int count = GetUserDefaultLocaleName(tag, LOCALE_NAME_MAX_LENGTH); count > 1) {
        std::string result;
        for (int i = 0; i < count - 1; ++i)
            result += static_cast<char>(tag[i]);
        return result;
    }
#else
    for (auto key : {"LC_ALL", "LC_CTYPE", "LANG"})
        if (auto tag = std::getenv(key); tag && *tag)
            return tag;
#endif
    return "und";
}

std::vector<SystemFont> findCjkFonts(std::string_view locale) {
    Candidates c;
    auto lang = cjkLanguage(std::string(locale));
    if (lang.empty())
        lang = "zh-tw";
#ifdef __APPLE__
    if (lang == "ja")
        c.namedFace(CFSTR("HiraginoSans-W3"), U'あ');
    else if (lang == "ko")
        c.namedFace(CFSTR("AppleSDGothicNeo-Regular"), U'한');
    if (!c.han) {
        auto tc = CFSTR("PingFangTC-Regular"), hk = CFSTR("PingFangHK-Regular"), sc = CFSTR("PingFangSC-Regular");
        auto heiti = CFSTR("STHeitiTC-Light"), gb = CFSTR("HiraginoSansGB-W3");
        std::array order{tc, hk, heiti, sc, gb};
        if (lang == "zh-hk")
            order = {hk, tc, heiti, sc, gb};
        else if (lang == "zh-cn")
            order = {sc, gb, tc, hk, heiti};
        for (auto ps : order)
            if (c.namedFace(ps, U'中'))
                break;
        auto tcFile = "/System/Library/Fonts/STHeiti Medium.ttc";
        auto scFile = "/System/Library/Fonts/Hiragino Sans GB.ttc";
        if (!c.han && !c.add(lang == "zh-cn" ? scFile : tcFile, 0, U'中'))
            c.add(lang == "zh-cn" ? tcFile : scFile, 0, U'中');
    }
    if (!c.kana)
        c.namedFace(CFSTR("HiraginoSans-W3"), U'あ');
    if (!c.hangul && !c.namedFace(CFSTR("AppleSDGothicNeo-Regular"), U'한'))
        c.add("/System/Library/Fonts/AppleSDGothicNeo.ttc", 0, U'한');
#elif defined(_WIN32)
    if (auto root = _wgetenv(L"WINDIR")) {
        auto dir = std::filesystem::path(root) / L"Fonts";
        auto japanese = [&] { return c.add(dir / L"meiryo.ttc", 0, U'あ') || c.add(dir / L"YuGothM.ttc", 0, U'あ'); };
        if (lang == "ja")
            japanese();
        else if (lang == "ko")
            c.add(dir / L"malgun.ttf", 0, U'한');
        if (!c.han) {
            auto first = lang == "zh-cn" ? L"msyh.ttc" : L"msjh.ttc";
            auto second = lang == "zh-cn" ? L"msjh.ttc" : L"msyh.ttc";
            for (auto name : {first, second, L"simsun.ttc", L"malgun.ttf", L"meiryo.ttc"})
                if (c.add(dir / name, 0, U'中'))
                    break;
        }
        if (!c.kana)
            japanese();
        if (!c.hangul)
            c.add(dir / L"malgun.ttf", 0, U'한');
    }
#else
    auto required = lang == "ja" ? U'あ' : lang == "ko" ? U'한' : U'中';
    if (!c.fontconfig(lang, required)) {
        // Noto regional collections use the order JP, KR, SC, TC, HK.
        int index = lang == "ja" ? 0 : lang == "ko" ? 1 : lang == "zh-cn" ? 2 : lang == "zh-hk" ? 4 : 3;
        for (auto path : {"/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
                          "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
                          "/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc",
                          "/usr/share/fonts/noto/NotoSansCJK-Regular.ttc"})
            if (c.add(path, index, required) || c.add(path, 0, required))
                break;
    }
    if (!c.han && lang != "zh-tw")
        c.fontconfig("zh-tw", U'中');
    if (!c.kana)
        c.fontconfig("ja", U'あ');
    if (!c.hangul)
        c.fontconfig("ko", U'한');
#endif
    return std::move(c.fonts);
}
} // namespace sci
