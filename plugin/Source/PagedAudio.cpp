#include "PagedAudio.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#if JUCE_ANDROID
#include <unistd.h>

// Android's compressed reader seeks by flushing MediaCodec and decoding some
// AAC preroll each time. Keep the PCM the waveform worker already decoded in
// an unlinked scratch file, not a second full-song RAM buffer or library file.
struct PagedAudio::DecodedPcm {
    DecodedPcm(int pages,int channels,int length) : channels(channels) {
        constexpr juce::int64 limit=256LL*1024*1024;
        const auto size=(juce::int64)length*channels*sizeof(float);
        const auto folder=juce::File::getSpecialLocation(juce::File::tempDirectory);
        if(size>limit||folder.getBytesFreeOnVolume()<(juce::int64)size+128*1024*1024)return;
        auto name=folder.getChildFile("beatmaker-cue-pcm-XXXXXX").getFullPathName().toStdString();
        ready=std::make_unique<std::atomic<bool>[]>((size_t)pages);
        for(int page=0;page<pages;++page)ready[(size_t)page].store(false);
        fd=mkstemp(name.data());
        if(fd>=0&&unlink(name.c_str())!=0){close(fd);fd=-1;}
    }
    ~DecodedPcm(){if(fd>=0)close(fd);}
    off_t offset(int page,int channel) const {return (off_t)(((juce::int64)page*channels+channel)*pageFrames*sizeof(float));}
    void write(const juce::AudioBuffer<float>& audio,int start,int count){
        for(int at=0;at<count;at+=pageFrames){
            const auto page=(start+at)/pageFrames;
            if(ready[(size_t)page].load())continue; // Published pages are immutable.
            const auto bytes=(size_t)juce::jmin(pageFrames,count-at)*sizeof(float);
            bool good=true;
            for(int c=0;c<channels;++c)if(pwrite(fd,audio.getReadPointer(c,at),bytes,offset(page,c))!=(ssize_t)bytes){good=false;break;}
            if(good)ready[(size_t)page].store(true);
        }
    }
    bool read(int page,juce::AudioBuffer<float>& audio,int count) const {
        if(!ready[(size_t)page].load())return false;
        const auto bytes=(size_t)count*sizeof(float);
        for(int c=0;c<channels;++c)if(pread(fd,audio.getWritePointer(c),bytes,offset(page,c))!=(ssize_t)bytes)return false;
        return true;
    }
    const int channels;
    int fd=-1;
    std::unique_ptr<std::atomic<bool>[]> ready;
};
#endif

PagedAudio::PagedAudio(std::unique_ptr<juce::AudioFormatReader> source,int startFrame,int bank,const CueTimes* saved)
    :length((int)source->lengthInSamples),channelCount(juce::jmin(2,(int)source->numChannels)),
     pageCount((length-1)/pageFrames+1),rate(source->sampleRate),reader(std::move(source)),
     table(std::make_unique<std::atomic<Page*>[]>((size_t)pageCount)),pinnedTable(std::make_unique<Page*[]>((size_t)pageCount)) {
    for(int i=0;i<pageCount;++i)table[(size_t)i].store(nullptr);
    for(auto& hazard:hazards)hazard.store(nullptr);
    for(auto& cue:cueFrames)cue.store(-1);
    for(int i=0;i<pageSlots;++i){pages[(size_t)i].slot=i;pages[(size_t)i].audio.setSize(channelCount,pageFrames);}
    const int first=juce::jlimit(0,length-1,startFrame)/pageFrames;
    requestedRange.store(((juce::uint64)first<<32)|(juce::uint32)first);
    std::array<int,pageSlots> wanted{};int count=0;
    for(int page=juce::jmax(0,first-1);page<=juce::jmin(pageCount-1,first+2);++page)wanted[(size_t)count++]=page;
   #if JUCE_ANDROID
    // A resumed song can hit a cue near the end and wrap immediately.
    for(int page=0;page<juce::jmin(4,pageCount);++page)
        if(std::find(wanted.begin(),wanted.begin()+count,page)==wanted.begin()+count)wanted[(size_t)count++]=page;
   #endif
    for(int i=0;i<count;++i){
        const int page=wanted[(size_t)i];
        if(!load(page,wanted,count))throw std::runtime_error("Cannot decode the initial audio pages");
       #if JUCE_ANDROID
        const int offset=page*pageFrames;
        beatmaker::addWaveformPeaks(openingPeaks,table[(size_t)page].load()->audio,0,offset,juce::jmin(pageFrames,length-offset),length);
       #endif
    }
    if(saved){
        setCueBank(bank);
        for(int pad=0;pad<16;++pad)setCue(cueBank.load()*16+pad,(*saved)[(size_t)pad]);
    }
    worker=std::thread([this]{run();});
}
PagedAudio::~PagedAudio(){stopping.store(true);if(worker.joinable())worker.join();}

