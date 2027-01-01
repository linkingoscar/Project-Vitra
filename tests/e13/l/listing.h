#pragma once

#include "launcher/listing.h"
#include <stdexcept>

namespace listing_fixture {
enum class Kind { Folder, File };
enum class Error { None, Offline };
struct Entry {
    Kind kind;
    std::wstring name, path;
    uint64_t request{17};
};
struct Batch {
    std::wstring root, directory;
    uint64_t request;
    size_t number;
    std::vector<Entry> entries;
    bool more;
    Error error{};
    unsigned identity{4};
    unsigned rootIdentity{5};
};

inline void run()
{
    using View = vitra::dock::launcher::Listing<Batch>;
    using Result = View::Result;
    const auto check = [](bool ok) {
        if (!ok) throw std::runtime_error("stack batch isolation, continuity or identity");
    };
    View view;
    std::vector<vitra::dock::AppEntry> entries;
    const std::wstring root = L"C:\\chosen", dir = root + L"\\子目录";
    const auto make = [&](size_t page) {
        Batch batch{root, dir, 17, page, {}, page != 15};
        for (size_t i = page * 64; i < (page + 1) * 64 && i < 1000; ++i) {
            auto name = L"项目" + std::to_wstring(i + 1);
            batch.entries.push_back({i % 2 ? Kind::File : Kind::Folder, name, dir + L"\\" + name});
        }
        return batch;
    };
    view.begin(17, root, dir, entries);
    for (size_t i = 0; i < 16; ++i)
        check(view.accept(make(i), 64, entries) == (i == 15 ? Result::Complete : Result::More));
    check(entries.size() == 1000 && entries[512].label == L"项目513" &&
          entries[999].label == L"项目1000" && view.folder(512) && !view.folder(999));
    check(view.accept(make(15), 64, entries) == Result::Stale && entries.size() == 1000);
    view.begin(18, root, root, entries);
    check(view.accept(make(2), 64, entries) == Result::Stale && entries.empty());
    check(view.accept({root, root, 18, 0, {}, false}, 64, entries) == Result::Complete);
    for (int i = 0; i < 8; ++i) {
        view.begin(17, root, dir, entries);
        check(view.accept(make(0), 64, entries) == Result::More);
        auto bad = make(1);
        if (i == 0) ++bad.number;
        if (i == 1) ++bad.identity;
        if (i == 2) bad.root = dir;
        if (i == 3) bad.entries.back().path = root;
        if (i == 4) bad.entries.clear();
        if (i == 5) bad.error = Error::Offline;
        if (i == 6) ++bad.rootIdentity;
        if (i == 7) ++bad.entries.front().request;
        check(view.accept(std::move(bad), 64, entries) == (i == 5 ? Result::Failed : Result::Invalid));
        check(!view.snapshot && entries.empty() && !view.request && !view.entry(0));
    }
    view.begin(0, {}, {}, entries);
    check(view.accept(make(0), 64, entries) == Result::Stale && !view.snapshot);

    view.begin(17, root, dir, entries);
    for (size_t i = 0; i < View::limit / 64; ++i) {
        auto batch = make(0);
        batch.number = i;
        const bool last = i + 1 == View::limit / 64;
        check(view.accept(std::move(batch), 64, entries) == (last ? Result::Limited : Result::More));
    }
    check(entries.size() == View::limit && !view.request);
}
} // namespace listing_fixture
