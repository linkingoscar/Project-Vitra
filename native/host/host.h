#pragma once

#include "vitra_glass.h"
#include "dock_visibility.h"
#include <windows.h>
#include <winrt/base.h>

#include <array>
#include <condition_variable>
#include <memory>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

// The controller owns the opaque handle. All HWND and GPU work stays on native
// threads. The controller receives owned copies of snapshots and user-approved pins.
struct VgHost {
    struct Dock {
        DockVisibility visibility;
        std::optional<VgDockStyle> savedStyle;
        VgDockInventory inventory{sizeof(VgDockInventory), VG_DOCK_VERSION};
        std::optional<VgDockScene> scene;
        std::array<uint32_t, 16> edits{};
        std::map<uint64_t, VgDockPin> bindings;
        struct Repair {
            VgDockPin expected{}, proposed{};
            bool delivered{}, undo{};
            ~Repair() {
                SecureZeroMemory(&expected, sizeof(expected));
                SecureZeroMemory(&proposed, sizeof(proposed));
            }
        };
        std::unique_ptr<Repair> repair;
        bool archivedRepair{}, bindingChanged{};
        VgDockPin archived{};
        ~Dock() { SecureZeroMemory(&archived, sizeof(archived)); }
        size_t pending{};
        bool changed{}, rollback{}, activityPending{};
    };
    std::unique_ptr<Dock> dock;
    void visibilityChanged();
    bool activity(uint32_t flags);
    void inventory(const VgDockInventory& next);
    int readDock(VgDockInventory& out);
    int setDock(const VgDockScene& scene);
    std::optional<VgDockScene> takeScene();
    bool edit(uint32_t reason);
    bool propose(const VgDockPin& pin);
    bool repair(const VgDockPin& expected, const VgDockPin& candidate);
    int readRepair(uint64_t app, bool undo, VgDockPin& out);
    int finishRepair(uint64_t app, bool commit);
    bool takeBindingChange();
    int readPin(uint64_t app, VgDockPin& out);
    int forgetPin(uint64_t app);
    int archivePin(uint64_t app);
    int restorePin(uint64_t app, VgDockPin& out);
    static constexpr UINT dispatch = WM_APP + 13;
    void start();
    void attach(HWND input);
    void publish(uint64_t epoch, uint32_t state, uint32_t blockers, uint32_t reason = 0, HRESULT hr = S_OK);
    void intent(uint32_t reason);
    int defaults(const VgCmd& clear, const VgCmd& frost);
    std::optional<VgCmd> defaults(uint32_t preset);
    bool editMaterial(uint32_t reason, const VgCmd& values, const VgDockStyle* style = nullptr);
    int readMaterial(uint64_t ticket, VgCmd& values, VgDockStyle* style = nullptr);
    int saveStyle(const VgDockStyle& style);
    std::optional<VgDockStyle> takeStyle();
    int finishMaterial(uint64_t ticket, bool success);
    std::optional<bool> takeMaterialResult();
    void complete(uint64_t seq, uint32_t kind, uint32_t reason = 0, HRESULT hr = S_OK);
    std::optional<VgCmd> next(std::optional<VgDockStyle>* style = nullptr);
    bool closing();
    std::shared_ptr<winrt::handle> arm(uint64_t seq);

    int submit(const VgCmd& cmd, const VgDockStyle* style = nullptr);
    int poll(uint32_t timeout, VgEvent& out);
    int stop(uint32_t timeout);
    bool stopped() const { return !ui.joinable(); }

private:
    void finish(int code);
    void receipt(uint64_t seq, uint32_t kind, uint32_t reason, HRESULT hr);
    void rejectPending();
    void wake();
    HWND window{};
    std::mutex mutex;
    std::condition_variable changed;
    std::thread ui;
    bool stopping{}, dirty{}, dispatched{};
    uint64_t lastSeq{};
    VgEvent snapshot{sizeof(VgEvent), VG_STATE};
    std::optional<VgCmd> control, preview;
    std::optional<VgDockStyle> controlStyle, previewStyle;
    std::optional<VgEvent> action;
    std::array<VgCmd, 2> presets{};
    struct Edit { uint64_t ticket; uint32_t reason; VgCmd values; VgDockStyle style; };
    std::optional<Edit> editing, delivered;
    std::optional<bool> editResult;
    uint64_t nextEdit{}, finalEdit{};
    std::weak_ptr<winrt::handle> cancellation;
    // One terminal slot per accepted control, plus priority and shutdown capacity.
    std::array<VgEvent, 32> replies{};
    size_t head{}, count{};
};

namespace vitra {
int runDesktop(VgHost& host);
}