#if JUCE_ANDROID
void PagedAudio::cacheDecodedAudio(const juce::AudioBuffer<float>& audio,int start,int count){
    if(start<0||count<=0||start%pageFrames!=0||(count%pageFrames!=0&&start+count!=length))return;
    if(!triedPcmCache){
        triedPcmCache=true;
        auto cache=std::make_unique<DecodedPcm>(pageCount,channelCount,length);
        if(cache->fd>=0){decodedPcm=std::move(cache);fastReader.store(decodedPcm.get());}
    }
    if(decodedPcm)decodedPcm->write(audio,start,count);
}
#endif

bool PagedAudio::prepareRange(double from,double to){
    if(to<0||from>=length)return true;
    if(!std::isfinite(from)||!std::isfinite(to)||to<from)return false;
    const auto [first,last]=pageRange(from,to);
    requestedRange.store(((juce::uint64)first<<32)|(juce::uint32)last);
    return pinRange(first,last);
}
bool PagedAudio::prepareCueJump(double from,double to){
    const auto [first,last]=pageRange(from,to);
    jumpRange.store(((juce::uint64)(first+1)<<32)|(juce::uint32)last);
    return pinRange(first,last);
}
std::pair<int,int> PagedAudio::pageRange(double from,double to) const {
    const int first=(int)juce::jlimit(0.0,(double)length-1,std::floor(from))/pageFrames;
    const int last=(int)juce::jlimit(0.0,(double)length-1,std::ceil(to))/pageFrames;
    return {first,last};
}
bool PagedAudio::pinRange(int first,int last){
    if(last-first>=pageSlots)return false;
    bool available=true;
    for(int i=first;i<=last;++i){
        if(pinnedTable[(size_t)i])continue;
        auto* page=table[(size_t)i].load();
        if(!page){available=false;continue;}
        hazards[(size_t)page->slot].store(page);
        // Standard hazard-pointer publication/recheck. The worker unpublishes
        // before checking hazards and cannot overwrite any successfully pinned page.
        if(table[(size_t)i].load()!=page){hazards[(size_t)page->slot].store(nullptr);available=false;}
        else pinnedTable[(size_t)i]=page;
    }
    return available;
}
bool PagedAudio::resident(int first,int last) const {
    for(int page=first;page<=last;++page)if(!table[(size_t)page].load())return false;
    return true;
}
float PagedAudio::value(int frame,int channel) const {
    if(frame<0||frame>=length)return 0;
    const auto* page=pinnedTable[(size_t)(frame/pageFrames)];
    return page?page->audio.getSample(juce::jmin(channel,channelCount-1),frame%pageFrames):0;
}
void PagedAudio::releasePages(){for(auto& hazard:hazards){if(auto* page=hazard.load())pinnedTable[(size_t)page->number]=nullptr;hazard.store(nullptr);}}
double PagedAudio::bufferedTo(double seconds) const {
    int page=(int)juce::jlimit(0.0,(double)length-1,seconds*rate)/pageFrames;
    if(!table[(size_t)page].load())return seconds;
    while(page<pageCount&&table[(size_t)page].load())++page;
    return juce::jmin((double)length,(double)page*pageFrames)/rate;
}
int PagedAudio::readyCueHeads(int bank) const {
    int ready=0;
    for(int pad=0;pad<16;++pad){
        const int frame=cueFrames[(size_t)(juce::jlimit(0,9,bank)*16+pad)].load();if(frame<0)continue;
        if(resident(cueFirstPage(frame),cueLastPage(frame)))++ready;
    }
    return ready;
}

