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
menuCheck().catch(e=>{console.error(e);process.exitCode=1;});
