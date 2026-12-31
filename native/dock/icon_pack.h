#pragma once

#include "icons.h"

namespace vitra::dock {

// Local loose PNG pack. A match can affect pixels only, never app identity.
class IconPack {
public:
    bool load(std::wstring folder);
    void decorate(IconSource& source, const std::wstring& label, const Launch* pin = nullptr) const;
    const std::wstring& directory() const { return root; }
    size_t size() const { return byToken.size(); }

private:
    std::wstring root;
    std::map<std::wstring, std::wstring> byToken;
    uint64_t revision{};
};

atrium::IconImage loadDecoratedIcon(const IconSource& source, int pixels);

} // namespace vitra::dock
