function cleanName(value,limit=140){
  if(typeof value!=='string')return '';
  let text=value.normalize('NFC').replace(/[\u0000-\u001f\u007f\u202a-\u202e\u2066-\u2069<>:"/\\|?*]+/g,' ')
    .replace(/\s+/g,' ').trim().slice(0,limit).replace(/[\ud800-\udbff]$/,'').replace(/[. ]+$/,'');
  if(/^(?:con|prn|aux|nul|com[1-9]|lpt[1-9])(?:\.|$)/i.test(text))text='_'+text;
  return text;
}
function filePart(url){
  const part=url.pathname.split('/').pop() || '';
  try{return decodeURIComponent(part);}catch{return part;}
}
function usefulStem(name){
  return !!name && !/^(?:download|file|video|image|media|index|attachment|untitled|blob|[0-9a-f-]{24,}|\d{12,}|[\d_]{20,})$/i.test(name);
}
function fileName(value,extension){
  const title=cleanName(value,190);
  const stem=extension && title.toLowerCase().endsWith(extension.toLowerCase()) ?
    title.slice(0,-extension.length):title;
  return (cleanName(stem,Math.min(175,198-extension.length)) || 'Download')+extension;
}
function browserName(item,finalUrl){
  const original=item.filename.split(/[\\/]/).pop() || '';
  const ext=original.match(/(?:\.tar\.(?:gz|bz2|xz)|\.[a-z0-9]{1,15})$/i)?.[0] || '';
  const stem=ext?original.slice(0,-ext.length):original;
  // Preserve the filename provided by the browser or Content-Disposition.
  if(usefulStem(stem) && original.length<=198)return cleanName(original,198) || fileName(stem,ext);
  const urls=[finalUrl];
  try{urls.unshift(new URL(item.url));}catch{}
  for(const url of urls){
    for(const candidate of [url.searchParams.get('filename'),url.searchParams.get('file_name'),
        url.searchParams.get('response-content-disposition')?.match(/filename="?([^";]+)/i)?.[1],
        url.searchParams.get('file'),filePart(url)]){
      if(!candidate)continue;
      const base=candidate.split(/[\\/]/).pop();
      // Only infer common document/media extensions for an unnamed response.
      const suffix=ext || base.match(/\.(?:pdf|zip|7z|rar|tar\.gz|txt|png|jpe?g|webp|mp[34]|m4a|mov|webm|mkv)$/i)?.[0];
      if(!suffix || !base.toLowerCase().endsWith(suffix.toLowerCase()))continue;
      if(usefulStem(base.slice(0,-suffix.length)))return fileName(base,suffix);
    }
  }
  return fileName(stem || 'Download',ext);
}
function namedRequest(payload,title){
  const encode=new TextEncoder();
  const named=title && encode.encode(payload+'\nTITLE='+title);
  return named && named.length<=12000?named:encode.encode(payload);
}

