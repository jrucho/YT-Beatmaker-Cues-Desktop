#include "TransientCues.h"
#include <iostream>

namespace {
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }

void testRate(int rate) {
    std::vector<float> left((size_t)rate * 8, .0001f), right(left.size());
    std::vector<int> attacks;
    for (int hit = 0; hit < 26; ++hit) {
        const int at = (int)(rate * (.271 + .287 * hit));
        attacks.push_back(at);
        for (int i = 0; i < rate / 14; ++i) {
            const double t = (double)i / rate;
            left[(size_t)(at + i)] = (float)(-(.35 + .02 * (hit % 10)) * std::exp(-t * 115.) *
                std::cos(6.283185307 * (95 + hit * 8) * t));
        }
    }
    std::transform(left.begin(), left.end(), right.begin(), [](float x) { return -.8f * x; });
    beatmaker::TransientCues full(rate, (std::int64_t)left.size());
    full.push(left.data(), right.data(), (int)left.size());
    beatmaker::TransientCues chunked(rate, (std::int64_t)left.size());
    for (size_t i = 0; i < left.size(); i += 997)
        chunked.push(left.data() + i, right.data() + i, (int)std::min<size_t>(997, left.size() - i));
    const auto points = full.positions();
    check(points == chunked.positions(), "Chunk boundaries moved transients or zero crossings");
    check(points.size() == attacks.size(), "Expected one detected attack per beat");
    for (size_t i = 0; i < points.size(); ++i) {
        const auto frame = points[i] * rate;
        check(frame < attacks[i] && frame > attacks[i] - 1, "Cue did not land just before the attack");
        const auto at = (size_t)frame;
        const auto fraction = frame - at;
        for (auto* channel : {&left, &right}) {
            const auto zero = (*channel)[at] + fraction * ((*channel)[at + 1] - (*channel)[at]);
            check(std::abs(zero) < 1e-7, "Cue does not interpolate to a real PCM zero crossing");
        }
    }
    const auto rolled = beatmaker::pickTransientCues(points, 16, 29);
    check(rolled.size() == 16 && std::is_sorted(rolled.begin(), rolled.end()), "Pad order or count incorrect");
    check(std::includes(points.begin(), points.end(), rolled.begin(), rolled.end()), "Random cues must come from detected attacks");
    check(rolled != beatmaker::pickTransientCues(points, 16, 104), "A second seed did not change the roll");
    check(beatmaker::pickTransientCues({points.front()}, 16, 19).size() == 1, "Sparse audio must not invent extra cues");

    std::vector<float> silence((size_t)rate, 0.f);
    beatmaker::TransientCues empty(rate, rate);
    empty.push(silence.data(), nullptr, rate);
    check(empty.positions().empty(), "Silence was labeled as a transient");
    for (int i = 0; i < rate; ++i) silence[(size_t)i] = .2f * (float)std::sin(i * 6.283185307 * 55 / rate);
    beatmaker::TransientCues tone(rate, rate);
    tone.push(silence.data(), nullptr, rate);
    check(tone.positions().size() <= 1, "Steady low notes repeatedly triggered onset detection");
}
}

int main() {
    try {
        for (const int rate : {24000, 44100, 48000, 96000}) testRate(rate);
        std::cout << "PASS: PCM transients, stereo zero crossings, chunk invariance, random rolls, and sparse/silent audio\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
