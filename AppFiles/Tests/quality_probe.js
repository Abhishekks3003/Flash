// Fixture-based cross-world metadata and network response checks. No browser.
const vm=require('node:vm'),fs=require('node:fs'),assert=require('node:assert/strict');
const source=name=>fs.readFileSync(__dirname+'/../../extension/'+name+'.js','utf8');
const id='abcdefghijk',url='https://www.youtube.com/watch?v='+id;
const levels=[144,240,360,480,720,1080,1440,2160];
const track=(itag,mimeType,contentLength)=>({itag,mimeType,contentLength,
  url:'https://test.googlevideo.com/videoplayback?id=abc&itag='+itag});
const audio=track(140,'audio/mp4',2000000);
const items=levels.map((height,i)=>({...track(200+i,'video/mp4',10000000+i),width:Math.round(height*16/9),height}));
const player={getVideoData:()=>({video_id:id}),classList:{contains:()=>false},
  getPlayerResponse:()=>({videoDetails:{videoId:id},streamingData:{adaptiveFormats:[audio,...items]}})};
const events=new EventTarget(),video={closest:()=>null};
events.querySelectorAll=()=>[player];
const context=vm.createContext({document:events,window:{},URL,CustomEvent,isYoutube:true,youtubeUrl:()=>url});
vm.runInContext(source('youtube-quality'),context);
const script=source('player');
const read=vm.runInContext(script.slice(script.indexOf('function validSize('),script.indexOf('// Read just the manifest'))+
  script.slice(script.indexOf('function youtubeLevels('),script.indexOf('// Content-Length on a 206'))+'\nyoutubeLevels',context);
const times=[];
let candidates;
for(let i=0;i<101;i++){
  candidates=[];
  const formats=new Map(),t=performance.now();
  const found=read(video,url,formats,candidates);
  times.push(performance.now()-t);
  assert.deepEqual([...found],levels);
  assert.equal(formats.get(1080).bytes,12000005);
}
assert.equal(read(video,url+'x',new Map(),[]).size,0);
const cold=times.shift();
times.sort((a,b)=>a-b);
console.log('PASS 8 quality labels + estimated sizes, stale ID rejected. Fixture ms cold',cold.toFixed(2),'p95',times[94].toFixed(2));
let observe,receive;
const noop={addListener(){}};
const chrome={tabs:{onRemoved:noop},runtime:{id:'flash',onMessage:{addListener:f=>receive=f},onStartup:noop},
  downloads:{onDeterminingFilename:noop},webRequest:{onHeadersReceived:{addListener:f=>observe=f}}};
vm.runInNewContext(source('worker'),{chrome,URL,TextEncoder});
const sender={id:'flash',tab:{id:3},frameId:0,documentId:'doc',url};
function record(t,documentId='doc'){
  observe({tabId:3,frameId:0,documentId,url:t.url,statusCode:206,method:'GET',type:'xmlhttprequest',
    responseHeaders:[{name:'Content-Type',value:t.mimeType},{name:'Content-Range',value:'bytes 0-999/'+t.contentLength}]});
}
function matched(){
  let result;
  receive({action:'flash-renditions',candidates},sender,r=>result=[...r]);
  return result;
}
record(items[5]);record(audio,'unrelated');
assert.deepEqual(matched(),[]);
record(audio);assert.deepEqual(matched(),[5]);
record({...items[3],url:items[3].url+'&range=0-999'});
assert.deepEqual(matched(),[5]);
console.log('PASS audio + video response matching, fragment and other document exclusions');

