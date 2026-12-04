#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <array>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <functional>
#include <map>
#include <optional>
#include <vector>
#include <signalsmith-stretch/signalsmith-stretch.h>
#include "LibraryStore.h"
#include "PagedAudio.h"
#include "dsp/EffectKernels.h"
#include "dsp/FxGraph.h"
#include "StandaloneNowPlaying.h"
#include "PadSampler.h"
#include "AudioRecorder.h"
#include "PadLooper.h"

class CueProcessor final : public juce::AudioProcessor, private juce::VST3ClientExtensions {
public:
    enum class Action { pad, markNext, play, pause, seek, cue, clearBank, setIn, setOut, toggleLoop, auditionSample, auditionSource, looperControl };
    enum class RemoteAction {play,pause,toggle,seek,next,previous};
    struct Command { Action action; int bank = 0, pad = -1; double value = 0; bool overwrite = false;
        int sourceGeneration=-1,nativeTicket=0;bool nativePerformance=false;double nativeStartedMs=0;
       #if JUCE_ANDROID
        bool androidPerformance=false;int androidTicket=0,androidGeneration=-1;double androidStartedMs=0;
       #endif
    };
    struct Target { int bank = -1, pad = -1; };
    struct Sample {
        struct Waveform {
            enum class State { idle, running, complete, failed };
            std::mutex mutex;
            std::condition_variable changed;
            State state = State::idle;
            beatmaker::WaveformPeaks peaks{};
           #if JUCE_ANDROID
            std::weak_ptr<Sample> playback;
            bool previewRequested=false;
            bool previewScanned=false;
           #endif
            std::vector<double> transients, previewTransients;
            juce::int64 framesRead = 0;
        };
        std::shared_ptr<Waveform> waveform = std::make_shared<Waveform>();
        juce::AudioBuffer<float> audio;
        std::unique_ptr<PagedAudio> paged;
        double rate = 44100; juce::String path;
        bool overlapPrevious=false;
        int frames() const {return paged?paged->frames():audio.getNumSamples();}
        int channels() const {return paged?paged->channels():audio.getNumChannels();}
        float value(int frame,int channel) const {return paged?paged->value(frame,channel):audio.getSample(juce::jmin(channel,audio.getNumChannels()-1),frame);}
    };

