#pragma once

#include "vitra_glass.h"
#include <windows.h>

namespace vitra {

// Both pages share a single transaction. The owner reads value() and
// styleValue() synchronously in changed (1 preview, 2 apply, 3 discard).
class MaterialEditor {
public:
    static constexpr UINT changed = WM_APP + 51;
    static constexpr wchar_t className[] = L"VitraMaterialEditor";
    enum {
        Transparency = 2100, Blur, Refraction, Highlight, Dispersion, Radius,
        Apply = IDOK, Cancel = IDCANCEL, Undo = 2110, Reset = 2111, Compare = 2112,
        MaterialPage = 2200, DockPage,
        IconSize = 2210, Spacing, Margin, Intensity,
        AlignCenter = 2220, AlignLeft, AlignRight,
        Always = 2230, AutoHide, Avoid,
        ThemeLight = 2240, ThemeDark, ThemeSystem,
        EdgeBottom = 2250, EdgeTop, EdgeLeft, EdgeRight,
        Cycle = 2260, Titles, Thumbnails
    };

    MaterialEditor() = default;
    ~MaterialEditor() { close(); }
    MaterialEditor(const MaterialEditor&) = delete;
    MaterialEditor& operator=(const MaterialEditor&) = delete;

    bool open(HWND owner, const VgCmd& current, const VgCmd& defaults, const VgDockStyle* dock, bool live,
              bool preferDock = false);
    void close();
    bool visible() const;
    HWND handle() const { return window; }
    bool excluded() const;
    bool route(MSG& msg);
    VgCmd value() const { return comparing ? original : draft; }
    VgDockStyle styleValue() const { return comparing ? savedStyle : draftStyle; }
    void finish(bool success);
    void refreshTheme();
    void setStatus(const wchar_t* message);

private:
    HWND window{}, panel{};
    HWND hovered{};
    HFONT body{}, heading{}, title{}, captionFont{};
    HDC background{};
    HBITMAP canvas{};
    HGDIOBJ prior{};
    ULONG_PTR graphics{};
    float scale{1.f};
    VgCmd original{}, draft{}, preset{};
    VgDockStyle savedStyle{}, draftStyle{};
    bool hasDock{}, live{}, dockPage{}, canvasDark{}, canvasContrast{};
    bool comparing{}, saving{}, confirming{};

    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK controlProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    bool createControls();
    void layout(UINT dpi, const RECT* suggested = nullptr);
    void visit(bool showDock);
    void releaseCanvas();
    void makeCanvas();
    void paintControl(HWND control, HDC dc) const;
    void paint(HDC dc, bool print) const;
    void editSlider(int id, bool reset);
    bool dirty() const;
    void refresh();
    void preview(bool compare = false);
    void command(int id);
};

} // namespace vitra
