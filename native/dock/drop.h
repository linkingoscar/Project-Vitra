#pragma once

#include <windows.h>
#include <ole2.h>
#include "shell/drop_target.h"
#include <memory>
#include <optional>

namespace vitra::dock {

// The OLE callback only queues a local path. The owner asks for confirmation
// after returning to its normal message loop. No pointers in posted messages.
class PinDrop {
public:
    static constexpr UINT ready = WM_APP + 40;
    PinDrop() = default;
    PinDrop(const PinDrop&) = delete;
    PinDrop& operator=(const PinDrop&) = delete;
    ~PinDrop();
    bool start(HWND owner, HWND overlay);
    void stop();
    void cancel();
    std::optional<std::wstring> take();
    atrium::drop_target::Callbacks callbacks() const;

private:
    struct Inbox;
    std::shared_ptr<Inbox> inbox;
    std::unique_ptr<atrium::drop_target::DropTarget> target, art;
    bool ole{};
};

} // namespace vitra::dock

namespace atrium::drop_target {
// Same COM implementation for the registered receiver and isolated tests.
winrt::com_ptr<IDropTarget> makeTarget(Callbacks callbacks);
}