    struct AudioResponse { int status=0; juce::StringPairArray headers; juce::MemoryBlock data; };
    using AudioTransport=std::function<AudioResponse(const juce::String&,const juce::String&,const std::function<bool()>&)>;
    explicit CueProcessor(AudioTransport = {});
    ~CueProcessor() override;
    const juce::String getName() const override { return JucePlugin_Name; }
    void prepareToPlay(double, int) override;
    void releaseResources() override;
    juce::VST3ClientExtensions* getVST3ClientExtensions() override{return this;}
    bool getPluginHasMainInput() const override{return false;} // Optional instrument input is a DAW sidechain.
    bool isBusesLayoutSupported(const BusesLayout&) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return juce::jmax(fxTailSeconds.load(),padSampleTail.load(),compressorEnabled.load()?.21:0.0); }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;

    bool submit(Command); // Non-audio producers; audio-thread consumer never locks.
    bool submitNativePadInput(Command,double startedMs);
    int audioGeneration() const {return inputGeneration.load();}
    std::atomic<int> nativePadInputAccepted{0},nativePadInputRendered{0};
    std::atomic<double> nativePadInputRenderMs{0};
   #if JUCE_ANDROID
    bool submitAndroidPerformance(Command);
    int androidAudioGeneration() const {return audioGeneration();}
    std::atomic<int> androidBridgeSourceId{0},androidFastAccepted{0},androidFastRendered{0};
    std::atomic<double> androidFastLastRenderMs{0};
    std::atomic<int> androidCallbackFrames{0};
    std::atomic<double> androidCallbackMs{0},androidPeakCallbackMs{0};
    std::array<std::atomic<double>,160> androidTouchStartedMs{};
    std::atomic<int> androidNativeTouches{0};
   #endif
    void loadFile(const juce::File&, bool preserveCues = false,int ticket = 0);
    void loadDemo(bool preserveCues = false);
    juce::var unloadSong();
    void loadFromApp(const juce::String& videoId, int port);
    void loadRemote(const juce::String& url, double startAt, juce::String trackId = {},bool prefetch=false,bool preservePlayIntent=false);
    juce::var cachedTrack(const juce::String&);
    juce::var importLocalFile(const juce::File&);
    juce::var importLocalAudio(const juce::URL&);
    juce::var prepareLocalAudioExport(const juce::String& id);
    juce::var eraseLocalAudio(const juce::String& id);
    juce::var recording(const juce::var&);
    juce::var audioRoutes();
    void configureAudio(const juce::var&,std::function<void(juce::var)>);
    AudioRecorder recorder;
    std::atomic<double> inputRate{0},playbackRate{44100};
    std::atomic<int> inputChannels{0};
    std::atomic<float> inputPeak{0},monitorLevel{.5f};
    std::atomic<bool> monitorInput{false};
    juce::var samplerSource(const juce::var& track,const std::function<bool()>& cancelled={});
    juce::var previewSamplerSource(const juce::var& request);
    juce::var chopSamplerSource(const juce::var& request,const std::function<bool()>& cancelled={});
    juce::var assignPadSamples(const juce::var& assignments);
    void clearSamplerPreview(){padSampler.clear(PadSampler::previewSlot);}
    int reserveSamplerPreview(){return padSampler.reserve(PadSampler::previewSlot);}
    juce::var importPadSample(int bank,int pad,const juce::File&);
    juce::var importPadSample(int bank,int pad,const juce::URL&);
    juce::var removePadSample(int bank,int pad);
    juce::var editPadSample(int bank,int pad,double start);
    juce::var restorePadSample(int bank,int pad,const juce::var& descriptor);
    juce::var remapPadSamples(const juce::var& mappings);
    juce::var waveformRegion(const juce::var&);
    juce::var transientCues(const juce::var&, int generation, const std::function<bool()>& cancelled);
    juce::var padSamples() const {return padSampler.snapshot();}
    bool hasPadSample(int bank,int pad) const {return bank>=0&&bank<10&&pad>=0&&pad<16&&padSampler.assigned(bank*16+pad);}
    std::atomic<int>& padSampleRevision() {return padSampler.revision;}
    void setWebState(const juce::String&,bool restorePreferences=true);
    juce::String getWebState() const;
    juce::String getSessionId() const {std::lock_guard<std::mutex> lock(metadataMutex);return sessionId;}
    juce::String sessionUiState() const;
    std::atomic<bool> songPlaybackEnabled{false};
    bool setTrackPlayback(const juce::String& trackId,const juce::var& settings);
    juce::var trackPlayback(const juce::String& trackId) const;
    juce::String getLegacyState() const {std::lock_guard<std::mutex> lock(metadataMutex);return legacyState;}
    void syncWebCues(const juce::var&);
    juce::var getWebCues() const;
    void setNativeQueue(const juce::var&);
    juce::var nativeSnapshot() const;
    bool performRemoteAction(RemoteAction,double position=0);
    bool navigateTo(int index,bool autoplay=true);
    juce::var transitions() const;
    void setTransitions(const juce::var&);
    juce::String getStatus() const;
    juce::var loadDiagnostics() const;
    juce::var waveformSnapshot(const juce::String& expectedTrack={});
    void setEffectKernel(const juce::var&);
    juce::var effectKernelState() const;
    void setFxGraph(const juce::var&);
    juce::var fxGraphState() const;
    juce::var mixerState() const;
    void setMixer(const juce::var&);
    bool hasPadLooper(int bank,int pad) const{return padLooper.assigned(bank,pad);}
    juce::var looperState(bool events=false) const;
    juce::var looperAction(const juce::var&,int sourceGeneration=-1);
    juce::var looperData();
    void remapLoopers(const juce::var&,const juce::String& scope);
    double getCue(int bank, int pad) const { return cues[(size_t) bank][(size_t) pad].load(); }
    double getDuration() const;
    static Target mapNote(int preset, int channel, int note, int selectedBank);
    int padCount() const { return preset.load() == 2 ? 12 : 16; }
    void installSampleForTest(std::unique_ptr<Sample>);

    juce::AudioProcessorValueTreeState parameters;
    LibraryStore libraryStore;
    juce::ThreadPool networkWorkers{4};
    juce::ThreadPool waveformWorkers{1};
    std::atomic<int> selectedBank{0}, preset{0}, activePad{-1};
    std::atomic<int> lastTriggeredPad{-1};
    std::atomic<int> lastMidiPad{-1};
    std::array<std::atomic<unsigned int>,160> midiPadHits{};
    std::atomic<bool> overwrite{false}, playing{false}, loopEnabled{false};
    std::atomic<bool> midiVelocityEnabled{true};
    std::atomic<bool> compressorEnabled{false};
    std::atomic<float> songLevel{1},sampleLevel{1},compressorLevel{1.5f};
    std::atomic<int> recordingMidiGuards{0}; // Transient, editor-owned; not musical state.
    std::atomic<int> fineMidiEditors{0}; // Select/audition existing pads without MIDI cue marking.
    std::atomic<double> playhead{0}, loopIn{-1}, loopOut{-1};
    std::atomic<int> droppedCommands{0};
    std::atomic<bool> ready{false}, requestedPlay{false};
    std::atomic<int> cueRevision{0};
    std::atomic<bool> muted{false};
    std::atomic<bool> preservePitch{true};
    std::atomic<float> semitones{0};
    std::array<std::atomic<unsigned int>,160> padStates{};
    std::array<std::atomic<int>,160> padVelocities{};
    std::atomic<double> durationSeconds{0};
    std::atomic<bool> nativeAdvancing{false},nativeEnded{false};
    std::atomic<int> nativeTrackRevision{0},nativeErrorRevision{0};
    std::atomic<int> openEditors{0};
    std::atomic<bool> hostRestored{false};
    std::atomic<bool> backgroundPlayback{false};
    std::atomic<int> remoteTransportRevision{0};
    std::atomic<int> playIntentRevision{0};
    std::atomic<int> restoreRevision{0};
    std::atomic<int> editorWidth{0},editorHeight{0};

