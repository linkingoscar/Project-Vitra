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

    using Entry = typename decltype(Batch::entries)::value_type;
    const Entry* entry(size_t index) const { return index < originals.size() ? &originals[index] : nullptr; }

    bool folder(size_t index) const
    {
        const auto item = entry(index);
        return item && item->kind == decltype(item->kind)::Folder;
    }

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
            items.size() != originals.size()) return reject(Result::Invalid);
        if constexpr (requires { batch.rootIdentity; })
            if (snapshot && snapshot->rootIdentity != batch.rootIdentity) return reject(Result::Invalid);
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
            if constexpr (requires { entry.request; })
                if (entry.request != request) return reject(Result::Invalid);
            items.push_back({entry.name, entry.path});
            originals.push_back(std::move(entry));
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
    // S5 binds each file to its original request and file ID. A later
    // selection can refer to an earlier batch, even after reranking.
    std::vector<Entry> originals;
    size_t next{};
};
} // namespace vitra::dock::launcher
