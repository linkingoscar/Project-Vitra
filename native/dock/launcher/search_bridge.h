#pragma once
#include "../launcher.h"

namespace vitra::dock::launcher {

std::optional<Batch> rankApps(uint64_t catalog, uint64_t query, std::wstring_view text,
                              std::wstring_view locale, std::span<const Candidate> apps);
enum class AnswerKind { Calculation, Conversion };
struct Answer {
    AnswerKind kind;
    std::wstring text;
};
std::optional<Answer> answer(std::wstring_view text);

} // namespace vitra::dock::launcher