private:
    struct PendingCue {
        double seconds;
        float velocity;
        int bank,pad,generation;
        bool replayed;
    };
    std::shared_ptr<Sample> songForAnalysis(const juce::String& expectedTrack,int generation,juce::String* trackId=nullptr,bool requirePlayback=true);
    void startSongAnalysis(const std::shared_ptr<Sample>&, int generation);
    void analyzeSong(const std::shared_ptr<Sample>&, int generation);
    void scanSong(Sample::Waveform&, const Sample*, const juce::String& path,
                  std::unique_ptr<juce::AudioFormatReader>, const std::function<bool()>& obsolete);
    juce::File songWaveformCache(const juce::String& key) const;
   #if JUCE_ANDROID
    std::shared_ptr<Sample::Waveform> waveformForFile(const juce::String& key);
    void prefetchSongWaveform(const juce::File&, std::function<bool()> cancelled = {});
    std::mutex waveformSourcesMutex;
    std::map<juce::String,std::weak_ptr<Sample::Waveform>> waveformSources;
    juce::ThreadPool waveformPrefetch{juce::ThreadPool::Options{}.withNumberOfThreads(1)
                                      .withDesiredThreadPriority(juce::Thread::Priority::low)};
   #endif
    void execute(const Command&);
    void hit(int bank, int pad, bool replace, float velocity);
    void triggerCue(double seconds,float velocity,int bank,int pad);
    void finishCue(const PendingCue&);
    void cancelPendingCue();
    void jump(double seconds, float velocity);
    void render(juce::AudioBuffer<float>&, int start, int count);
    void renderCore(juce::AudioBuffer<float>&,int start,int count,bool cueRangePinned=false);
    bool voiceIsPlaying() const {return renderingOutgoing?outgoingVoice.playing:playing.load();}
    void stopVoice(){if(renderingOutgoing)outgoingVoice.playing=false;else{playing.store(false);if(!pendingCue)needAdvance.store(true);}}
    float voiceGain(){return renderingOutgoing?1.0f:outputGain.getNextValue()*(muted.load()?0.0f:1.0f);}
    bool voiceLoops() const{return renderingOutgoing?outgoingVoice.loop:handoverReady.load()?renderLoopEnabled:loopEnabled.load();}
    double voiceLoopIn() const{return renderingOutgoing?outgoingVoice.loopIn:handoverReady.load()?renderLoopIn:loopIn.load();}
    double voiceLoopOut() const{return renderingOutgoing?outgoingVoice.loopOut:handoverReady.load()?renderLoopOut:loopOut.load();}
    void swapOutgoingState();
    void prepareOutgoing(int frames);
    void finishCrossfade();
    void maybeStartAutomaticTransition();
    void updateAutoTransitionAvailabilityLocked();
    bool prepareAudio(double from,double to,bool cueRangePinned=false);
    void renderBuffering(juce::AudioBuffer<float>&,int start,int count);
    float processEffect(float sample,int channel) const;
    void outputFrame(juce::AudioBuffer<float>&,int frame,beatmaker::dsp::Stereo voice,float gain);
    void handleMidi(const juce::MidiMessage&);
    void padEvent(int bank,int pad,bool down,bool triggered,float velocity,bool updateHeld=true);
    float read(double position, int channel) const;
    void publish(std::unique_ptr<Sample>, int generation, bool preserveCues);
    void failLoad(const juce::String&,int generation);
    void decodeFile(const juce::File&,bool preserveCues,int generation);
    std::array<std::array<std::atomic<double>, 16>, 10> cues;
    juce::AbstractFifo commands{256};
    std::array<Command, 256> commandData;
    std::mutex commandWriter;
    int nativeRenderingTicket=0;double nativeRenderingStarted=0;bool nativeRenderingNeedsAudio=false;
   #if JUCE_ANDROID
    int androidRenderingTicket=0;double androidRenderingStarted=0;
    bool androidRenderingNeedsAudio=false;
   #endif
    const AudioTransport audioTransport;
    juce::ThreadPool loaders{2};
    juce::ThreadPool padSampleLoaders{1};
    PadSampler padSampler;
    std::atomic<double> padSampleTail{0};
    std::mutex padSamplePersistenceMutex;
    void restorePadSamples(const juce::var&);
    void persistPadSamples();
    void persistPadSamples(const juce::var&);
    juce::var registerRecording(const juce::File&,const juce::String& source);
    juce::File padSampleManifest() const;
    std::atomic<int> loadGeneration{0};
    // Preparing another song must not invalidate gestures on the audible song.
    std::atomic<int> inputGeneration{0};
    std::atomic<int> measuredLoadGeneration{0};
    std::atomic<double> loadStartedMs{0},loadDecoderMs{0},loadPcmReadMs{0},loadDownloadMs{0},loadPublishedMs{0},loadFirstRenderMs{0};
    std::atomic<Sample*> published{nullptr};
    std::atomic<Sample*> audioHazard{nullptr};
    std::atomic<Sample*> outgoingHazard{nullptr},handoverHazard{nullptr};
    // Loaded sample ownership stays off the real-time thread, including old generations.
    std::vector<std::shared_ptr<Sample>> retained;
    mutable std::mutex metadataMutex;
    juce::String status{"Load audio or press Demo to begin"}, samplePath;
    int publishedSongGeneration = -1;
    juce::String webState{"{}"}, webTrack;
    juce::String legacyState;
    juce::String sessionId;
    juce::var nativeQueue;
    juce::var trackPlaybackSettings;
    struct PendingSongChange {int index=-1,queueGeneration=0,generation=-1;bool automatic=false;juce::String id;juce::var loop,cues;};
    std::optional<PendingSongChange> pendingSongChange;
    std::atomic<int> transitionLoadGeneration{-1};
    std::atomic<bool> handoverReady{false},autoTransitionAvailable{false},automaticTransitionPreparing{false};
    void applyTrackPlayback(const juce::String& trackId);
    std::atomic<int> nativeIndex{0},queueGeneration{0};
    std::atomic<juce::uint64> manualQueueRequest{0};
    std::atomic<int> manualQueueIntent{-1};
    std::atomic<bool> needAdvance{false},stopQueue{false},restartAtZero{false};
    std::thread queueThread;
    std::unique_ptr<StandaloneNowPlaying> standaloneNowPlaying;
    void runQueue();
    bool submitRemoteCommand(Command);
    Sample* current = nullptr;
    std::optional<PendingCue> pendingCue; // Audio callback only.
    double hostRate = 44100, position = 0;
    float velocityGain = 1;
    int fadeLength = 132, fadeRemaining = 0;
    std::array<float,2> lastVoice{}, fadeOrigin{};
    std::vector<float> cueFade;
    float cueFadeIn() const { return fadeRemaining > 0 ? cueFade[(size_t)(fadeLength-fadeRemaining)] : 1.0f; }
    std::atomic<double> restorePosition{0};
    juce::SmoothedValue<float> outputGain{0.8f};
    bool hostedInput() const{return BEATMAKER_PERFORMANCE_FEATURES&&!BEATMAKER_DESKTOP_BETA&&wrapperType!=wrapperType_Standalone&&wrapperType!=wrapperType_Undefined;}
    juce::var hostAudioState() const;
    void restoreHostAudio(const juce::var&);
    std::atomic<bool> hostInputEnabled{true},hostMonitorRequested{false};
    std::atomic<int> hostBusChannels{0};
    juce::AudioBuffer<float> hostMonitorCopy;
    std::atomic<bool> transitionsEnabled{true},transitionStopRequested{false};
    std::atomic<double> transitionSeconds{3};
    using Stretch=signalsmith::stretch::SignalsmithStretch<float>;
    struct OutgoingVoice {
        Sample* sample=nullptr;
        double position=0,readPosition=0,fraction=0,loopIn=-1,loopOut=-1;
        float velocity=1,targetSpeed=1,targetTuning=0;
        bool playing=false,keepPitch=true,loop=false,seek=true,wasActive=false,waiting=false;
        int fadeRemaining=0,bufferingRemaining=0;
        std::array<float,2> last{},fade{},buffering{};
        juce::SmoothedValue<float> speed{1},tuning{0};
        std::unique_ptr<Stretch> stretch=std::make_unique<Stretch>();
        juce::AudioBuffer<float> input,output;
    } outgoingVoice;
    juce::AudioBuffer<float> outgoingAudio;
    bool renderingOutgoing=false,autoTransitionQueued=false,renderPitchPreserved=true,renderWasPlaying=false;
    float renderTargetSpeed=1,renderTargetTuning=0;
    bool renderLoopEnabled=false;double renderLoopIn=-1,renderLoopOut=-1;
    std::array<float,2> lastMixedSong{};
    int outgoingReadFrame=0,crossfadeFrames=0,crossfadePosition=0;
    std::atomic<bool> crossfadeActive{false};
    void cancelSongChange();
    juce::SmoothedValue<float> smoothedSpeed{1.0f},smoothedTuning{0.0f};
    double stretchReadPosition=0;
    std::atomic<float>* gainValue=nullptr;
    std::atomic<float>* speedValue=nullptr;
    std::unique_ptr<Stretch> stretch=std::make_unique<Stretch>();
    juce::AudioBuffer<float> stretchInput,stretchOutput;
    bool stretchSeek=true,stretchWasActive=false;
    bool cacheWaiting=false;
    int bufferingFadeRemaining=0;
    std::array<float,2> bufferingOrigin{};
    std::atomic<bool> cacheBuffering{false};
    std::atomic<int> cacheMisses{0};
    std::atomic<juce::uint64> requestedEffectKernel{0};
    beatmaker::dsp::Kernel currentEffectKernel=beatmaker::dsp::Kernel::none;
    int currentEffectBits=4;
    float currentEffectAmount=1;
    beatmaker::dsp::FxGraph nativeFxGraph;
    beatmaker::dsp::FxState requestedFxGraph;
    beatmaker::dsp::FxStateExchange fxGraphUpdates;
    std::atomic<double> fxTailSeconds{0.003},fxControlRate{44100};
    double stretchFraction=0;
    int stretchBlock=512;
    beatmaker::dsp::Dynamics performanceCompressor;
    juce::SmoothedValue<float> smoothSongLevel{1},smoothSampleLevel{1},smoothCompressorLevel{1.5f};
    bool previousCompressor=false;
    PadLooper padLooper;
    bool replayingLoop=false;
    mutable std::mutex looperMutex;
    std::mutex looperFileMutex;
    juce::var looperSongs{new juce::DynamicObject};
    juce::String looperSong{"@empty"};
    int looperGeneration=0;
    std::atomic<int> lastLooperSaved{-1};
    std::atomic<bool> looperDirty{false};
    void prepareLooperSong(const juce::String&);
    void saveLoopers();
    void captureLooperSong();
    juce::File looperManifest() const;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CueProcessor)
};
