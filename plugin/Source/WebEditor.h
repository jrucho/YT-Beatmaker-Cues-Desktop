#pragma once
#include "Processor.h"
#include <juce_gui_extra/juce_gui_extra.h>
#include "HostedKeyboard.h"
#include "NativePadInput.h"
#include "MediaGallery.h"
#include <map>

class MobileWebEditor final : public juce::AudioProcessorEditor, private juce::Timer {
public:
    explicit MobileWebEditor(CueProcessor&, bool offlineSmoke = false);
    ~MobileWebEditor() override;
    void resized() override;
    void parentHierarchyChanged() override;
    void evaluate(const juce::String& script, juce::WebBrowserComponent::EvaluationCallback callback) { browser.evaluateJavascript(script,std::move(callback)); }
    void paint(juce::Graphics& graphics) override { graphics.fillAll(juce::Colours::black); }
private:
    juce::WebBrowserComponent::Options options();
    std::optional<juce::WebBrowserComponent::Resource> resource(const juce::String&);
    juce::var audio(const juce::var&);
    juce::var looperControl(const juce::var&);
    void releaseLooperGestures();
    struct LooperGesture {int bank,pad,generation;};
    std::map<juce::String,LooperGesture> looperGestures;
    void http(const juce::var&, juce::WebBrowserComponent::NativeFunctionCompletion);
    void timerCallback() override;
    void emit(const juce::String&, juce::var);
    bool uiStateIsStale() const;
    CueProcessor& engine;
    const bool offlineSmoke;
    juce::MemoryInputStream webBytes;
    juce::ZipFile archive;
    juce::WebBrowserComponent browser;
    std::unique_ptr<HostedKeyboard> hostedKeyboard;
    std::unique_ptr<NativePadInput> nativePadInput;
    juce::String previousPadInputState;
    juce::ThreadPool requests{4};
    juce::ThreadPool storageWorker{1};
    juce::ThreadPool mediaWorker{1};
    std::shared_ptr<std::atomic<bool>> cancelled=std::make_shared<std::atomic<bool>>(false);
    std::unique_ptr<juce::FileChooser> exporter;
    std::unique_ptr<MediaGallery> gallery;
    bool galleryBusy=false;
    juce::ScopedMessageBox audioSharer;
    bool audioExportBusy=false;
    void shareAudio(const juce::String&,juce::WebBrowserComponent::NativeFunctionCompletion);
    int sourceId=0, lastRevision=-1;
    bool announced=false, previousPlaying=false;
    bool pendingLoad=false;
    bool recordingMidiGuard=false;
    void setRecordingMidiGuard(bool value){if(value!=recordingMidiGuard){recordingMidiGuard=value;engine.recordingMidiGuards.fetch_add(value?1:-1);}}
    bool fineMidiEditor=false;
    void setFineMidiEditor(bool value){if(value!=fineMidiEditor){fineMidiEditor=value;engine.fineMidiEditors.fetch_add(value?1:-1);}}
    juce::String sourceUrl;
    void storageTask(std::function<juce::var()> action,juce::WebBrowserComponent::NativeFunctionCompletion,bool media=false);
    double lastPosition=0;
    std::array<unsigned int,160> previousPads{};
    std::array<unsigned int,160> previousMidiPads{};
    int timerTicks=0;
    int previousTrackRevision=0,previousErrorRevision=0;
    int previousRestoreRevision=0;
    int previousSampleRevision=-1;
    int previousRemoteRevision=0;
    juce::String previousParameters;
    juce::String previousAndroidPlatform;
   #if JUCE_ANDROID
    int previousAndroidGeneration=-1,previousAndroidSource=-1,previousAndroidInsets=-1;
    int previousWaveformGeneration=-1;
   #endif
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MobileWebEditor)
};
