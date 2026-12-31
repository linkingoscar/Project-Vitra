#pragma once

#include "vitra_glass.h"
#include <windows.h>

namespace vitra {

// Modeless, owned by the panel on the same UI thread. The owner reads value()
// synchronously in changed (1 preview, 2 apply, 3 discard).
class MaterialEditor {
public:
    static constexpr UINT changed = WM_APP + 51;
    static constexpr wchar_t className[] = L"VitraMaterialEditor";
    enum {
        Transparency = 2100, Blur, Refraction, Highlight, Dispersion, Radius,
        Apply = IDOK, Cancel = IDCANCEL, Undo = 2110, Reset = 2111, Compare = 2112
    };

    MaterialEditor() = default;
    ~MaterialEditor() { close(); }
    MaterialEditor(const MaterialEditor&) = delete;
    MaterialEditor& operator=(const MaterialEditor&) = delete;

    bool open(HWND owner, const VgCmd& current, const VgCmd& defaults);
    void close();
    bool visible() const;
    bool excluded() const;
    bool route(MSG& msg);
    VgCmd value() const { return comparing ? original : draft; }
    void finish(bool success);

private:
    HWND window{}, panel{};
    HFONT body{}, heading{};
    VgCmd original{}, draft{}, preset{};
    bool comparing{}, saving{}, confirming{};

    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
    bool createControls();
    void layout(UINT dpi, const RECT* suggested = nullptr);
    bool dirty() const;
    void refresh();
    void preview(bool compare = false);
    void command(int id);
};

} // namespace vitra
