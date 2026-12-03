// Real Android WebView/MediaCodec regression. Use an isolated test APK with
// a long, imported AAC track that has transients throughout (no network).
import assert from 'node:assert/strict';
import {connectAndroidWebView,delay} from './android-webview.mjs';

const title=process.argv.find(arg=>arg.startsWith('--track='))?.slice(8)??'Beatmaker-Cue-QA-180s';
const baseline=process.argv.includes('--baseline');
const cold=process.argv.includes('--cold');
assert(/\.(dice109test|latencyprobe)$/.test(process.env.ANDROID_APPLICATION_ID??''),
  'Set ANDROID_APPLICATION_ID to an isolated test app, not the installed library');
const {application,evaluate,platform,snapshot,padPoint,motion,close}=await connectAndroidWebView();
const native=()=>evaluate('__pluginInvoke("loadDiagnostics")');
const wait=async(fn,timeout=90000)=>{
  const start=performance.now();
  for(;;){const value=await fn();if(value)return value;if(performance.now()-start>timeout)throw Error('Waiting for native cue audio timed out');await delay(12);}
};
try{
  const loaded=await evaluate(`(async()=>{
    const tracks=await __pluginInvoke('localMedia'),track=tracks.findLast(track=>track.title===${JSON.stringify(title)});
    if(!track)return tracks.map(track=>track.title);
    const player=__pluginStores.player.getState();
    if(player.queue[player.index]?.id===track.id)await player.newEmptyTrack();
    __pluginStores.player.setState({repeat:'one',autoRadio:false});
    document.querySelector('a[href="/cues"]')?.click();
    __pluginStores.cues.getState().setBank('A');
    __pluginStores.player.getState().playList([track],0);
    return true;
  })()`);
  assert.equal(loaded,true,'Import the offline AAC fixture first');
  await wait(async()=>{const s=await snapshot();return s.ready&&s.playing&&s.duration>=175&&s;});
  assert.equal((await native()).sampleStorage,'paged','Fixture must use the streamed AAC path');
  await evaluate(`__pluginStores.cues.getState().clearBank();true`);
  const waveformReady=()=>evaluate('document.querySelector(".cue-waveform")?.dataset.waveformProgress==="1"');
  if(!cold)await wait(waveformReady);
  const chooseRandomPadButton=()=>{
    const button=[...document.querySelectorAll('.cue-random')].find(button=>button.getClientRects().length);
    return button;
  };
  await wait(()=>evaluate(`!(${chooseRandomPadButton})()?.disabled&&!!(${chooseRandomPadButton})()`));
  const rolls=[];
  for(let round=0;round<3;round++){
    await evaluate(`window.__qaDiceStart=performance.now();window.__qaOldBank=JSON.stringify(__pluginStores.cues.getState().cues);(${chooseRandomPadButton})().click();true`);
    const during=[];
    const rolled=await wait(()=>evaluate(`(async()=>{
      const c=__pluginStores.cues.getState().cues;
      if(Object.keys(c).length!==16||JSON.stringify(c)===window.__qaOldBank)return null;
      return {rollMs:performance.now()-window.__qaDiceStart,cues:c};
    })()`));
    const state=await snapshot(), d=await native();
    assert(state.playing&&(baseline||!state.buffering),'Using the dice must not stop playback');
    // Perform the furthest cue first, while the ordinary short playback
    // window is nowhere near it. One touch-down, no test wait for prefetch.
    for(const pad of [16,1,10,5]){
      const point=await padPoint(pad),target=rolled.cues[pad],before=await platform(),start=performance.now();
      motion('DOWN',point);
      try {
        const played=await wait(async()=>{
          const s=await snapshot();
          return s.playing&&!s.buffering&&s.position>target+.001&&s.position<target+1.5&&s;
        },15000);
        const after=await platform();
        assert(after.fastCommandsAccepted>before.fastCommandsAccepted,'The native touch did not queue a pad command');
        during.push({pad,target,hostObservedMs:Math.round(performance.now()-start),
          inputToRenderMs:after.lastFastCommandToRenderMs,playhead:played.position,cacheMisses:(await native()).cacheMisses-d.cacheMisses});
      }finally{motion('UP',point);}
    }
    rolls.push({round:round+1,rollMs:Math.round(rolled.rollMs),during});
  }
  console.log(JSON.stringify({application,title,cold,rolls},null,2));
  if(!baseline){
    assert(rolls.every(roll=>roll.during.every(hit=>hit.cacheMisses===0)),
      'Randomized pads must render without waiting for new PCM on the first hit');
  }
}finally{
  try{await evaluate('__pluginInvoke("audio",{cmd:"pause"})');}catch{}
  close();
}