bool PagedAudio::warmCueHeads(const std::vector<double>& seconds,const std::function<bool()>& cancelled,bool includeContinuation){
    // This is a temporary cache hint, not a cue edit. The WebView only commits
    // the cues after this succeeds and it has checked the song/bank again.
    if(seconds.empty())return true;
    if(seconds.size()>16)return false;
    std::vector<int> pagesToWarm;
    for(const auto at:seconds){
        if(!std::isfinite(at)||at<0||at>=length/rate)return false;
        const int frame=(int)(at*rate);
        // Ready means the attack, pitch history and enough continuation for
        // the decoder to adopt this as the new playback window. The ordinary
        // saved-bank hints extend it further in the background.
        const int headEnd=includeContinuation?cueLastPage(frame):
            juce::jmin(cueLastPage(frame),(int)(((juce::int64)frame+(int)std::ceil(rate*.45))/pageFrames));
        for(int page=cueFirstPage(frame);page<=headEnd;++page)pagesToWarm.push_back(page);
    }
    std::sort(pagesToWarm.begin(),pagesToWarm.end());
    pagesToWarm.erase(std::unique(pagesToWarm.begin(),pagesToWarm.end()),pagesToWarm.end());
    std::unique_lock<std::mutex> lock(warmMutex);
    if(!warmPages.empty()&&!warmReady)return false;
    warmPages=std::move(pagesToWarm);warmReady=false;++warmSerial;++cueHintsRevision;
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    while(!stopping.load()&&!readFailed.load()&&(!cancelled||!cancelled())){
        if(warmReady)return true;
        if(std::chrono::steady_clock::now()>=deadline)break;
        warmChanged.wait_for(lock,std::chrono::milliseconds(10));
    }
    warmPages.clear();warmReady=false;++warmSerial;++cueHintsRevision;
    return false;
}

