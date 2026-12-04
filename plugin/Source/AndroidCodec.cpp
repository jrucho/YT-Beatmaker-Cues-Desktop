#include "AndroidCodec.h"
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>
#include <fcntl.h>
#include <unistd.h>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>
#include <stdexcept>

namespace {
struct BeatmakerAacDecoder;
extern "C" BeatmakerAacDecoder* beatmaker_aac_open(const char*,uint32_t,size_t,uint64_t,const uint8_t*,size_t);
extern "C" int64_t beatmaker_aac_next(BeatmakerAacDecoder*,float*);
extern "C" bool beatmaker_aac_seek(BeatmakerAacDecoder*,int64_t);
extern "C" void beatmaker_aac_close(BeatmakerAacDecoder*);

// Used only by the load/page workers. No codec access, allocation or seeking
// happens in the audio callback; PagedAudio remains the bounded PCM front end.
class AndroidStreamReader final : public juce::AudioFormatReader {
public:
    AndroidStreamReader() : AudioFormatReader(nullptr,"Android streaming audio") {
        usesFloatingPointData=true;bitsPerSample=32;
    }
    ~AndroidStreamReader() override {
        if(codec){if(started)AMediaCodec_stop(codec);AMediaCodec_delete(codec);}
        if(extractor)AMediaExtractor_delete(extractor);
        if(fd>=0)::close(fd);
    }
    bool open(const juce::File& file,juce::String& error,const std::function<bool()>& cancelled){
        fd=::open(file.getFullPathName().toRawUTF8(),O_RDONLY);
        extractor=AMediaExtractor_new();
        if(fd<0||!extractor||AMediaExtractor_setDataSourceFd(extractor,fd,0,file.getSize())!=AMEDIA_OK){error="Cannot inspect Android audio source";return false;}
        for(size_t i=0;i<AMediaExtractor_getTrackCount(extractor);++i){
            MediaFormat candidate(AMediaExtractor_getTrackFormat(extractor,i),AMediaFormat_delete);
            const char* type=nullptr;
            if(candidate&&AMediaFormat_getString(candidate.get(),AMEDIAFORMAT_KEY_MIME,&type)&&juce::String(type).startsWith("audio/")){
                if(AMediaExtractor_selectTrack(extractor,i)!=AMEDIA_OK)break;
                mime=type;
                format=std::move(candidate);
                break;
            }
        }
        if(!format){error="Android source has no supported audio decoder";return false;}
        int32_t rate=0,channels=0;
        AMediaFormat_getInt32(format.get(),AMEDIAFORMAT_KEY_SAMPLE_RATE,&rate);
        AMediaFormat_getInt32(format.get(),AMEDIAFORMAT_KEY_CHANNEL_COUNT,&channels);
        AMediaFormat_getInt64(format.get(),AMEDIAFORMAT_KEY_DURATION,&durationUs);
        sampleRate=rate;numChannels=(unsigned)channels;
        aac=mime=="audio/mp4a-latm";
        if(!validFormat()||durationUs<=0||durationUs>INT64_MAX/384000){error="Unsupported Android audio metadata";return false;}
        if(cancelled&&cancelled()){error="Android audio decoding cancelled";return false;}
        if(aac&&startLocalAac(file,cancelled))return true;
        if(!startMediaCodec(cancelled,false)){error="Cannot prime Android audio decoder";return false;}
        lengthInSamples=(juce::int64)std::llround(durationUs*sampleRate/1000000.0);
        return lengthInSamples>1;
    }
    bool usesMediaCodec() const {return codec!=nullptr;}
    bool readSamples(int* const* destinations,int destinationChannels,int destinationOffset,juce::int64 start,int count) override {
        if(readPcm(destinations,destinationChannels,destinationOffset,start,count))return true;
        if(!localAac)return false;
        // Some otherwise valid AAC streams use coding tools the in-process
        // LC decoder doesn't implement. Retry the entire range with MediaCodec.
        localAac.reset();
        return startMediaCodec({},true)&&readPcm(destinations,destinationChannels,destinationOffset,start,count);
    }
private:
    bool readPcm(int* const* destinations,int destinationChannels,int destinationOffset,juce::int64 start,int count){
        if(start!=readPosition&&!seek(start))return false;
        const auto deadline=juce::Time::getMillisecondCounterHiRes()+15000;
        int written=0;
        while(written<count){
            if(juce::Time::getMillisecondCounterHiRes()>deadline)return false;
            const auto position=start+written;
            const auto end=chunkStart+chunkFrames;
            if(position>=end){
                if(outputEnded){clear(destinations,destinationChannels,destinationOffset+written,count-written);break;}
                if(!(localAac?nextLocalChunk({}):nextChunk({})))return false;
                continue;
            }
            if(position<chunkStart){
                const int gap=(int)juce::jmin((juce::int64)(count-written),chunkStart-position);
                clear(destinations,destinationChannels,destinationOffset+written,gap);written+=gap;continue;
            }
            const int frames=(int)juce::jmin((juce::int64)(count-written),end-position);
            const auto offset=(size_t)(position-chunkStart);
            for(int channel=0;channel<destinationChannels;++channel){
                if(!destinations[channel])continue;
                auto* out=reinterpret_cast<float*>(destinations[channel])+destinationOffset+written;
                if(channel>=(int)numChannels){std::fill(out,out+frames,0.0f);continue;}
                if(localAac){
                    std::copy_n(localPcm.data()+channel*aacFrames+localPcmOffset+offset,frames,out);
                    continue;
                }
                for(int frame=0;frame<frames;++frame){
                    const auto sample=(offset+(size_t)frame)*numChannels+(unsigned)channel;
                    if(encoding==4){float value;std::memcpy(&value,chunk.data()+sample*4,4);out[frame]=value;}
                    else{int16_t value;std::memcpy(&value,chunk.data()+sample*2,2);out[frame]=(float)value/32768.0f;}
                }
            }
            written+=frames;
        }
        readPosition=start+count;return true;
    }
    using MediaFormat=std::unique_ptr<AMediaFormat,decltype(&AMediaFormat_delete)>;
    static constexpr int aacFrames=1024;
    bool validFormat() const{return sampleRate>=8000&&sampleRate<=384000&&numChannels>=1&&numChannels<=2;}
    static void clear(int* const* destinations,int channels,int offset,int count){
        for(int c=0;c<channels;++c)if(destinations[c])std::fill_n(reinterpret_cast<float*>(destinations[c])+offset,count,0.0f);
    }
    bool seek(juce::int64 frame){
        // AAC needs a little preroll to reconstruct its overlapping filterbank.
        if(localAac){
            if(!beatmaker_aac_seek(localAac.get(),juce::jmax((juce::int64)0,frame-2*aacFrames)))return false;
        }else{
            const auto time=(int64_t)juce::jmax(0.0,(frame/sampleRate-.05)*1000000.0);
            if(AMediaExtractor_seekTo(extractor,time,AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC)!=AMEDIA_OK||AMediaCodec_flush(codec)!=AMEDIA_OK)return false;
        }
        resetReadState(frame);
        return true;
    }
    void resetReadState(juce::int64 frame){
        inputEnded=false;outputEnded=false;chunk.clear();chunkFrames=0;chunkStart=0;
        nextFrame=-1;previousInputTime=-1;readPosition=frame;
    }
    bool startMediaCodec(const std::function<bool()>& cancelled,bool rewind){
        if(cancelled&&cancelled())return false;
        if(rewind&&AMediaExtractor_seekTo(extractor,0,AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC)!=AMEDIA_OK)return false;
        resetReadState(0);
        codec=AMediaCodec_createDecoderByType(mime.toRawUTF8());
        if(!codec)return false;
        AMediaFormat_setInt32(format.get(),"pcm-encoding",2);
        if(AMediaCodec_configure(codec,format.get(),nullptr,nullptr,0)!=AMEDIA_OK||AMediaCodec_start(codec)!=AMEDIA_OK)return false;
        started=true;
        return nextChunk(cancelled);
    }
    bool startLocalAac(const juce::File& file,const std::function<bool()>& cancelled){
        char header[8];
        if(pread(fd,header,sizeof(header),0)!=sizeof(header)||std::memcmp(header+4,"ftyp",4)!=0)return false;
        AMediaFormat_getInt32(format.get(),"encoder-delay",&encoderDelay);
        AMediaFormat_getInt32(format.get(),"encoder-padding",&encoderPadding);
        if(encoderDelay<0||encoderPadding<0||encoderDelay>4*aacFrames||encoderPadding>4*aacFrames)return false;
        const auto frames=(juce::int64)std::llround(durationUs*sampleRate/1000000.0);
        if(frames<=encoderDelay+encoderPadding||AMediaExtractor_getSampleTime(extractor)!=0)return false;
        // With gapless metadata, use the fast path only when the extractor
        // reports the full encoded duration, including complete priming and
        // padding packets. Otherwise let the platform handle the edit.
        if((encoderDelay!=0||encoderPadding!=0)&&frames%aacFrames!=0)return false;
        std::array<uint8_t,16384> packet{};
        const auto bytes=AMediaExtractor_readSampleData(extractor,packet.data(),packet.size());
        if(bytes<=0||(size_t)bytes>packet.size())return false;
        localAac.reset(beatmaker_aac_open(file.getFullPathName().toRawUTF8(),(uint32_t)sampleRate,numChannels,
                                         (uint64_t)frames,packet.data(),(size_t)bytes));
        if(!localAac)return false;
        lengthInSamples=frames;
        if(nextLocalChunk(cancelled)&&chunkFrames>0)return true;
        localAac.reset();lengthInSamples=0;
        return false;
    }
    bool nextLocalChunk(const std::function<bool()>& cancelled){
        const auto endOfAudio=lengthInSamples-encoderPadding;
        while(!outputEnded){
            if(cancelled&&cancelled())return false;
            const auto frame=(juce::int64)beatmaker_aac_next(localAac.get(),localPcm.data());
            if(frame==-1){
                // A slightly rounded tail duration is allowed, but a
                // prematurely terminated stream needs the platform fallback.
                if(nextFrame<0||nextFrame+aacFrames<endOfAudio)return false;
                outputEnded=true;
                break;
            }
            if(frame<0||frame>lengthInSamples||frame%aacFrames!=0||(nextFrame>=0&&frame!=nextFrame))return false;
            nextFrame=frame+aacFrames;
            const auto end=juce::jmin(frame+aacFrames,endOfAudio);
            const auto first=juce::jmax(frame,(juce::int64)encoderDelay);
            if(first>=end)continue;
            // MediaCodec keeps the timestamp of the first partially trimmed
            // packet. Keep saved cue seconds on that same timeline.
            chunkStart=first-encoderDelay%aacFrames;
            chunkFrames=end-first;
            localPcmOffset=(int)(first-frame);
            outputEnded=end==endOfAudio;
            return true;
        }
        chunkFrames=0;
        return true;
    }
    bool nextChunk(const std::function<bool()>& cancelled){
        const auto deadline=juce::Time::getMillisecondCounterHiRes()+15000;
        while(!outputEnded){
            if((cancelled&&cancelled())||juce::Time::getMillisecondCounterHiRes()>deadline)return false;
            for(int fed=0;fed<16&&!inputEnded;++fed){
                const auto index=AMediaCodec_dequeueInputBuffer(codec,0);
                if(index==AMEDIACODEC_INFO_TRY_AGAIN_LATER)break;
                if(index<0)return false;
                size_t capacity=0;auto* data=AMediaCodec_getInputBuffer(codec,(size_t)index,&capacity);
                if(!data||capacity==0)return false;
                const auto bytes=AMediaExtractor_readSampleData(extractor,data,capacity);
                media_status_t queued;
                if(bytes<0){inputEnded=true;queued=AMediaCodec_queueInputBuffer(codec,(size_t)index,0,0,0,AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);}
                else if((size_t)bytes<=capacity){
                    const auto time=juce::jmax((int64_t)0,AMediaExtractor_getSampleTime(extractor));
                    if(aac&&accessUnitFrames==0&&previousInputTime>=0){
                        const double frames=(time-previousInputTime)*sampleRate/1000000.0;
                        for(const int size:{480,512,960,1024,1920,2048,4096})if(std::abs(frames-size)<2.0){accessUnitFrames=size;break;}
                    }
                    previousInputTime=time;
                    queued=AMediaCodec_queueInputBuffer(codec,(size_t)index,0,(size_t)bytes,(uint64_t)time,0);AMediaExtractor_advance(extractor);
                }else return false;
                if(queued!=AMEDIA_OK)return false;
            }
            AMediaCodecBufferInfo info{};const auto index=AMediaCodec_dequeueOutputBuffer(codec,&info,10000);
            if(index==AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED){
                auto* format=AMediaCodec_getOutputFormat(codec);if(!format)return false;
                int32_t rate=(int32_t)sampleRate,channels=(int32_t)numChannels;
                AMediaFormat_getInt32(format,AMEDIAFORMAT_KEY_SAMPLE_RATE,&rate);AMediaFormat_getInt32(format,AMEDIAFORMAT_KEY_CHANNEL_COUNT,&channels);
                AMediaFormat_getInt32(format,"pcm-encoding",&encoding);AMediaFormat_delete(format);
                if(lengthInSamples>0&&(rate!=(int)sampleRate||channels!=(int)numChannels))return false;
                sampleRate=rate;numChannels=(unsigned)channels;
                if(!validFormat()||(encoding!=2&&encoding!=4))return false;
            }else if(index>=0){
                size_t capacity=0;const auto* data=AMediaCodec_getOutputBuffer(codec,(size_t)index,&capacity);
                outputEnded=(info.flags&AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM)!=0;
                if(info.size>0){
                    const auto stride=numChannels*(encoding==4?4u:2u);
                    if(!data||info.offset<0||(size_t)info.offset+(size_t)info.size>capacity||info.size>8*1024*1024||(size_t)info.size%stride){AMediaCodec_releaseOutputBuffer(codec,(size_t)index,false);return false;}
                    chunk.assign(data+info.offset,data+info.offset+info.size);
                    chunkFrames=(juce::int64)((size_t)info.size/stride);
                    // Android rounds AAC timestamps to microseconds. Snap seek
                    // starts back to the inferred access-unit grid so a codec
                    // timestamp rounding error cannot shift a page by a frame.
                    const double frameTime=info.presentationTimeUs*sampleRate/1000000.0;
                    const auto timestampFrame=accessUnitFrames>0?(juce::int64)std::llround(frameTime/accessUnitFrames)*accessUnitFrames:(juce::int64)std::llround(frameTime);
                    chunkStart=nextFrame>=0?nextFrame:timestampFrame;
                    nextFrame=chunkStart+chunkFrames;
                    AMediaCodec_releaseOutputBuffer(codec,(size_t)index,false);return true;
                }
                AMediaCodec_releaseOutputBuffer(codec,(size_t)index,false);
            }else if(index!=AMEDIACODEC_INFO_TRY_AGAIN_LATER&&index!=AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED)return false;
        }
        chunkFrames=0;chunkStart=nextFrame>=0?nextFrame:0;return true;
    }
    int fd=-1;AMediaExtractor* extractor=nullptr;AMediaCodec* codec=nullptr;
    MediaFormat format{nullptr,AMediaFormat_delete};
    juce::String mime;
    bool started=false,inputEnded=false,outputEnded=false;
    bool aac=false;int accessUnitFrames=0;int64_t previousInputTime=-1;
    int32_t encoding=2;int64_t durationUs=0;
    juce::int64 readPosition=0,chunkStart=0,chunkFrames=0,nextFrame=-1;
    std::vector<uint8_t> chunk;
    std::unique_ptr<BeatmakerAacDecoder,decltype(&beatmaker_aac_close)> localAac{nullptr,beatmaker_aac_close};
    std::array<float,2*aacFrames> localPcm{};
    int32_t encoderDelay=0,encoderPadding=0;
    int localPcmOffset=0;
};
}
std::unique_ptr<juce::AudioFormatReader> createAndroidAudioReader(const juce::File& input,juce::String& error,const std::function<bool()>& cancelled){
    auto reader=std::make_unique<AndroidStreamReader>();
    if(!reader->open(input,error,cancelled))return {};
    return reader;
}
bool isAndroidStreamReader(const juce::AudioFormatReader& reader){
    return dynamic_cast<const AndroidStreamReader*>(&reader)!=nullptr;
}
bool androidReaderUsesMediaCodec(const juce::AudioFormatReader& reader){
    const auto* stream=dynamic_cast<const AndroidStreamReader*>(&reader);
    return stream&&stream->usesMediaCodec();
}
#if JUCE_DEBUG
juce::var checkAndroidReaderPCM(const juce::File& encoded,const juce::File& pcm){
    juce::String error;auto reader=createAndroidAudioReader(encoded,error,{});
    juce::WavAudioFormat format;std::unique_ptr<juce::AudioFormatReader> reference(format.createReaderFor(pcm.createInputStream().release(),true));
    if(!reader||!reference)throw std::runtime_error(("PCM comparison: "+error).toStdString());
    if(reader->sampleRate!=reference->sampleRate||reader->numChannels!=reference->numChannels)throw std::runtime_error("PCM comparison format mismatch");
    juce::Array<juce::var> results;
    for(const auto start:{juce::int64(0),juce::int64(reader->sampleRate),reader->lengthInSamples/10,reader->lengthInSamples/2,reader->lengthInSamples*83/100,reader->lengthInSamples-(juce::int64)(reader->sampleRate*30),juce::int64(0)}){
        juce::AudioBuffer<float> actual((int)reader->numChannels,4096),expected((int)reader->numChannels,4096);
        if(!reader->read(&actual,0,4096,start,true,true)||!reference->read(&expected,0,4096,start,true,true))throw std::runtime_error("PCM comparison read failed");
        double maximum=0,squared=0,energy=0;
        for(int c=0;c<actual.getNumChannels();++c)for(int i=0;i<4096;++i){const double a=actual.getSample(c,i),b=expected.getSample(c,i),difference=a-b;maximum=juce::jmax(maximum,std::abs(difference));squared+=difference*difference;energy+=b*b;}
        int bestOffset=0;double bestError=squared;
        if(start>=16){juce::AudioBuffer<float> neighbours((int)reader->numChannels,4128);reference->read(&neighbours,0,4128,start-16,true,true);
            for(int shift=-16;shift<=16;++shift){double total=0;for(int c=0;c<actual.getNumChannels();++c)for(int i=0;i<4096;++i){const double difference=actual.getSample(c,i)-neighbours.getSample(c,i+16+shift);total+=difference*difference;}if(total<bestError){bestError=total;bestOffset=shift;}}
        }
        auto* row=new juce::DynamicObject;row->setProperty("frame",start);row->setProperty("maxError",maximum);row->setProperty("normalizedRms",std::sqrt(squared/juce::jmax(1e-12,energy)));row->setProperty("bestFrameOffset",bestOffset);row->setProperty("alignedRms",std::sqrt(bestError/juce::jmax(1e-12,energy)));row->setProperty("peak",actual.getMagnitude(0,4096));results.add(juce::var(row));
    }
    return juce::var(results);
}
#endif
