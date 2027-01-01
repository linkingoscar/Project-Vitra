#pragma once

#include "../../shortcut_fixture.h"
#include "shell_tools/repair.h"

namespace dock_fixture {

// Caller owns a new directory under its sandbox and supplies its own inert
// target (dock.repair may use the existing sentinel). Never redirect Windows
// known folders. Feed roots() to the test enumerator only.
struct PrivatePrograms {
    enum class Change { ReturnOriginal, AddSecond, ChangeArguments };
    struct Expectation {
        Change change;
        vitra::dock::repair::Status status;
        size_t count;
    };
    // All three invalidate the pending confirmation. Even the last Review
    // must be shown again because the exact approved arguments changed.
    static constexpr Expectation rechecks[]{
        {Change::ReturnOriginal, vitra::dock::repair::Status::Intact, 0},
        {Change::AddSecond, vitra::dock::repair::Status::Ambiguous, 2},
        {Change::ChangeArguments, vitra::dock::repair::Status::Review, 1},
    };

    const std::filesystem::path original, candidate, second, target;

    PrivatePrograms(const std::filesystem::path& tree, const std::filesystem::path& program)
        : original(tree / L"工作.lnk"), candidate(tree / L"User" / original.filename()),
          second(tree / L"Common" / original.filename()), target(program)
    {
        namespace fs = std::filesystem;
        if (!fs::create_directory(tree) || !fs::create_directory(candidate.parent_path()) ||
            !fs::create_directory(second.parent_path())) throw std::runtime_error("private Programs tree");
        shortcut(original, target.parent_path(), target.native(), L"--profile=Work");
    }

    static vitra::dock::detail::ProgramRoots roots(const std::filesystem::path& tree)
    {
        return {{(tree / L"User").native(), (tree / L"Common").native()}};
    }
    vitra::dock::detail::ProgramRoots roots() const { return roots(original.parent_path()); }

    // Resolve and save the pin before moving it. The first check must give
    // Complete / Review with a single CachedShortcut and only source changed.
    void moveOriginal() const { std::filesystem::rename(original, candidate); }

    void changeBeforeConfirmation(Change change, const std::wstring& changedArgs = L"--profile=work") const
    {
        if (change == Change::ChangeArguments)
            shortcut(candidate, target.parent_path(), target.native(), changedArgs);
        else if (!std::filesystem::copy_file(candidate, change == Change::ReturnOriginal ? original : second))
            throw std::runtime_error("copy private candidate");
    }
};

} // namespace dock_fixture