bool PagedAudio::load(int number,const std::array<int,pageSlots>& wanted,int wantedCount){
    if(table[(size_t)number].load())return true;
    Page* destination=nullptr;
    for(auto& page:pages)if(page.number<0){destination=&page;break;}
    if(!destination)for(auto& page:pages){
        if(std::find(wanted.begin(),wanted.begin()+wantedCount,page.number)==wanted.begin()+wantedCount){destination=&page;break;}
    }
    if(!destination)return false;
    if(destination->number>=0){
        table[(size_t)destination->number].store(nullptr);
        while(hazards[(size_t)destination->slot].load()==destination){if(stopping.load())return false;juce::Thread::sleep(1);}
        --cachedPages;
    }
    destination->number=-1;
    ++reads;
    const auto start=(juce::int64)number*pageFrames;
    const int count=(int)juce::jmin((juce::int64)pageFrames,length-start);
    bool decoded=false;
   #if JUCE_ANDROID
    if(const auto* cache=fastReader.load())decoded=cache->read(number,destination->audio,count);
   #endif
    if(!decoded&&!reader->read(&destination->audio,0,count,start,true,true)){readFailed.store(true);return false;}
    if(count<pageFrames)destination->audio.clear(count,pageFrames-count);
    destination->number=number;
    table[(size_t)number].store(destination);++cachedPages;return true;
}
void PagedAudio::run(){
    int playbackFirst=-1,playbackLast=-1;
    while(!stopping.load()&&!readFailed.load()){
        const auto request=requestedRange.load();
        const auto jump=jumpRange.load();
        const auto hints=cueHintsRevision.load();
        const int first=(int)(request>>32),last=(int)(request&0xffffffffu);
        const int jumpFirst=(int)(jump>>32)-1,jumpLast=(int)(jump&0xffffffffu);
        // Refill a multi-second playback window in chunks. Extending it one
        // page on every callback repeatedly seeks the sole decoder away from
        // cue preparation, starving distant banks while playback advances.
        if(first<playbackFirst||last>playbackLast||playbackLast-last<16){
            playbackFirst=juce::jmax(0,first-2);playbackLast=juce::jmin(pageCount-1,last+32);
        }
        std::array<int,pageSlots> wanted{};int count=0;
        const auto add=[&](int number){if(number>=0&&number<pageCount&&count<pageSlots&&std::find(wanted.begin(),wanted.begin()+count,number)==wanted.begin()+count)wanted[(size_t)count++]=number;};
        for(int i=first;i<=last&&count<pageSlots;++i)add(i);
        // Keep the playing block, near continuation and pitch history safe
        // while preparing a far-away destination on the same decoder.
        for(int i=last+1;i<=juce::jmin(playbackLast,last+5);++i)add(i);
        add(first-1);add(first-2);
        if(jumpFirst>=0)for(int i=jumpFirst;i<=jumpLast&&count<pageSlots;++i)add(i);
        unsigned batchSerial;
        bool hasWarmBatch;
        int warmEnd;
        {
            std::lock_guard<std::mutex> lock(warmMutex);
            // Hold the blocks through the worker -> WebView -> native cue sync.
            if(warmReady&&std::chrono::steady_clock::now()>=warmUntil){warmPages.clear();warmReady=false;}
            batchSerial=warmSerial;hasWarmBatch=!warmPages.empty();
            for(const auto page:warmPages)add(page);
            warmEnd=count;
        }
        const auto confirmWarmBatch=[&]{
            if(!hasWarmBatch)return;
            std::lock_guard<std::mutex> lock(warmMutex);
            if(warmSerial!=batchSerial||warmPages.empty()||warmReady)return;
            if(!std::all_of(warmPages.begin(),warmPages.end(),[&](int page){return resident(page,page);}))return;
            warmReady=true;warmUntil=std::chrono::steady_clock::now()+std::chrono::seconds(3);
            warmChanged.notify_all();
        };
        // Repeat rolls that only need resident pages need not wait for more
        // decoding, even while the playback window is refilling.
        confirmWarmBatch();
        // Reserve the performing bank before filling spare slots with other
        // banks. A-to-J order otherwise evicts every later-bank attack as soon
        // as the song has more marked cues than the bounded cache can hold.
        const auto addCue=[&](int index){const int frame=cueFrames[(size_t)index].load();if(frame>=0)for(int page=cueFirstPage(frame);page<=cueLastPage(frame);++page)add(page);};
        for(int i=160;i<162;++i)addCue(i);
        const int active=cueBank.load()*16;
       #if JUCE_ANDROID
        // Start all sixteen attacks before speculating seconds ahead. The
        // remaining PCM follows; immediate hits use the same pinned range.
        for(int pad=0;pad<16;++pad)if(const int frame=cueFrames[(size_t)(active+pad)].load();frame>=0){
            const int end=(int)(juce::jmin((juce::int64)length-1,(juce::int64)frame+(int)std::ceil(rate*.12))/pageFrames);
            for(int page=cueFirstPage(frame);page<=end;++page)add(page);
        }
       #endif
        for(int page=last+1;page<=playbackLast;++page)add(page);
        for(int pad=0;pad<16;++pad)addCue(active+pad);
        // A cue near the end can wrap straight into Repeat One. Keep the
        // start resident too, so the repeat itself does not introduce a gap.
        for(int page=0;page<4;++page)add(page);
        for(int pad=16;pad<160&&count<pageSlots;++pad)addCue((active+pad)%160);
        for(int i=0;i<count&&!stopping.load()&&!readFailed.load();++i){
            if(jumpRange.load()!=jump||cueHintsRevision.load()!=hints)break;
            const auto latest=requestedRange.load();
            if(latest!=request){
                const int nowFirst=(int)(latest>>32),nowLast=(int)(latest&0xffffffffu);
                if((!hasWarmBatch&&jumpFirst<0)||nowFirst<first||nowLast>last+4||!resident(nowFirst,nowLast))break;
            }
            load(wanted[(size_t)i],wanted,count);
            if(i+1==warmEnd)confirmWarmBatch();
        }
        juce::Thread::sleep(2);
    }
}
