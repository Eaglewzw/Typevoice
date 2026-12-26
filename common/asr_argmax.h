#pragma once
#include <xmmintrin.h>

namespace typevoice {
// Greedy decoding needs the first strictly highest score. Most blocks
// cannot change the winner. SSE on x64 rejects 16 scores at a time, with
// the original ordered comparisons for potential winners and the tail.
inline int best_token(const float* scores, int count) {
    int best = 0;
    int i = 0;
    auto threshold = _mm_set1_ps(scores[0]);
    for (; i <= count - 16; i += 16) {
        const float* p = scores + i;
        auto a = _mm_cmpgt_ps(_mm_loadu_ps(p), threshold);
        auto b = _mm_cmpgt_ps(_mm_loadu_ps(p + 4), threshold);
        auto c = _mm_cmpgt_ps(_mm_loadu_ps(p + 8), threshold);
        auto d = _mm_cmpgt_ps(_mm_loadu_ps(p + 12), threshold);
        if (!_mm_movemask_ps(_mm_or_ps(_mm_or_ps(a, b), _mm_or_ps(c, d)))) continue;
        for (int j = i; j < i + 16; ++j)
            if (scores[j] > scores[best]) best = j;
        threshold = _mm_set1_ps(scores[best]);
    }
    for (; i < count; ++i)
        if (scores[i] > scores[best]) best = i;
    return best;
}
}
