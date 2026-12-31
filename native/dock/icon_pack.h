#pragma once

#include "icons.h"

namespace vitra::dock {

// Local loose PNG pack. A match can affect pixels only, never app identity.
class IconPack {
public:
    class Preview {
    public:
        const atrium::IconImage& image() const { return rendered; }
        const std::wstring& source() const { return key; }
        const std::wstring& path() const { return file; }

    private:
        friend class IconPack;
        std::wstring key, file;
        atrium::IconImage rendered;
        std::vector<BYTE> bytes;
        uint64_t version{};
    };

    // Use a worker-owned copy for preview and apply. The caller supplies an
    // approved exact source (or builtin:1..8), never a transient app number.
    std::optional<Preview> preview(const std::wstring& source, const std::wstring& png, int pixels) const;
    bool apply(const std::wstring& source, const Preview& draft);
    bool restore(const std::wstring& source);
    bool undo();
    void forget(const std::wstring& source);
    void invalidate();
    uint64_t version() const { return revision; }
    const auto& overrides() const { return bySource; }

    bool load(std::wstring folder);
    void decorate(IconSource& source, const std::wstring& label, const Launch* pin = nullptr) const;
    const std::wstring& directory() const { return root; }
    size_t size() const { return byToken.size(); }

private:
    struct Edit {
        std::wstring source, previous;
    };
    std::optional<Edit> last;
    std::map<std::wstring, std::wstring> bySource;
    std::wstring root;
    std::map<std::wstring, std::wstring> byToken;
    uint64_t revision{};
};

atrium::IconImage loadDecoratedIcon(const IconSource& source, int pixels);

} // namespace vitra::dock
