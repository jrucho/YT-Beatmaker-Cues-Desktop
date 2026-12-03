#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <random>
#include <stdexcept>
#include <vector>

namespace beatmaker {

// Stream decoded PCM so long songs don't need a full additional audio buffer.
// The short RMS/slope envelopes find attacks; only the nearby raw samples
// determine the actual cue time. A thumbnail waveform can't locate a zero.
class TransientCues {
public:
    TransientCues(double sampleRate, std::int64_t frames) : rate(sampleRate), length(frames) {
        if (!std::isfinite(rate) || rate < 1000 || rate > 384000 || length < 2)
            throw std::invalid_argument("Invalid waveform for cue analysis");
        hop = std::max(4, (int)std::lround(rate * .005));
        lookBack = (int)std::lround(rate * .012);
        size_t ringSize = 1;
        while (ringSize < (size_t)(lookBack + hop + 2)) ringSize *= 2;
        ring.resize(ringSize);
        ringMask = ringSize - 1;
        // Keep the best attack in each slice, distributed across the whole song.
        slice = std::max<std::int64_t>(std::lround(rate * .075), (length - 1) / 4096 + 1);
        candidates.resize((size_t)((length - 1) / slice + 1));
    }

    void push(const float* left, const float* right, int count) {
        stereo = right != nullptr;
        for (int i = 0; i < count && cursor < length; ++i, ++cursor) {
            const std::array<float, 2> pcm{finite(left[i]), right ? finite(right[i]) : 0.f};
            ring[(size_t)cursor & ringMask] = pcm;
            for (int c = 0; c < (stereo ? 2 : 1); ++c) {
                const auto slope = (double)pcm[c] - previous[c];
                power[c] += (double)pcm[c] * pcm[c];
                edgePower[c] += slope * slope;
                if (std::abs(slope) > strongestSlope[c]) {
                    strongestSlope[c] = std::abs(slope);
                    anchor[c] = cursor;
                }
            }
            previous = pcm;
            if (++inHop == hop || cursor == length - 1) finishHop();
        }
    }

    std::vector<double> positions() const {
        auto ordered = candidates;
        std::sort(ordered.begin(), ordered.end(), [](auto a, auto b) { return a.frame < b.frame; });
        std::vector<Candidate> spaced;
        for (const auto& onset : ordered) {
            if (onset.frame < 0) continue;
            if (!spaced.empty() && onset.frame - spaced.back().frame < rate * .060) {
                if (onset.strength > spaced.back().strength) spaced.back() = onset;
            } else spaced.push_back(onset);
        }
        std::vector<double> result;
        result.reserve(spaced.size());
        for (const auto& onset : spaced) result.push_back(onset.frame / rate);
        return result;
    }

private:
    struct Candidate { double frame = -1, strength = 0; };
    double rate;
    std::int64_t length, cursor = 0, slice = 0;
    int hop = 0, lookBack = 0, inHop = 0;
    bool stereo = false;
    std::vector<std::array<float, 2>> ring;
    size_t ringMask = 0;
    std::vector<Candidate> candidates;
    std::array<float, 2> previous{};
    std::array<double, 2> power{}, edgePower{}, strongestSlope{};
    std::array<std::int64_t, 2> anchor{};
    std::array<double, 6> recent{};
    size_t recentIndex = 0;

    static float finite(float value) { return std::isfinite(value) ? value : 0.f; }

    void finishHop() {
        const double level = std::sqrt(std::max(power[0], power[1]) / inHop);
        const double energy[]{std::sqrt(power[0] / inHop) + 1.4 * std::sqrt(edgePower[0] / inHop),
                              std::sqrt(power[1] / inHop) + 1.4 * std::sqrt(edgePower[1] / inHop)};
        const int channel = energy[1] > energy[0] ? 1 : 0;
        const double history = *std::max_element(recent.begin(), recent.end());
        const double onset = energy[channel] - history;
        if (level >= .0003 && onset > std::max(.0004, history * .14)) {
            const auto at = anchor[channel];
            const auto frame = snapBefore(at, channel, level);
            if (frame >= 0 && frame < length - 1) {
                auto& best = candidates[(size_t)(at / slice)];
                if (onset > best.strength) best = {frame, onset};
            }
        }
        recent[recentIndex++ % recent.size()] = energy[channel];
        inHop = 0;
        power.fill(0); edgePower.fill(0); strongestSlope.fill(0);
    }

    double snapBefore(std::int64_t at, int channel, double level) const {
        double frame = -1, cost = std::numeric_limits<double>::infinity();
        for (auto i = std::max<std::int64_t>(1, at - lookBack); i <= at; ++i) {
            const auto& a = ring[(size_t)(i - 1) & ringMask];
            const auto& b = ring[(size_t)i & ringMask];
            const double x = a[channel], y = b[channel];
            if (x != 0 && y != 0 && (x < 0) == (y < 0)) continue;
            // Linear interpolation matches the normal song renderer. With
            // stereo, prefer a crossing where the other channel is quiet.
            const double mix = x == y ? 1. : x / (x - y);
            const double crossing = (double)(i - 1) + mix;
            const double other = stereo ? std::abs(a[1 - channel] + mix * (b[1 - channel] - a[1 - channel])) : 0.;
            const double penalty = (at - crossing) / lookBack + 2. * other / std::max(.002, level);
            if (penalty < cost) { frame = crossing; cost = penalty; }
        }
        if (at == 0 && ring.front()[channel] == 0) return 0;
        return frame;
    }
};

inline std::vector<double> pickTransientCues(const std::vector<double>& candidates, size_t count, std::uint32_t seed) {
    auto choices = candidates;
    if (choices.size() > count) {
        std::mt19937 rng(seed);
        std::shuffle(choices.begin(), choices.end(), rng);
        choices.resize(count);
        std::sort(choices.begin(), choices.end());
    }
    return choices;
}

} // namespace beatmaker