chrome.runtime.onMessage.addListener((message,sender,reply)=>{
  if(!message?.list && !message?.title && sender.id===chrome.runtime.id && sender.tab &&
      sender.frameId>0 && !/^https?:\/\/(?:[\w-]+\.)?youtube\.com\/shorts\//i.test(sender.url) &&
      (message.kind || message.url?.startsWith('https://www.youtube.com/'))){
    chrome.tabs.sendMessage(sender.tab.id,{action:'dm-page-title'},{frameId:0})
      .catch(()=>null).then(title=>{
        if(!handleDownload({...message,title},sender,reply))reply({error:'Invalid media link'});
      });
    return true;
  }
  return handleDownload(message,sender,reply);
});
function handleDownload(message, sender, reply) {
  if (sender.id !== chrome.runtime.id || !sender.tab) return;
  const frame=/^about:(blank|srcdoc)/.test(sender.url)?sender.origin:sender.url;
  if(!/^https?:\/\//.test(frame))return;
  let url;
  try { url = new URL(message.url); } catch { return; }
  const frameHost=new URL(frame).hostname;
  const title=message.list?'':cleanName(message.title);
  const instagramPage = /^(www\.|m\.)?instagram\.com$/.test(frameHost);
  if(message.kind==='direct' || message.kind==='stream'){
    if(!['http:','https:'].includes(url.protocol) || url.username || url.password ||
       /["\\\r\n]/.test(url.href))return reply({error:'Invalid video link'});
    url.hash='';
    const stream=message.kind==='stream';
    let payload;
    if(stream){
      if(message.size && !/^\d{1,5}x\d{1,5}$/.test(message.size))return reply({error:'Invalid resolution'});
      const prefix=message.list?'LIST\n':message.size?'PICK\n'+message.size+'\n':'';
      // Use only the browser-reported frame origin. Never forward browser
      // credentials, the parent page's query string, or its fragment.
      const context=new URL(frame);
      const referrer=context.protocol==='https:' && url.protocol==='http:'?'':context.origin+'/';
      payload=prefix+'MEDIA\n'+url.href+(referrer?'\n'+referrer:'');
    }else{
      if(message.list)return reply({sizes:[]});
      const base=filePart(url);
      const suffix=base.match(/\.(mp4|webm|m4v|mov|ogv|ogg|mkv|avi|mpeg|mpg|3gp|ts)$/i);
      const mime=String(message.type || '').split(';')[0].toLowerCase();
      const ext=suffix?.[1].toLowerCase() || new Map([
        ['video/webm','webm'],['video/quicktime','mov'],['video/ogg','ogv'],
        ['video/x-matroska','mkv'],['video/mp2t','ts']
      ]).get(mime) || 'mp4';
      const stem=suffix?base.slice(0,-suffix[0].length):'';
      const name=fileName(title || (usefulStem(stem)?stem:'Video - '+frameHost),'.'+ext);
      payload='FILE\n'+name+'\n'+url.href;
    }
    const data=namedRequest(payload,stream?title:'');
    if(data.length>12000)return reply({error:'Video link too long'});
    requestDesktop(data).then(response=>reply(response?.ok===false && !response.error?
      {error:'Restart Download Manager'}:response),()=>reply({error:'App disconnected'}));
    return true;
  }
  if (instagramPage && message.story) {
    const media = url.pathname.match(/\.(jpg|jpeg|png|webp|mp4|webm)$/i);
    if (url.protocol !== 'https:' || url.username || url.password || !media ||
        !/(^|\.)(cdninstagram\.com|fbcdn\.net|instagram\.com)$/.test(url.hostname)) {
      reply({error:'Unsupported Story link'});
      return;
    }
    // Use the browser-file route for CDN URLs. Preserve all signed query parameters.
    const id = /^\d{1,30}$/.test(message.storyId) ? message.storyId : Date.now();
    const name = fileName(title || 'Instagram Story - '+id,'.'+media[1].toLowerCase());
    const data = new TextEncoder().encode('FILE\n' + name + '\n' + url.href);
    if (data.length > 12000) {
      reply({error:'Story link too long'});
      return;
    }
    requestDesktop(data).then(
      result => reply(result),
      error => reply({error:error.message, disconnected:true})
    );
    return true;
  }
  const youtube = /^https:\/\/www\.youtube\.com\/watch\?v=[\w-]{11}$/.test(url.href)
    && /^(www\.|m\.)?youtube(?:-nocookie)?\.com$/.test(frameHost);
  const instagram = instagramPage &&
    (/^https:\/\/www\.instagram\.com\/(?:(?:reel|p)\/[\w-]+|stories\/[\w.]+\/\d+)\/$/.test(url.href) ||
      (url.protocol === 'https:' && /\.(jpe?g|png|webp)$/i.test(url.pathname) &&
       /(^|\.)(cdninstagram\.com|fbcdn\.net|instagram\.com)$/.test(url.hostname)));
  if (!/^https?:$/.test(url.protocol) || url.username || url.password ||
      (!youtube && !instagram && !/\.(mp4|webm)$/i.test(url.pathname)) || url.href.length > 12000) return;
  let payload = url.href;
  if (instagram && /^https:\/\/www\.instagram\.com\/(?:reel|p)\/[\w-]+\/$/.test(message.page) &&
      /\.mp4$/i.test(url.pathname) && message.page.length+1+url.href.length<=12000) {
    payload = message.page + '\n' + url.href;
  }
  const page = payload.split('\n')[0];
  const selectable = youtube || (instagram && /^https:\/\/www\.instagram\.com\/(?:reel|p)\/[\w-]+\/$/.test(page));
  if (message.list) {
    if (!selectable) { reply({sizes:[]}); return; }
    requestDesktop(new TextEncoder().encode('LIST\n'+page)).then(
      response=>reply(response?.sizes ? response : {error:'Restart Download Manager'}),
      ()=>reply({error:'Desktop connection failed'}));
    return true;
  }
  if (message.size) {
    if (!selectable || !/^\d{1,5}x\d{1,5}$/.test(message.size)) return;
    payload='PICK\n'+message.size+'\n'+payload;
  }
  const hex = Array.from(namedRequest(payload,title), byte => byte.toString(16).padStart(2,'0')).join('');
  chrome.runtime.sendNativeMessage('local.download_manager.video', {hex}, result => {
    const error = chrome.runtime.lastError?.message; reply({cancelled:result?.cancelled, ok: !error && result?.ok === true, error: error || result?.error || 'Desktop app could not queue this file.'});
  });
  return true;
}





// The proposed filename includes Content-Disposition and the HTML download attribute.
// Chromium waits for suggest() before finalizing even very small downloads.
chrome.downloads.onDeterminingFilename.addListener((item, suggest) => {
  const url = new URL(item.finalUrl || item.url);
  if (!['http:', 'https:'].includes(url.protocol) || url.username || url.password ||
      item.incognito || (item.danger && item.danger !== 'safe')) {
    suggest();
    return;
  }
  const name = browserName(item,url);
  const data = new TextEncoder().encode('FILE\n' + name + '\n' + url.href);
  if (data.length > 12000) {
    suggest();
    return;
  }
  captureFile(item.id, data).catch(console.error).finally(() => suggest());
  return true;
});

async function captureFile(id, data) {
  const key = 'capture-' + id;
  let paused = false;
  await chrome.storage.local.set({[key]: true});
  try {
    // Small downloads can already be buffered while the filename is pending.
    try { await chrome.downloads.pause(id); paused = true; } catch {}
    if ((await requestDesktop(data))?.ok) {
      await chrome.downloads.cancel(id);
      paused = false;
    }
  } finally {
    if (paused) await chrome.downloads.resume(id).catch(() => {});
    await chrome.storage.local.remove(key);
  }
}
chrome.runtime.onStartup.addListener(async ()=>{
  const saved=await chrome.storage.local.get(null);
  for(const key of Object.keys(saved).filter(k=>/^capture-\d+$/.test(k))){
    await chrome.downloads.resume(Number(key.slice(8))).catch(()=>{});
    await chrome.storage.local.remove(key);
  }
});

function requestDesktop(data){
    const hex=Array.from(data,b=>b.toString(16).padStart(2,'0')).join('');
    return new Promise((resolve,reject)=>{
      const port=chrome.runtime.connectNative('local.download_manager.video');
      port.onDisconnect.addListener(()=>reject(new Error(chrome.runtime.lastError?.message || 'Desktop disconnected')));
      port.onMessage.addListener(reply=>{resolve(reply);port.disconnect();});
      port.postMessage({hex});
    });
}




