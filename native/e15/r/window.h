#pragma once
#include "editor.h"

namespace vitra::e15::r {

// One modeless window on the host UI thread. Create hidden, arrange capture
// exclusion / solid fallback, then ShowWindow. Forward the message pump to
// translate before DispatchMessage. No global hooks, shell changes or timers.
class EditorWindow {
public:
    struct Hooks {
        std::function<uint64_t()> allocate;
        // nullopt clears the preview. An engaged empty span previews removing all.
        std::function<void(Context, std::optional<Items>)> preview;
        std::function<void()> stopCapture;
    };
    enum Control : int {
        List = 100, Clock, Calendar, Copy, Visibility, Lock, Material,
        Transfer, Reset, Remove, Undo, Apply, Cancel, Status
    };
    EditorWindow(Editor& session, Hooks callbacks) : editor(session), hooks(std::move(callbacks)) {}
    EditorWindow(const EditorWindow&) = delete;
    EditorWindow& operator=(const EditorWindow&) = delete;
    ~EditorWindow();
    HWND create(HWND owner);
    bool translate(MSG& msg);
    void invalidate(); // host protection / topology event, no focus restoration
    RECT tile(uint64_t id) const; // client pixels used by paint and hit testing

private:
    Editor& editor;
    Hooks hooks;
    HWND window{}, priorFocus{};
    HFONT font{};
    uint64_t selected{};
    bool refreshing{};
    RECT canvas{};
    POINT origin{};
    double zoom{1.};
    static LRESULT CALLBACK dispatch(HWND, UINT, WPARAM, LPARAM);
    LRESULT message(UINT, WPARAM, LPARAM);
    int dip(int value) const;
    void setFont();
    void layout();
    void refresh(PCWSTR notice = nullptr, bool publish = true);
    void paint(HDC dc) const;
    RECT project(RECT pixels) const;
    POINT physical(POINT point) const;
    void press(POINT point);
    bool key(WPARAM vk);
    void action(int control);
    void close(bool restoreFocus);
};

} // namespace vitra::e15::r
