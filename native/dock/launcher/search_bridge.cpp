#include "search_bridge.h"
#include "vitra_search.h"

#include <atomic>

static_assert(sizeof(VgSearchText) == 16 && sizeof(VgSearchHit) == 8 && sizeof(VgAnswer) == 260);

namespace {
std::atomic<VgRankApps> rankPolicy{};
std::atomic<VgAnswerQuery> answerPolicy{};

VgSearchText view(std::wstring_view s, uint32_t local = 0)
{
    return {reinterpret_cast<const uint16_t*>(s.data()), uint32_t(s.size()), local};
}
}

extern "C" void __cdecl vg_register_search(VgRankApps rank, VgAnswerQuery response)
{
    rankPolicy.store(rank);
    answerPolicy.store(response);
}

namespace vitra::dock::launcher {

std::optional<Batch> rankApps(uint64_t catalog, uint64_t query, std::wstring_view text,
                              std::wstring_view locale, std::span<const Candidate> apps)
{
    const auto rank = rankPolicy.load();
    if (!rank || text.empty() || text.size() > 128 || locale.size() > 85 ||
        apps.empty() || apps.size() > 4096) return {};
    std::vector<VgSearchText> labels;
    labels.reserve(apps.size());
    for (const auto& app : apps) {
        if (app.label.size() > 256) return {};
        labels.push_back(view(app.label, uint32_t(app.local)));
    }
    std::vector<VgSearchHit> hits(apps.size());
    const auto n = rank(catalog, query, view(text), view(locale), labels.data(), uint32_t(labels.size()), hits.data());
    if (n > hits.size()) return {};
    Batch batch{catalog, query, {}};
    batch.hits.reserve(n);
    // matches() validates the whole order against the same NLS snapshot.
    for (size_t i = 0; i < n; ++i) {
        const auto& hit = hits[i];
        if (hit.index >= apps.size() || hit.reason > uint32_t(Reason::Transposed)) return {};
        batch.hits.push_back({hit.index, static_cast<Reason>(hit.reason)});
    }
    return batch;
}

std::optional<Answer> answer(std::wstring_view text)
{
    const auto evaluate = answerPolicy.load();
    if (!evaluate || text.empty() || text.size() > 128) return {};
    VgAnswer result{};
    const auto kind = evaluate(view(text), &result);
    if ((kind != 1 && kind != 2) || !result.length || result.length > ARRAYSIZE(result.text)) return {};
    std::wstring value(result.text, result.text + result.length);
    if (value.find(L'\0') != std::wstring::npos) return {};
    return Answer{kind == 1 ? AnswerKind::Calculation : AnswerKind::Conversion, std::move(value)};
}

} // namespace vitra::dock::launcher
