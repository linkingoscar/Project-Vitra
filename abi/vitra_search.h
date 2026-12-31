#pragma once
#include <stdint.h>

/* Private synchronous launcher callbacks. Inputs are borrowed UTF-16 without
   a terminator. Only candidate labels carry NLS evidence (miss, exact,
   prefix, contains). No source, arguments or paths belong to this ABI. */
typedef struct VgSearchText {
    const uint16_t* data;
    uint32_t length;
    uint32_t local;
} VgSearchText;

typedef struct VgSearchHit {
    uint32_t index;
    uint32_t reason; /* exact, prefix, word, initials, alias, contains, subsequence, transposed */
} VgSearchHit;

typedef struct VgAnswer {
    uint32_t length;
    uint16_t text[128];
} VgAnswer;

/* hits has count writable slots. Return the number used or UINT32_MAX to
   reject the entire batch. An answer is display-only (0 none, 1 sum, 2 unit). */
typedef uint32_t (__cdecl *VgRankApps)(uint64_t catalog, uint64_t query, VgSearchText text,
                                      VgSearchText locale, const VgSearchText* labels,
                                      uint32_t count, VgSearchHit* hits);
typedef uint32_t (__cdecl *VgAnswerQuery)(VgSearchText text, VgAnswer* answer);

#ifdef __cplusplus
extern "C" {
#endif
void __cdecl vg_register_search(VgRankApps rank, VgAnswerQuery answer);
#ifdef __cplusplus
}
#endif
