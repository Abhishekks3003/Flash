const fs=require('node:fs'),vm=require('node:vm'),assert=require('node:assert/strict');
const source=fs.readFileSync(__dirname+'/../../extension/player.js','utf8');
const extract=vm.runInNewContext(source.slice(source.indexOf('function declaredMedia('),
  source.indexOf('function genericSource('))+'\ndeclaredMedia',{URL});
const el=attrs=>({getAttribute:key=>attrs[key]??null});
const base='https://local.example/watch';
const media={...el({'data-audio-src':'/music.m4a','data-audio-bitrate':'128000'}),
  currentSrc:base+'.mp4',querySelectorAll:()=>[el({src:'/720.mp4',label:'720p'}),
  el({src:'file:///video.mp4'}),el({src:'/stream.m3u8'}),el({'data-src':'/480.webm',res:'480'})]};
const doc={querySelectorAll:()=>[{textContent:JSON.stringify([
  {'@type':'VideoObject',contentUrl:base+'.mp4',height:1080,width:1920,
   encoding:[{contentUrl:'/low.mp4',height:240},{contentUrl:'/secret.mp4',drm:true}]},
  {'@type':'VideoObject',contentUrl:'/ad.mp4'}])}]};
const tracks=Array.from(extract(media,base,doc));
assert.deepEqual(tracks.map(t=>t.quality),['1080p','720p','480p','240p','128 kbps']);
assert.equal(tracks[4].url,'https://local.example/music.m4a');
assert.equal(extract({...media,mediaKeys:{}},base,doc).length,0);
assert.equal(extract({...media,srcObject:{}},base,doc).length,0);
console.log('PASS declared sources, linked audio, quality order, unrelated ad and protected player exclusions');
