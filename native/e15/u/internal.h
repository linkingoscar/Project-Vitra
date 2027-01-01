#pragma once

#include "experience.h"
#include <algorithm>

namespace vitra::e15::u {

enum class Page { Menu, Center, Widgets, Screens, Integration, Devices, Welcome,
                  ResetScreens, ResetItems, Review };
enum class Item {
    Menu = 100, Calendar, Center, Tray, Network, Sound, Power, Devices, Widgets,
    Editor, Settings, Stop, Present, Exit, ToggleBar, Screens, Screen, Clock, Month,
    Toggle, Remove, Integration, Immersive, Fusion, Coexist, Show, Return, Restore,
    Mute, Quieter, Louder, Note, Title, Back, Prev, Next, Status, Welcome, Reset,
    ResetItem, Confirm, Undo
};

struct Key {
    Item item{};
    Id id{};
    bool operator==(const Key&) const = default;
};
struct Row {
    Key key;
    std::wstring text;
    bool enabled{true};
    bool label() const
    {
        return key.item == Item::Note || key.item == Item::Title || key.item == Item::Status;
    }
};
struct Control {
    Row row;
    RECT box{};
    HWND window{};
};
struct Visit {
    Page page;
    Key origin;
    int offset{};
};

struct Experience::Impl {
    HWND owner{}, bar{}, panel{}, returnTo{}, barReturn{};
    Routes routes;
    Snapshot state;
    std::optional<Command> pending, reveal;
    struct Review {
        Context context;
        Placement before, after;
    };
    std::optional<Review> review;
    bool validReview() const;
    void preview(Id id);
    bool forTray{};
    std::vector<Visit> pages;
    std::vector<Control> strip, buttons;
    std::wstring message;
    Id selected{};
    HFONT font{}, heading{};
    unsigned dpi{};
    int capacity{}, count{};
    bool rendering{};

    ~Impl();
    bool create(HWND parent);
    void update(Snapshot next);
    bool available() const;
    const Display* display() const;
    const Placement* top() const;
    void release();
    bool visible() const;
    void rows(std::wstring& title, std::vector<Row>& list) const;
    void activate(Key key);
    void submit(Action action, Id target = 0, std::optional<bool> visible = {}, bool tray = false);
    bool reply(Command cmd, Result result);
    void feedback(Result result);
    void push(Page page, Key origin);
    void back();
    void close(bool restore);
    void turn(int delta);
    bool focus(HWND parent, Key key = {});
    bool keyDown(HWND child, WPARAM key, LPARAM flags);
    int px(int dip) const { return MulDiv(dip, int(dpi), 96); }
    void renderBar();
    void renderPanel(Key focusKey = {}, bool activate = false);
    bool sync(HWND parent, std::vector<Control>& current, std::vector<Control> next);
    void draw(const DRAWITEMSTRUCT& item) const;
    static LRESULT CALLBACK procedure(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK childProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
};

} // namespace vitra::e15::u
