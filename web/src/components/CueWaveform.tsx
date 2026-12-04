import {useEffect,useRef,useState} from 'react';
import {useCueStore} from '../mobile/cueStore';
import {beatmakerMedia,selectCurrent,usePlayer} from '../player/player';
import {usePadSamples} from '../mobile/padSamples';
import {playerShortcutsEnabled} from '../native/host';
import {useAppearance} from '../stores/appearance';
import {beginEditGesture,endEditGesture} from '../mobile/editHistory';
import {hasPadLooper,usePadLoopers} from '../mobile/padLoopers';
import {usePlaybackFrame} from '../player/usePlaybackFrame';
import {rememberWaveform} from '../mobile/waveforms';

interface WaveformData {peaks:number[];progress:number;trackId?:string;ready?:boolean}
interface NativeWaveformData extends WaveformData {duration:number}

/** Native audio peaks, built off the audio callback; markers edit the current bank. */
export function CueWaveform({padCount=16}:{padCount?:number}){
  const track=usePlayer(selectCurrent),duration=usePlayer(s=>s.duration);
  const cues=useCueStore(s=>s.cues),bank=useCueStore(s=>s.bank);
  const samples=usePadSamples(s=>s.samples);
  usePadLoopers(s=>s.revision);
  const accent=useAppearance(s=>s.accent);
  const root=useRef<HTMLDivElement>(null),canvas=useRef<HTMLCanvasElement>(null);
  const playhead=useRef<HTMLSpanElement>(null);
  const [data,setData]=useState<WaveformData>({peaks:[],progress:0});
  const invoke=(window as unknown as {__pluginInvoke?: (name:string,request?:{trackId:string})=>Promise<NativeWaveformData>}).__pluginInvoke;
  const visible=true;
  const android=(window as Window & {__pluginPlatform?:string}).__pluginPlatform==='android';
  const displayed=data.trackId===track?.id?data:undefined;
  usePlaybackFrame(seconds=>{if(playhead.current)playhead.current.style.transform=`translate3d(${duration>0?Math.min(100,Math.max(0,seconds/duration*100)):0}%,0,0)`;},!!invoke&&visible);
  useEffect(()=>{
    setData({peaks:[],progress:0});if(!invoke||!visible||!track)return;
    let disposed=false,busy=false,finished=false,visiblePeaks=false;
    let timer:ReturnType<typeof setTimeout>;
    const media=beatmakerMedia();
    const ready=()=>{const state=usePlayer.getState();return selectCurrent(state)?.id===track.id&&(android||state.status!=='loading'&&media.readyState>0);};
    const accept=(value:NativeWaveformData)=>{
      if(disposed||!ready()||value.ready===false||value.trackId!==track.id||!Array.isArray(value.peaks)||!value.peaks.length)return;
      visiblePeaks||=value.peaks.some(peak=>peak>0);
      setData(current=>current.trackId===value.trackId&&current.progress>value.progress?current:value);
      if(android)rememberWaveform({trackId:track.id,bank:'',pad:0,duration:usePlayer.getState().duration},value);
      if(value.progress>=1){finished=true;clearTimeout(timer);}
    };
    const poll=async()=>{
      if(busy||finished||disposed)return;
      clearTimeout(timer);
      busy=true;
      try{
        if(!document.hidden&&ready())accept(await invoke('waveform',{trackId:track.id}));
      }catch{}finally{
        busy=false;
        if(!finished&&!disposed)timer=setTimeout(poll,android?(visiblePeaks?200:media.readyState>0?40:120):250);
      }
    };
    void poll();
    const unsubscribe=usePlayer.subscribe((state,previous)=>{if(state.status!==previous.status||state.duration!==previous.duration)void poll();});
    const wake=()=>{void poll();};
    const opening=(event:Event)=>accept((event as CustomEvent<NativeWaveformData>).detail);
    if(android){
      media.addEventListener('loadedmetadata',wake);document.addEventListener('visibilitychange',wake);
      window.addEventListener('plugin-song-waveform',opening);
    }
    return()=>{
      disposed=true;clearTimeout(timer);unsubscribe();
      if(android){
        media.removeEventListener('loadedmetadata',wake);document.removeEventListener('visibilitychange',wake);
        window.removeEventListener('plugin-song-waveform',opening);
      }
    };
  },[track?.id,visible,invoke,android]);
  useEffect(()=>{
    const node=canvas.current;if(!node)return;
    const draw=()=>{
      const width=node.clientWidth,height=node.clientHeight,scale=devicePixelRatio||1;
      node.width=Math.max(1,Math.round(width*scale));node.height=Math.max(1,Math.round(height*scale));
      const context=node.getContext('2d');if(!context)return;context.scale(scale,scale);
      context.fillStyle=getComputedStyle(node).getPropertyValue('--accent')||'#c3ec52';
      const incomplete=android&&(!displayed||displayed.progress<1);
      if(incomplete){
        context.globalAlpha=.2;
        context.fillRect(0,(height-1)/2,width,1);
        context.globalAlpha=1;
      }
      if(!displayed)return;
      const peaks=displayed.peaks;
      const peak=Math.max(.01,...peaks);
      peaks.forEach((value,index)=>{
        if(incomplete&&value<=0)return;
        const h=Math.max(1,Math.min(1,value/peak)*(height-12));
        context.fillRect(index*width/peaks.length,(height-h)/2,Math.max(1,width/peaks.length-1),h);
      });
    };
    draw();const observer=new ResizeObserver(draw);observer.observe(node);return()=>observer.disconnect();
  },[displayed,visible,accent,android]);
  if(!invoke||!visible)return null;
  const timeAt=(clientX:number)=>{const bounds=root.current!.getBoundingClientRect();return Math.max(0,Math.min(duration,(clientX-bounds.left)/bounds.width*duration));};
  return <div ref={root} className="cue-waveform" data-waveform-progress={displayed?.progress??0} data-peak-count={displayed?.peaks.length??0} data-waveform-track={displayed?.trackId??''} aria-label="Song waveform" onPointerDown={event=>{if(event.button===0&&duration>0){const time=timeAt(event.clientX);if(event.metaKey||event.ctrlKey||event.shiftKey)useCueStore.getState().setNextCue(time);else usePlayer.getState().seek(time);}}} onDoubleClick={event=>{if(duration>0)useCueStore.getState().setNextCue(timeAt(event.clientX));}}>
    <canvas ref={canvas} aria-hidden="true"/>
    <span ref={playhead} className="cue-wave-playhead" hidden={duration<=0} aria-hidden="true"/>
    {duration>0&&Object.entries(cues).filter(([number])=>Number(number)<=padCount&&!samples[`${bank}:${number}`]&&!hasPadLooper(bank,Number(number),track?.id??null)).map(([number,time])=><button key={number} type="button" role="slider" aria-label={`Move cue ${bank}${number}`} aria-valuemin={0} aria-valuemax={duration} aria-valuenow={time} className="cue-wave-marker" style={{left:`${time/duration*100}%`}}
      onPointerDown={event=>{event.stopPropagation();event.currentTarget.setPointerCapture(event.pointerId);beginEditGesture(`cue:${track?.id}:${bank}:${number}`);}}
      onPointerMove={event=>{if(event.currentTarget.hasPointerCapture(event.pointerId))useCueStore.getState().setCue(Number(number),timeAt(event.clientX));}}
      onPointerUp={event=>{if(event.currentTarget.hasPointerCapture(event.pointerId))event.currentTarget.releasePointerCapture(event.pointerId);endEditGesture();}}
      onPointerCancel={endEditGesture}
      onDoubleClick={event=>{event.stopPropagation();useCueStore.getState().clearCue(Number(number));}}
      onKeyDown={event=>{if(playerShortcutsEnabled()&&(event.key==='ArrowLeft'||event.key==='ArrowRight')){event.preventDefault();event.stopPropagation();useCueStore.getState().setCue(Number(number),Math.max(0,Math.min(duration,time+(event.key==='ArrowLeft'?-1:1)*(event.shiftKey ? 0.1 : 0.01))));}}}
    />)}
  </div>;
}
