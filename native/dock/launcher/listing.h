#pragma once

#include "app_index.h"

namespace vitra::dock::launcher {

// The panel owns the displayed strings. Batch is stack::Batch in production
// and a value-only substitute in tests. Never retain a view into the worker.
template<class Batch>
class Listing {
public:
    enum class Result { Stale, Invalid, Failed, More, Complete, Limited };
    static constexpr size_t limit = 8192;
    uint64_t request{};
    std::optional<Batch> snapshot;

    void begin(uint64_t id, std::wstring root, std::wstring directory, std::vector<AppEntry>& items)
    {
        *this = {};
        request = id;
        selected = std::move(root);
        expected = std::move(directory);
        items.clear();
    }

    bool folder(size_t index) const { return index < kinds.size() && kinds[index]; }

    Result accept(Batch batch, size_t batchSize, std::vector<AppEntry>& items)
    {
        if (!request || batch.request != request) return Result::Stale;
        const auto reject = [&](Result status) {
            begin(0, {}, {}, items);
            return status;
        };
        if (batch.error != decltype(batch.error)::None) return reject(Result::Failed);
        if (batch.root != selected || batch.directory != expected || batch.number != next ||
            (snapshot && snapshot->identity != batch.identity) || batch.entries.size() > batchSize ||
            (batch.more && batch.entries.size() != batchSize) || batchSize == 0 ||
            items.size() != kinds.size()) return reject(Result::Invalid);
        const bool limited = batch.entries.size() > limit - items.size() ||
            (batch.entries.size() == limit - items.size() && batch.more);
        for (auto& entry : batch.entries) {
            using Kind = decltype(entry.kind);
            if (items.size() == limit) break;
            if ((entry.kind != Kind::Folder && entry.kind != Kind::File) ||
                entry.name.empty() || entry.name == L"." || entry.name == L".." ||
                entry.name.find_first_of(L"\\/:") != std::wstring::npos ||
                entry.name.find(L'\0') != std::wstring::npos ||
                entry.path != expected + L"\\" + entry.name) return reject(Result::Invalid);
            kinds.push_back(entry.kind == Kind::Folder);
            items.push_back({std::move(entry.name), std::move(entry.path)});
        }
        batch.entries.clear();
        snapshot = std::move(batch);
        ++next;
        if (snapshot->more && !limited) return Result::More;
        request = 0;
        return limited ? Result::Limited : Result::Complete;
    }

private:
    std::wstring selected, expected;
    std::vector<bool> kinds;
    size_t next{};
};
} // namespace vitra::dock::launcher
