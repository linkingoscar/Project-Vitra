#pragma once

#include "atrium/taskbar_visibility.h"
#include <cstdint>
#include <memory>

namespace vitra::e15 {

// The UI coordinator serializes requests. Create one object for each verified
// Shell generation, never reuse it after stop(). Popup completion can run on
// another thread, so its release must not call the UI or change any HWND.
class ShellVisibility final {
    using State = atrium::TaskbarVisibility;
    std::shared_ptr<State> state = std::make_shared<State>();
    const std::uint64_t generation;
public:
    explicit ShellVisibility(std::uint64_t current) : generation(current) {}
    ShellVisibility(const ShellVisibility&) = delete;
    ShellVisibility& operator=(const ShellVisibility&) = delete;
    ~ShellVisibility() { stop(); }

    class Reveal {
        friend class ShellVisibility;
        std::shared_ptr<State> held;
        explicit Reveal(const std::shared_ptr<State>& s) : held(s) { ++held->reveals; }
    public:
        Reveal() = default;
        Reveal(Reveal&&) noexcept = default;
        ~Reveal() { if (held) --held->reveals; }
        explicit operator bool() const { return bool(held); }
    };

    // Only arm after preflight, guard handshake and a verified journal.
    // This gate never establishes authorization or proves a write succeeded.
    bool arm(std::uint64_t current)
    {
        if (!current || current != generation || state->stopping) return false;
        state->hidden = true;
        return true;
    }

    [[nodiscard]] Reveal reveal(std::uint64_t current) const
    {
        if (!current || current != generation || !state->hidden || state->stopping) return {};
        return Reveal(state);
    }

    unsigned outstanding() const { return state->reveals; }
    bool shouldHide(std::uint64_t current) const
    {
        return current == generation && state->ShouldHide();
    }

    void stop()
    {
        state->stopping = true;
        state->hidden = false;
    }
};

} // namespace vitra::e15
