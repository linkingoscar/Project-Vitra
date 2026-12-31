// SPDX-License-Identifier: AGPL-3.0-only
// Adapted for Project Vitra from Lumedesktop 1883ecf9, Copyright (C) 2026 Lume 作者
// (platform/windows/widget_ui/windows_theme.h), Atrium Desktop 8fda9ca3, MIT,
// Copyright (c) 2026 wynter-yaxley and Atrium Desktop contributors
// (native/core/ui/popup_theme.cpp), and Seelen UI 63c14f89, eythaann and
// contributors (libs/core/src/system_state/ui_colors.ts). See NOTICES.md.
#pragma once

#include <windows.h>
#include <cstdint>

namespace vitra::theme {

// Lume's read-only Explorer preference. Keep the prior light appearance
// when there is no explicit preference or the key cannot be read.
inline bool systemDark()
{
    DWORD light = 1, bytes = sizeof(light);
    return RegGetValueW(HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &bytes) == ERROR_SUCCESS && !light;
}

// Port of Seelen Color.calcLuminance's standard path, using Win32 byte order.
constexpr double luminance(COLORREF c)
{
    return .2126 * GetRValue(c) + .7152 * GetGValue(c) + .0722 * GetBValue(c);
}

// BlendThemeColor on a fixed 0..255 wash. Callers supply byte weights.
constexpr COLORREF mix(COLORREF a, COLORREF b, BYTE amount)
{
    const auto channel = [amount](int from, int to) {
        return (from * (255 - amount) + to * amount + 127) / 255;
    };
    return RGB(channel(GetRValue(a), GetRValue(b)), channel(GetGValue(a), GetGValue(b)),
               channel(GetBValue(a), GetBValue(b)));
}

struct Colors {
    COLORREF panel, card, text, secondary, muted, track, outline, divider;
    COLORREF accent, selection, press, destructive;
    bool dim, contrast;
};

// Atrium Theme::For resolves every ink and wash together. Seelen's runtime
// tokens become one typed palette shared by GDI, GDI+ and the solid Dock.
constexpr Colors forPanel(COLORREF panel)
{
    const bool dim = luminance(panel) < 128;
    const COLORREF wash = dim ? RGB(255, 255, 255) : RGB(0, 0, 0);
    const COLORREF ink = dim ? RGB(238, 245, 255) : RGB(25, 41, 75);
    const COLORREF accent = dim ? RGB(155, 212, 255) : RGB(39, 73, 176);
    return {
        panel, mix(panel, RGB(255, 255, 255), dim ? 19 : 232), ink,
        mix(panel, ink, 195), mix(panel, ink, 137), mix(panel, ink, dim ? 56 : 21),
        mix(panel, accent, 74), mix(panel, wash, dim ? 40 : 25),
        accent, mix(panel, accent, dim ? 48 : 23), mix(panel, accent, dim ? 64 : 39),
        dim ? RGB(255, 169, 180) : RGB(156, 36, 54), dim, false
    };
}

constexpr Colors resolve(uint32_t mode, bool darkSystem)
{
    const bool night = mode == 1 || (mode == 2 && darkSystem);
    return forPanel(night ? RGB(20, 28, 50) : RGB(234, 242, 255));
}

// Each host owns one UI thread. Registry and accessibility queries run on
// preference changes, never inside animation, icon or capture callbacks.
inline thread_local Colors current = resolve(0, false);
inline thread_local uint32_t requested{};

inline void select(uint32_t mode)
{
    requested = mode;
    HIGHCONTRASTW contrast{sizeof(contrast)};
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
        (contrast.dwFlags & HCF_HIGHCONTRASTON)) {
        const auto face = GetSysColor(COLOR_WINDOW), ink = GetSysColor(COLOR_WINDOWTEXT);
        const auto selected = GetSysColor(COLOR_HIGHLIGHT);
        current = {face, face, ink, ink, GetSysColor(COLOR_GRAYTEXT), ink, ink, ink,
                   ink, selected, selected, ink, luminance(face) < 128, true};
    } else {
        current = resolve(mode, mode == 2 && systemDark());
    }
}

inline const Colors& colors() { return current; }
inline bool dark() { return current.dim; }
inline uint32_t mode() { return requested; }
inline uint32_t glassTint(uint32_t rgb) { return dark() ? 0x10192fu : rgb; }
} // namespace vitra::theme
