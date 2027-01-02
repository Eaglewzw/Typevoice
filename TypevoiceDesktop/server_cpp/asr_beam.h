#pragma once

#include "asr_argmax.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>
#include <vector>

namespace typevoice {
inline constexpr int default_beam_size = 3;
inline constexpr int max_beam_size = 4;

inline int parse_beam_size(std::string_view s) {
    if (s.empty()) return 0;
    int value = 0;
    auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), value);
    return ec == std::errc{} && end == s.data() + s.size() && value >= 1 && value <= max_beam_size
        ? value : 0;
}

namespace beam_detail {
using Tokens = std::vector<int32_t>;

struct Path {
    Tokens tokens;
    double logp = 0;
    double rank() const {
        // The common, committed prefix is excluded. Count the EOS decision.
        return logp / std::pow(static_cast<double>(tokens.size()), 0.65);
    }
};

// Use the whole vocabulary for log-softmax. Normalizing only the shortlisted
// tokens would overrate branches whose mass is scattered over many tokens.
inline bool expand(const Path& parent, std::span<const float> logits, int width,
                   std::vector<Path>& next) {
    if (logits.empty() || width < 1 || width > max_beam_size) return false;
    const int best = best_token(logits.data(), static_cast<int>(logits.size()));
    const float peak = logits[best];
    if (!std::isfinite(peak)) return false;
    constexpr float margin = 1.8f;
    // Reuse the SIMD argmax for the common case: neither side of the
    // winner has a close runner-up, so no top-k or log-softmax is needed.
    auto close = [peak](std::span<const float> range) {
        return !range.empty() && range[best_token(range.data(), static_cast<int>(range.size()))] >= peak - margin;
    };
    if (parent.tokens.empty() &&
        (width == 1 || (!close(logits.first(best)) && !close(logits.subspan(best + 1))))) {
        next.push_back({{best}, 0});
        return true;
    }
    int ids[max_beam_size] = {best};
    int n = 1;
    float cutoff = peak - margin;
    for (int i = 0; i < static_cast<int>(logits.size()); ++i) {
        const float x = logits[i];
        if (x < cutoff || i == best || !std::isfinite(x)) continue;
        int j = n;
        while (j > 1 && x > logits[ids[j - 1]]) --j;
        if (j >= width) continue;
        for (int k = std::min(n, width - 1); k > j; --k) ids[k] = ids[k - 1];
        ids[j] = i;
        if (n < width) ++n;
        if (n == width) cutoff = logits[ids[n - 1]];
    }
    double sum = 0;
    for (float x : logits) sum += std::exp(x - peak);
    if (!std::isfinite(sum)) return false;
    const double logsum = std::log(sum);
    for (int i = 0; i < n; ++i) {
        next.push_back(parent);
        next.back().tokens.push_back(ids[i]);
        next.back().logp += (logits[ids[i]] - peak) - logsum;
    }
    return true;
}
} // namespace beam_detail

// Adaptive, bounded beam search. forward writes only [offset,offset+tokens.size())
// in one shared KV cache and returns logits for the last input token. Each
// branch replays at most three speculative tokens, never the audio prefix.
// Commit the winner by overwriting the scratch tail before the next window.
template<class Forward, class Progress>
bool decode_beam(std::vector<float>& logits, int prefix, int limit, int eos, int width,
                 std::vector<int32_t>& output, Forward&& forward, Progress&& progress) {
    using namespace beam_detail;
    output.clear();
    if (width < 1 || width > max_beam_size || limit < 1 || prefix < 0 ||
        limit > std::numeric_limits<int>::max() - prefix) return false;
    std::vector<Path> paths, next;
    constexpr int window = 4;
    while (static_cast<int>(output.size()) < limit) {
        const int offset = prefix + static_cast<int>(output.size());
        const int remaining = limit - static_cast<int>(output.size());
        paths.clear();
        if (!expand({}, logits, width, paths)) return false;
        for (int depth = 1; paths.size() > 1 && depth < std::min(remaining, window); ++depth) {
            next.clear();
            for (const auto& path : paths) {
                if (path.tokens.back() == eos) {
                    next.push_back(path);
                    continue;
                }
                if (!forward(path.tokens, offset, logits) ||
                    !expand(path, logits, width, next)) return false;
            }
            std::stable_sort(next.begin(), next.end(), [](const Path& a, const Path& b) {
                return a.rank() > b.rank();
            });
            if (static_cast<int>(next.size()) > width) next.resize(width);
            paths.swap(next);
        }
        const auto& chosen = paths.front().tokens;
        bool done = chosen.back() == eos;
        output.insert(output.end(), chosen.begin(), chosen.end() - (done ? 1 : 0));
        progress(static_cast<int>(output.size()) + done, limit);
        if (done || static_cast<int>(output.size()) == limit) return true;
        if (!forward(chosen, offset, logits)) return false;
    }
    return true;
}
} // namespace typevoice