async function playlistCheck(){
  const origin='https://www.hotstar.com';
  const location=new URL(origin+'/in/sports/highlights/watch?session=ignored');
  const player=new EventTarget();
  player.currentSrc='blob:'+origin+'/playing';
  player.querySelectorAll=()=>[];
  player.getAttribute=()=>null;
  const idle={currentSrc:'blob:preview',paused:true,isConnected:true};
  const frame={...sender,url:origin+'/in/home',documentId:'sports'};
  const cdn='https://media.example/sports/clip/';
  const master=cdn+'master.m3u8?start=10';
  const request=msg=>new Promise(resolve=>receive(msg,frame,resolve));
  const scope={URL,location,CustomEvent,overlays:new Map([[idle,{}]]),isPhoto:()=>false,
    isHotstar:true,isYoutube:false,isInstagram:false,youtubeUrl:()=>'',document:{querySelectorAll:()=>[player,idle]},
    performance:{now:()=>20000,timeOrigin:Date.now()-20000,getEntriesByName:()=>[]},
    chrome:{runtime:{sendMessage:request}}};
  const api=vm.runInNewContext(script.slice(script.indexOf('const protectedVideos='),script.indexOf('// Read only full MP4'))+
    '\n({rememberResource,genericRequest,observedSource,source,mediaStarted,protectedVideos})',scope);
  const get=()=>api.observedSource(player,player.currentSrc,api.genericRequest(player,player.currentSrc));
  api.mediaStarted.set(player,15000);
  assert.equal((await get()).url,'');
  record({url:master,mimeType:'application/octet-stream'},frame.documentId);
  record({url:cdn+'audio.m3u8',mimeType:'application/vnd.apple.mpegurl'},frame.documentId);
  record({url:cdn+'ads/master.m3u8',mimeType:'application/vnd.apple.mpegurl'},frame.documentId);
  api.rememberResource({name:cdn+'1080/001.ts',startTime:15100});
  assert.equal((await get()).url,'');
  api.rememberResource({name:cdn+'1080/002.ts',startTime:17000});
  const match=await get();
  assert.equal(match.url,master);
  let payload;
  chrome.runtime.connectNative=()=>{
    let respond;
    return {onDisconnect:noop,onMessage:{addListener:f=>respond=f},disconnect(){},
      postMessage({hex}){payload=Buffer.from(hex,'hex').toString();respond({ok:true});}};
  };
  await request({...match,size:'1920x1080',title:'Highlights'});
  assert.equal(payload,'PICK\n1920x1080\nMEDIA\n'+master+'\n'+origin+'/\nTITLE=Highlights\nPAGE='+origin+location.pathname);
  api.rememberResource({name:master,startTime:500});
  api.rememberResource({name:cdn+'1080/variant.m3u8',startTime:16000});
  assert.equal((await get()).url,master);
  idle.paused=false;
  assert.equal((await get()).url,'');
  idle.paused=true;
  api.protectedVideos.add(player);
  assert.equal(api.source(player),'');
  console.log('PASS active TS playlist, 1080p bridge handoff, watch route, idle preview and protected video');
}

// Drive the actual menu code with synthetic player metadata, then check the
// message to the desktop. A fresh desktop probe must not block this path.
async function menuCheck(){
  const rows=[],state={menuRevision:1},menu={hidden:false,append:()=>{}};
  let probes=0,packet;
  const status={remove(){}};
  const button=()=>({dataset:{},style:{},querySelector:()=>({}),remove(){}});
  Object.assign(context,{state,menu,performance,source:()=>url,location:{href:url},isInstagram:false,
    genericRequest:()=>null,storyViewer:()=>false,displayBytes:String,
    option:label=>{rows.push(label);return button();},
    desktopQualities:async()=>{probes++;return {sizes:[]};},
    chrome:{runtime:{sendMessage:async()=>[5]}}});
  events.createElement=button;
  const load=vm.runInContext(script.slice(script.indexOf('let playerSnapshot;'),script.indexOf('  if(isYoutube){',script.indexOf('let playerSnapshot;')))+
    script.slice(script.indexOf('async function loadOptions('),script.indexOf('  overlays.set(video,state)'))+'\nloadOptions',context);
  context.video=video;
  const start=performance.now();
  const ready=load(url,1,status,button());
  assert.deepEqual(rows,[...levels].reverse().map(h=>h+'p'));
  const elapsed=performance.now()-start;
  await ready;
  assert.equal(probes,0);
  chrome.runtime.sendNativeMessage=(_,data,reply)=>{
    packet=Buffer.from(data.hex,'hex').toString();reply({ok:true});
  };
  receive({url,size:'0x720',levels:state.playerLevels,title:'Clip'},sender,()=>{});
  assert.equal(packet,'PICK\n0x720\n'+url+'\nLEVELS='+[...levels].reverse().join(',')+'\nTITLE=Clip');
  console.log('PASS menu fixture: 8 synchronous rows, 0 desktop lookups, 720p + list sent, ms',elapsed.toFixed(2));
}
menuCheck().then(playlistCheck).catch(e=>{console.error(e);process.exitCode=1;});
