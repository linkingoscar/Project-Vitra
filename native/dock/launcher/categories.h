#pragma once

#include "app_index.h"
#include <string_view>

#if __has_include("atrium/launchpad_category_rules.h")
#include "atrium/launchpad_category_rules.h"
#endif

namespace vitra::dock::launcher {
using Classifier = std::wstring_view (*)(const AppEntry&);

#if __has_include("atrium/launchpad_category_rules.h")
// Atrium Desktop 8fda9ca, native/core/shell/launchpad_categories.cpp,
// ClassifyLaunchpadPreset / MatchAumidToken (MIT, third-party/atrium-dock/LICENSE).
// Use only fields already in AppEntry. A .lnk path is not an executable stem.
inline std::wstring_view category(const AppEntry& app)
{
    using namespace atrium::launchpad_rules;
    const auto title = [](std::wstring_view preset) -> std::wstring_view {
        if (preset == L"dev") return L"开发";
        if (preset == L"office") return L"办公";
        if (preset == L"web") return L"浏览器";
        if (preset == L"media") return L"影音";
        if (preset == L"system") return L"系统工具";
        if (preset == L"social") return L"社交";
        return {};
    };
    auto source = app.source;
    for (auto& ch : source)
        if (ch >= L'A' && ch <= L'Z') ch = wchar_t(ch + (L'a' - L'A'));
    std::wstring_view id(source);
    constexpr std::wstring_view prefix = L"shell:appsfolder\\";
    if (id.starts_with(prefix)) {
        id.remove_prefix(prefix.size());
        const auto separator = [](wchar_t c) {
            return std::wstring_view(L"._!\\/- ").find(c) != std::wstring_view::npos;
        };
        for (const auto& table : kAumidTables) {
            for (const auto word : table.rules) {
                if (word.empty()) continue;
                for (auto p = id.find(word); p != id.npos; p = id.find(word, p + 1)) {
                    const auto end = p + word.size();
                    if ((p == 0 || separator(id[p - 1])) &&
                        (end == id.size() || separator(word.back()) || separator(id[end]) ||
                         (id[end] >= L'0' && id[end] <= L'9'))) return title(table.preset);
                }
            }
        }
    } else if (id.ends_with(L".exe")) {
        id.remove_prefix(id.find_last_of(L"\\/") + 1);
        id.remove_suffix(4);
        for (const auto& table : kStemTables)
            for (const auto stem : table.rules)
                if (id == stem) return title(table.preset);
    }
    // Conservative exact display names for links without a known target.
    if (app.label == L"微信开发者工具" || app.label == L"Visual Studio Code") return L"开发";
    if (app.label == L"微信读书") return L"办公";
    if (app.label == L"微信输入法") return L"系统工具";
    if (app.label == L"微信" || app.label == L"WeChat") return L"社交";
    return {};
}
inline constexpr Classifier classify = category;
#else
inline constexpr Classifier classify = nullptr;
#endif
} // namespace vitra::dock::launcher
