#pragma once

#include <windows.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace vitra::dock::stack {

enum class Kind { Folder, File };
enum class Error { None, Invalid, Missing, Denied, Disconnected, Changed, Read };

struct DirectoryId {
    DWORD volume{}, high{}, low{};
    bool operator==(const DirectoryId&) const = default;
};

struct Entry {
    Kind kind;
    std::wstring name, path;
    // A failed metadata probe leaves a searchable name, never a verified selection.
    DirectoryId identity{};
    uint64_t request{};
    DWORD code{};
};

struct Batch {
    std::wstring root, directory;
    uint64_t request{};
    size_t number{};
    std::vector<Entry> entries;
    bool more{};
    Error error{};
    DWORD code{};
    DirectoryId identity{};
    DirectoryId rootIdentity{};
};

// One worker per owner, one pending request and one ready batch. Keep the
// reader across panel closes. cancel() invalidates both without waiting for I/O.
class Reader {
public:
    static constexpr size_t batchSize = 64;
    // An optional volume monitor can veto publication after the file ID check.
    using VolumeCheck = DWORD (*)(const Batch&);
    explicit Reader(VolumeCheck volumeCheck = nullptr);
    ~Reader();
    // root is an explicitly selected local directory. relative is a sequence
    // of child names joined with backslashes, never an absolute second root.
    uint64_t open(std::wstring root, std::wstring relative = {});
    void cancel();
    std::optional<Batch> take(uint64_t request);

private:
    struct Request {
        uint64_t id;
        std::wstring root, relative;
    };
    std::atomic<uint64_t> generation{};
    std::mutex lock;
    std::condition_variable wake;
    bool stopping{};
    std::optional<Request> pending;
    std::optional<Batch> ready;
    const VolumeCheck volumeCheck;
    std::thread worker;

    void invalidate();
    void run();
    void read(const Request& request);
    bool publish(Batch& batch);
};

// Re-check on a worker before consuming a selection. A matching directory
// alone is not permission to execute anything or follow a reparse point.
bool currentDirectory(const Batch& batch);
// Retain the original Entry and a batch header from the same Reader request.
// The owner must still discard replies after query, directory or selection changes.
Error validateFile(const Batch& batch, const Entry& entry);
Error directoryError(DWORD code);

} // namespace vitra::dock::stack
