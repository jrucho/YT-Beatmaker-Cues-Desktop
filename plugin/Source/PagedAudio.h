#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>
#include <cmath>
#include "WaveformPeaks.h"

/** Fixed-size PCM cache. Decoder/IO and page eviction run off the audio thread.
 * The sole audio reader pins pages until its render segment completes; it never waits
 * for a missing page. A cue can request a destination independently of the
 * playing range, and a dice roll can wait for a batch off the audio thread.
 */
class PagedAudio final {
public:
    static_assert(std::atomic<juce::uint64>::is_always_lock_free&&std::atomic<void*>::is_always_lock_free,"Audio cache needs lock-free atomics");
    // Smaller pages warm a cue attack without decoding seconds around every
    // mark. More slots retain the same 16 MiB stereo PCM budget.
    static constexpr int pageFrames=8192, pageSlots=256;
    static_assert(pageFrames*pageSlots==2*1024*1024,"Keep the fixed stereo PCM budget");
    static constexpr int residentFrameLimit=4*1024*1024;
    static constexpr int maxFrames=0x7ffffffe;
    using CueTimes=std::array<double,16>;
    PagedAudio(std::unique_ptr<juce::AudioFormatReader>,int startFrame,int bank=0,const CueTimes* saved=nullptr);
    ~PagedAudio();
    int frames() const {return length;}
    int channels() const {return channelCount;}
    bool prepareRange(double from,double to); // Audio thread only, no IO/locks/allocation.
    bool prepareCueJump(double from,double to); // Audio thread; does not move the playback window.
    void clearCueJump() {jumpRange.store(0);}
    bool warmCueHeads(const std::vector<double>& seconds,const std::function<bool()>& cancelled = {},bool includeContinuation=false);
   #if JUCE_ANDROID
    // Available at publication, from the same pages that start playback.
    const beatmaker::WaveformPeaks& initialWaveform() const {return openingPeaks;}
    // The waveform worker can hand decoded, page-aligned PCM back to the
    // playback worker. Neither thread discards the original stream decoder.
    void cacheDecodedAudio(const juce::AudioBuffer<float>&,int start,int count);
   #endif
    float value(int frame,int channel) const;
    void releasePages(); // Audio thread, once per processBlock.
    void setCue(int index,double seconds) {
        const int frame=std::isfinite(seconds)&&seconds>=0?juce::jlimit(0,length-1,(int)juce::jmin(seconds*rate,(double)length-1)):-1;
        if(cueFrames[(size_t)index].exchange(frame)!=frame)++cueHintsRevision;
    }
    void setLoop(double from,double to,bool enabled) {setCue(160,enabled?from:-1);setCue(161,enabled?to:-1);}
    void setCueBank(int bank) {bank=juce::jlimit(0,9,bank);if(cueBank.exchange(bank)!=bank)++cueHintsRevision;}
    int readyCueHeads(int bank) const;
    bool failed() const {return readFailed.load();}
    size_t pcmBytes() const {return (size_t)pageSlots*pageFrames*channelCount*sizeof(float);}
    int loadedPages() const {return cachedPages.load();}
    int decoderReads() const {return reads.load();}
    double bufferedTo(double seconds) const;
private:
    struct Page {juce::AudioBuffer<float> audio;int number=-1,slot=0;};
    const int length,channelCount,pageCount;
    const double rate;
    std::unique_ptr<juce::AudioFormatReader> reader;
    std::array<Page,pageSlots> pages;
    std::unique_ptr<std::atomic<Page*>[]> table;
    std::unique_ptr<Page*[]> pinnedTable;
    std::array<std::atomic<Page*>,pageSlots> hazards{};
    std::array<std::atomic<int>,162> cueFrames;
    std::atomic<int> cueBank{0};
    std::atomic<unsigned> cueHintsRevision{0};
    std::atomic<juce::uint64> requestedRange{0},jumpRange{0};
    std::atomic<bool> stopping{false},readFailed{false};
    std::atomic<int> cachedPages{0},reads{0};
    std::thread worker;
    std::mutex warmMutex;
    std::condition_variable warmChanged;
    std::vector<int> warmPages; // Worker requests only, never touched by the audio callback.
    unsigned warmSerial=0;
    bool warmReady=false;
    std::chrono::steady_clock::time_point warmUntil{};
   #if JUCE_ANDROID
    struct DecodedPcm;
    std::unique_ptr<DecodedPcm> decodedPcm;
    std::atomic<DecodedPcm*> fastReader{nullptr};
    bool triedPcmCache=false; // Waveform worker only.
    beatmaker::WaveformPeaks openingPeaks{};
   #endif
    std::pair<int,int> pageRange(double from,double to) const;
    bool pinRange(int first,int last);
    bool resident(int first,int last) const;
    bool load(int page,const std::array<int,pageSlots>& wanted,int wantedCount);
    int cueHistoryFrames() const {return juce::jmin(pageFrames*2,(int)std::ceil(rate*.04));}
    int cueFirstPage(int frame) const {return juce::jmax(0,frame-cueHistoryFrames())/pageFrames;}
    // Keep enough continuation for the stream reader to catch up after a hit,
    // bounded per pad so all sixteen attacks fit even at high source rates.
    int cueLastPage(int frame) const {return (int)juce::jmin((juce::int64)length-1,(juce::int64)frame+juce::jmin((int)std::ceil(rate),pageFrames*10-cueHistoryFrames()))/pageFrames;}
    void run();
};
