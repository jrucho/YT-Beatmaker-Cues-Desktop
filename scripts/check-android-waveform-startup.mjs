// Real Android WebView, AAC decoding and touch input, isolated test APK only.
// Use Beatmaker-Cue-QA-180s or Beatmaker-Cue-QA-480s (continuous synthetic beats).
// --cold: require a first load with no prepared cache.
// --prepared: verify a previously scanned/imported song has its full waveform.
import assert from 'node:assert/strict';
import {connectAndroidWebView,delay} from './android-webview.mjs';

const title=process.argv.find(arg=>arg.startsWith('--track='))?.slice(8)??'Beatmaker-Cue-QA-180s';
const baseline=process.argv.includes('--baseline');
const dice=process.argv.includes('--dice');
const cold=process.argv.includes('--cold');
const prepared=process.argv.includes('--prepared');
assert(process.env.ANDROID_SERIAL,'Select the test device in ANDROID_SERIAL');
assert(/\.(dice109test|latencyprobe)$/.test(process.env.ANDROID_APPLICATION_ID??''),
  'Set ANDROID_APPLICATION_ID to a separate test app, not the installed library');
const {application,evaluate,platform,snapshot,padPoint,motion,close}=await connectAndroidWebView();
const wait=async(fn,ms=16000)=>{
  const began=performance.now();
  for(;;){
    const result=await fn();
    if(result)return result;
    if(performance.now()-began>ms)throw Error('Waiting for Android cue startup timed out');
    await delay(15);
  }
};
try{
  const test=await evaluate(`window.__startupRequest=(async()=>{
    const stores=__pluginStores,tracks=await __pluginInvoke('localMedia');
    const track=tracks.findLast(t=>t.title===${JSON.stringify(title)});
    if(!track)return null;
    await stores.player.getState().newEmptyTrack();
    stores.player.setState({repeat:'one',autoRadio:false});
    stores.player.getState().setVolume(.18);
    document.querySelector('a[href="/cues"]')?.click();
    const cues=stores.cues.getState(),pads=Array.from({length:16},(_,index)=>(.82+index*.137)%1*track.duration);
    cues.setBank('J');cues.setTrack(track.id);
    if(${dice})cues.clearBank();
    else pads.forEach((position,n)=>cues.setCue(n+1,position));
    window.__startupSamples={start:performance.now(),peaks:null,complete:null,unscannedBlocks:0,firstAudio:null,firstPaint:null,trackId:track.id};
    const log=window.__startupSamples;
    const time=()=>Math.round(performance.now()-log.start);
    const countPeaks=wave=>(wave?.peaks??[]).filter(value=>value>.001).length;
    const inspect=wave=>{
      if(!wave.ready||wave.trackId!==track.id||!wave.peaks?.length)return;
      const count=countPeaks(wave);
      if(!log.peaks&&count>0)log.peaks={ms:time(),count,progress:wave.progress};
      if(!log.complete&&wave.progress===1)log.complete={ms:time(),count};
      // The old preview repeated one amplitude across each broad tile.
      // Real opening PCM can cover a few bins, but will not produce these
      // repeated values in the unscanned portion of these AAC fixtures.
      const beyondScan=Math.ceil(wave.progress*wave.peaks.length)+4;
      let run=0;
      for(let i=beyondScan;i<wave.peaks.length;i++){
        run=wave.peaks[i]>.001&&wave.peaks[i]===wave.peaks[i-1]?run+1:0;
        log.unscannedBlocks=Math.max(log.unscannedBlocks,run);
      }
    };
    const onOpening=event=>{
      const wave=event.detail;
      if(wave.trackId!==track.id)return;
      const count=countPeaks(wave);
      log.opening={ms:time(),count,progress:wave.progress};
      inspect(wave);
      window.removeEventListener('plugin-song-waveform',onOpening);
    };
    window.__stopStartupObserver?.();
    window.addEventListener('plugin-song-waveform',onOpening);
    window.__stopStartupObserver=()=>window.removeEventListener('plugin-song-waveform',onOpening);
    const observe=async()=>{
      try {
        const wave=await __pluginInvoke('waveform',{trackId:track.id});
        inspect(wave);
        const canvas=document.querySelector('.cue-waveform canvas');
        if(!log.firstPaint&&canvas&&canvas.parentElement.dataset.waveformTrack===track.id&&
          canvas.getContext('2d')?.getImageData(0,Math.floor(canvas.height*.32),canvas.width,1)
          .data.some((alpha,i)=>i%4===3&&alpha>0))log.firstPaint={ms:time()};
        const state=await __pluginInvoke('audio',{cmd:'snapshot'});
        if(!log.firstAudio&&state.trackId===track.id&&state.ready&&state.playing&&state.position>0){
          const ms=time(),current=await __pluginInvoke('waveform',{trackId:track.id});
          const diagnostics=await __pluginInvoke('loadDiagnostics');
          log.firstAudio={ms,overviewProgress:current.progress,nonzero:countPeaks(current),
            readyCueHeads:diagnostics.readyCueHeads,cacheBytes:diagnostics.pcmCacheBytes,
            requestToFirstRenderMs:diagnostics.requestToFirstRenderMs};
          if(!log.peaks&&log.firstAudio.nonzero>0)log.peaks={ms,count:log.firstAudio.nonzero,progress:current.progress};
        }
      }catch{}finally{
        if(!log.complete||!log.firstAudio||!log.firstPaint)setTimeout(()=>{if(window.__startupSamples===log)void observe();},22);
      }
    };
    stores.player.getState().playList([track],0);
    void observe();
    return {id:track.id,pads};
  })()`);
  assert(test,'Import a new offline AAC fixture before running this test');
  const point=await wait(()=>padPoint(1).catch(()=>null));
  await wait(()=>evaluate(`window.__startupSamples.firstAudio`));
  let diceRoll;
  if(dice){
    await wait(()=>evaluate(`(() => {
      const button=[...document.querySelectorAll('.cue-random')].find(el=>el.getClientRects().length);
      if(!button||button.disabled)return false;
      __startupSamples.rollStart=performance.now();
      button.click();
      return true;
    })()`));
    diceRoll=await wait(()=>evaluate(`(() => {
      const cues=__pluginStores.cues.getState().cues;
      if(Object.keys(cues).length!==16)return null;
      return {atMs:Math.round(__startupSamples.rollStart-__startupSamples.start),ms:Math.round(performance.now()-__startupSamples.rollStart),
        progress:Number(document.querySelector('.cue-waveform')?.dataset.waveformProgress??-1),target:cues[16]};
    })()`),30000);
  }
  const pad=dice?16:1, target=dice?diceRoll.target:test.pads[0], hitPoint=dice?await padPoint(pad):point;
  const before=await platform(),beforeCache=await evaluate(`__pluginInvoke('loadDiagnostics')`);
  assert.equal(beforeCache.sampleStorage,'paged');
  const atTap=await evaluate(`(() => {
    const waveform=document.querySelector('.cue-waveform');
    return {ms:Math.round(performance.now()-__startupSamples.start),progress:Number(waveform?.dataset.waveformProgress??-1),
      pad:__pluginStores.cues.getState().cues[${pad}]};
  })()`);
  assert.equal(atTap.pad,target,'The cue is not mapped to the test pad');
  motion('DOWN',hitPoint);
  let rendered,after;
  try{
    rendered=await wait(async()=>{
      const state=await snapshot();
      return state.ready&&state.playing&&!state.buffering&&state.trackId===test.id&&state.position>target&&state.position<target+2&&state;
    },5000);
    after=await platform();
  }finally{motion('UP',hitPoint);}
  const atRender=await evaluate(`Number(document.querySelector('.cue-waveform')?.dataset.waveformProgress??-1)`);
  const afterCache=await evaluate(`__pluginInvoke('loadDiagnostics')`);
  await wait(()=>evaluate(`window.__startupSamples.firstPaint`));
  await wait(()=>evaluate(`window.__startupSamples.complete`),90000);
  await wait(()=>evaluate(`Number(document.querySelector('.cue-waveform')?.dataset.waveformProgress)===1`));
  const report={application,title,cold,prepared,...(await evaluate(`window.__startupSamples`)),diceRoll,firstHit:{
    atTap,progressAtRender:atRender,position:rendered.position,cacheMisses:afterCache.cacheMisses-beforeCache.cacheMisses,
    nativeMs:after.fastCommandsRendered>before.fastCommandsRendered?after.lastFastCommandToRenderMs:null,
    nativeAccepted:after.fastCommandsAccepted>before.fastCommandsAccepted,
  }};
  console.log(JSON.stringify(report,null,2));
  if(!baseline){
    assert(report.firstAudio.nonzero>0&&report.opening?.count>0,'Native audio started without publishing real waveform peaks');
    assert(report.firstPaint.ms-report.firstAudio.ms<=450,'The WebView did not paint the waveform when playback started');
    assert(report.unscannedBlocks<8,'The waveform stretched a preview peak over unscanned audio');
    assert(report.complete.count>900,'The final waveform was missing audio present throughout the fixture');
    assert(report.complete.ms-report.firstAudio.ms<=3000,'The full waveform did not arrive promptly');
    if(cold)assert(report.peaks.progress<1,'Expected a cold load with no ready waveform');
    if(prepared)assert.equal(report.opening.progress,1,'A prepared overview was not ready at playback');
    if(dice)assert(diceRoll.ms<1500,'The first dice roll was slow');
    else assert.equal(report.firstAudio.readyCueHeads,16,'The saved cue bank was not fully buffered at playback startup');
    assert.equal(report.firstAudio.cacheBytes,16*1024*1024,'The stereo PCM cache size changed');
    assert(report.firstHit.nativeAccepted&&report.firstHit.nativeMs!=null&&report.firstHit.nativeMs<350,'First cue was not rendered promptly by the native pad path');
    assert.equal(report.firstHit.cacheMisses,0,'First cue interrupted playback while loading');
  }
}finally{
  try{await evaluate(`window.__stopStartupObserver?.();window.__startupRequest=null;window.__startupSamples=null;__pluginStores.player.getState().status==="playing"&&__pluginStores.player.getState().toggle();`);}catch{}
  close();
}
