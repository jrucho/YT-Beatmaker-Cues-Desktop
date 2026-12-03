#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <array>

namespace beatmaker {
using WaveformPeaks = std::array<float,1024>;

// Map decoded PCM to its actual place on the song timeline, even for a
// nonzero playback start or a short block that straddles two bins.
inline void addWaveformPeaks(WaveformPeaks& peaks,const juce::AudioBuffer<float>& pcm,int start,
                             juce::int64 offset,int count,juce::int64 length) {
    const auto bins=(juce::int64)peaks.size();
    for(auto frame=offset;frame<offset+count;){
        const auto bin=frame*bins/length;
        const auto end=juce::jmin(offset+count,((bin+1)*length+bins-1)/bins);
        auto& peak=peaks[(size_t)bin];
        peak=juce::jmax(peak,pcm.getMagnitude(start+(int)(frame-offset),(int)(end-frame)));
        frame=end;
    }
}
}
