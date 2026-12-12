const isInstagram = /^(www\.|m\.)?instagram\.com$/.test(location.hostname);
const isYoutube = /^(www\.|m\.)?youtube(?:-nocookie)?\.com$/.test(location.hostname);
const isPhoto = media => media instanceof HTMLImageElement;

function youtubeUrl(video) {
  if (!isYoutube || video.closest('.ad-showing')) return '';
  const short = location.pathname.match(/^\/shorts\/([\w-]{11})\/?$/);
  let id;
  if (short) {
    const reel = video.closest('ytd-reel-video-renderer, ytd-shorts-video-renderer, [is-active]');
    if (!reel && !video.closest('#shorts-player, #movie_player, ytd-shorts')) return '';
    if (reel && reel.parentElement.querySelector('[is-active]') && !reel.hasAttribute('is-active')) return '';
    id = short[1];
  } else if (location.pathname.startsWith('/embed/')) {
    id=location.pathname.split('/')[2];
  } else if (location.pathname === '/watch' && video.closest('#movie_player')) {
    id = new URL(location.href).searchParams.get('v');
  }
  return /^[\w-]{11}$/.test(id || '') ? 'https://www.youtube.com/watch?v='+id : '';
}

function storyViewer() {
  return isInstagram && location.pathname.startsWith('/stories/');
}

function storyDetails(id,needLink) {
  let link = '';
  let caption = '';
  let owner = '';
  function receive(event) {
    try {
      const [key, value, text, username] = JSON.parse(event.detail);
      if(key!==id)return;
      if(typeof text==='string')caption=text;
      if(typeof username==='string')owner=username;
      const url = new URL(value);
      if (key === id && url.protocol === 'https:' &&
          /(^|\.)(cdninstagram\.com|fbcdn\.net|instagram\.com)$/.test(url.hostname) &&
          /\.(mp4|webm)$/i.test(url.pathname)) link = url.href;
    } catch {}
  }
  document.addEventListener('dm-story-result',receive);
  document.dispatchEvent(new CustomEvent('dm-story-request',{detail:JSON.stringify({id,needLink})}));
  document.removeEventListener('dm-story-result',receive);
  return {link,caption,owner};
}

// Read titles only on a download click, not on the playback/scroll path.
function firstTitle(...items){
  for(const value of items){
    if(typeof value!=='string')continue;
    const text=value.replace(/\s+/g,' ').replace(/^\(\d+\)\s*/,'')
      .replace(/\s+[-|•·]\s*(?:YouTube(?: Shorts)?|Instagram)$/i,'').trim();
    if(text && !/^(?:video|video player|player|play video|embedded video|embed(?:ded)? player|media|watch|untitled|YouTube|Instagram|reels?|shorts|stories|image|photo|no photo description available\.?)$/i.test(text) &&
       !/^(?:https?:|blob:|data:)/i.test(text))return text.slice(0,400);
  }
  return '';
}
function pageTitle(){
  return firstTitle(document.querySelector('meta[property="og:title"]')?.content,
    document.querySelector('meta[name="twitter:title"]')?.content,document.title);
}
if(window===window.top)chrome.runtime.onMessage.addListener((message,sender,reply)=>{
  if(sender.id===chrome.runtime.id && message?.action==='dm-page-title')reply(pageTitle());
});
function itemText(channel,id){
  if(!id)return '';
  let result='';
  function receive(event){
    try{
      const [key,value]=JSON.parse(event.detail);
      if(key===id && typeof value==='string')result=value.slice(0,400);
    }catch{}
  }
  document.addEventListener(channel+'-result',receive);
  document.dispatchEvent(new CustomEvent(channel+'-request',{detail:id}));
  document.removeEventListener(channel+'-result',receive);
  return result;
}
function instagramOwner(media,post,og){
  const pathCode=path=>path?.match(/^\/(?:p|reels?)\/([\w-]+)\/?$/)?.[1];
  const permalink=post?.querySelector('a[href*="/p/"],a[href*="/reel/"],a[href*="/reels/"]');
  const code=pathCode(location.pathname) || pathCode(permalink?.pathname);
  const owner=itemText('dm-post-owner',code);
  if(/^[\w.]{1,30}$/.test(owner))return owner;
  function profile(root,selector){
    for(const a of root?.querySelectorAll(selector) || []){
      if(a.origin!==location.origin)continue;
      const name=a.pathname.match(/^\/([\w.]{1,30})\/?$/)?.[1];
      if(!name || /^(?:p|reels?|explore|accounts|stories|direct|audio|about|tv)$/i.test(name))continue;
      if(a.closest('header,h1,h2') || a.textContent.trim().replace(/^@/,'')===name ||
         a.querySelector('img[alt]')?.alt.toLowerCase().includes(name.toLowerCase()))return name;
    }
    return '';
  }
  const header=profile(post,'header a[href],h1 a[href]');
  if(header)return header;
  // Reels can lack an article wrapper. Stop before entering another video.
  for(let root=media.parentElement;root && !root.matches('body,main');root=root.parentElement){
    if(root.querySelectorAll('video').length>1)break;
    const name=profile(root,'a[href^="/"],a[href^="https://www.instagram.com/"]');
    if(name)return name;
    if(root===post)break;
  }
  return og?.match(/(?:^|\s[-–]\s)@?([\w.]{1,30})\s+on\s/i)?.[1] ||
    media.alt?.match(/^Photo by @([\w.]{1,30})\s/i)?.[1] || '';
}
function instagramName(owner,caption,type){
  if(!owner || !/^[\w.]{1,30}$/.test(owner))return caption;
  const prefix=new RegExp('^@?'+owner.replace(/\./g,'\\.')+'(?:\\s+on Instagram)?(?:\\s*[-:–—|]\\s*|\\s+|$)','i');
  const text=caption.replace(prefix,'').trim();
  return '@'+owner+' - '+(text || type);
}
function mediaTitle(media,story){
  const text=(root,selector)=>root?.querySelector(selector)?.textContent;
  if(isYoutube){
    const short=location.pathname.match(/^\/shorts\/([\w-]{11})\/?$/);
    if(short){
      // Watch-page headings and mediaSession can still refer to the previous video.
      const reel=media.closest('ytd-reel-video-renderer,ytd-shorts-video-renderer,ytm-reel-item-renderer');
      return firstTitle(itemText('dm-short-title',short[1]),
        text(reel,'.ytShortsVideoTitleViewModelShortsVideoTitle, #video-title, [itemprop="name"]'),
        text(reel,'h2.ytd-reel-player-overlay-renderer, h2.ytShortsVideoTitleViewModelHost'));
    }
    return firstTitle(text(document,'ytd-watch-metadata h1, h1.ytd-watch-metadata, #title h1'),
      text(media.closest('.html5-video-player'),'.ytp-title-link'),
      navigator.mediaSession?.metadata?.title,document.title,pageTitle());
  }
  if(isInstagram){
    const post=media.closest('article,[role="dialog"]') || (location.pathname.startsWith('/p/') && media.closest('main')) || null;
    const alt=media.alt && !/^(?:photo by|image may contain|may be an image|no photo description)/i.test(media.alt)?media.alt:'';
    if(story){
      const account=location.pathname.split('/')[2];
      const owner=account && account!=='highlights'?account:story.owner;
      return instagramName(owner,firstTitle(story.caption,media.title,alt),'Story');
    }
    const single=/^\/(?:p|reels?)\/[\w-]+/.test(location.pathname);
    const og=single?document.querySelector('meta[property="og:description"]')?.content:'';
    const caption=og?.match(/:\s*["“]([\s\S]+)["”]\.?\s*$/)?.[1];
    const owner=instagramOwner(media,post,og);
    const candidates=[media.title,text(post,'[data-testid="post-caption"], figcaption'),
      text(post,'h1'),caption,alt,single && pageTitle(),media.getAttribute('aria-label')];
    const title=firstTitle(...candidates.filter(s=>!owner || typeof s!=='string' ||
      s.trim().replace(/^@/,'').toLowerCase()!==owner.toLowerCase()));
    return instagramName(owner,title,isPhoto(media)?'Photo':'Reel');
  }
  const local=media.closest('article,figure,[itemtype*="VideoObject"]');
  const single=inView.size<=1;
  return firstTitle(media.title,text(local,'figcaption, [itemprop="name"], h1, h2'),
    media.getAttribute('aria-label'),single && navigator.mediaSession?.metadata?.title,
    single && pageTitle());
}

function storySource(media) {
  const sources = [media.currentSrc, media.src, ...Array.from(media.querySelectorAll('source'), s => s.src)];
  const pattern = isPhoto(media) ? /\.(jpe?g|png|webp)([?#]|$)/i : /\.(mp4|webm)([?#]|$)/i;
  const direct = sources.find(src => src?.startsWith('https://') && pattern.test(src));
  if (direct) return direct;
  if (isPhoto(media)) return '';
  const page = location.pathname.match(/^\/stories\/([\w.]+)(?:\/(\d+))?\/?$/);
  if (!page) return '';
  let id = page[2];
  if (!id) {
    const scope = media.closest('section,article,[role="dialog"]');
    const links = scope?.querySelectorAll('a[href*="/stories/"]') || [];
    const ids = new Set();
    for (const link of links) {
      const match = link.pathname.match(/^\/stories\/([\w.]+)\/(\d+)\/?$/);
      if (match && match[1] === page[1]) ids.add(match[2]);
    }
    if (ids.size === 1) id = [...ids][0];
  }
  return id ? 'https://www.instagram.com/stories/'+page[1]+'/'+id+'/' : '';
}

function instagramLink(media, pageOnly = false) {
  if (storyViewer()) return storySource(media);
  const direct = media.currentSrc || media.src;
  if (isPhoto(media)) {
    return /^https:\/\/[^?#]+\.(jpe?g|png|webp)([?#]|$)/i.test(direct) ? direct : '';
  }
  if (!pageOnly && /^https:\/\/[^?#]+\.(mp4|webm)([?#]|$)/i.test(direct)) return direct;
  // A blob is local to the player. Resolve the permalink from this feed item.
  const article = media.closest('article');
  let parent = media.parentElement;
  while (parent && parent !== document.body) {
    if (parent.querySelectorAll('video').length > 1 && parent !== article) break;
    const links = parent.querySelectorAll('a[href*="/reel/"],a[href*="/reels/"],a[href*="/p/"]');
    for (const link of links) {
      const url = new URL(link.href);
      const match = url.pathname.match(/^\/(reels?|p)\/([\w-]+)\/?$/);
      if (match && url.origin === location.origin)
        return 'https://www.instagram.com/'+(match[1]==='p'?'p':'reel')+'/'+match[2]+'/';
    }
    if (parent === article) break;
    parent = parent.parentElement;
  }
  const page = location.pathname.match(/^\/(reels?|p)\/([\w-]+)\/?$/);
  if (!page) return '';
  return 'https://www.instagram.com/'+(page[1]==='p'?'p':'reel')+'/'+page[2]+'/';
}

function activeMedia() {
  const shorts = isYoutube && location.pathname.startsWith('/shorts/');
  if (!shorts && !isInstagram) return null;
  const story = storyViewer();
  const images = isInstagram && (story || location.pathname.startsWith('/p/') || document.querySelector('article'));
  let best = null, score = 0;
  for (const media of inView) {
    if(!media.isConnected || (!images && isPhoto(media)))continue;
    const box = media.getBoundingClientRect();
    if (box.width < 128 || box.height < 80 || media.closest('[aria-hidden="true"]')) continue;
    if (isPhoto(media) && (box.width < (story ? 150 : 220) || box.height < 180 || (!story && !media.closest('article,main,[role="dialog"]')))) continue;
    const width = Math.min(box.right,innerWidth)-Math.max(box.left,0);
    const height = Math.min(box.bottom,innerHeight)-Math.max(box.top,0);
    if (width < 125 || height < 75 || width < box.width*0.5) continue;
    const style = getComputedStyle(media);
    if (style.visibility === 'hidden' || style.opacity === '0') continue;
    const weight = isPhoto(media) ? 1 : media.paused ? 1.2 : 4;
    let rank = width*height*weight;
    if (story) {
      if (!storySource(media) || media.mediaKeys) continue;
      const distance = Math.abs(box.left + box.width/2 - innerWidth/2);
      if (distance > box.width/2) continue;
      rank /= 1 + distance/100;
    }
    if (rank > score) {best=media;score=rank;}
  }
  return best;
}

const overlays = new Map();
const overlayHosts = new WeakMap();
// A closed shadow root exposes only the host to the page. Route a trusted
// click on our main button before player listeners can consume it. Leave
// clicks on the close button and quality rows to their own handlers.
window.addEventListener('click',event=>{
  if(!event.isTrusted || event.button!==0)return;
  const state=overlayHosts.get(event.target);
  if(!state)return;
  const target=event.detail===0 ? state.shadow.activeElement :
    state.shadow.elementFromPoint(event.clientX,event.clientY);
  if(target?.closest('button')!==state.button)return;
  event.preventDefault();
  event.stopImmediatePropagation();
  state.activate(event);
},true);
const dismissed = new Set();
const hideDelay = 2200;
const inView=new Set();
const watched=new WeakSet();
let current=null, frame=0;
function scheduleRefresh(){
  if(!frame && !document.hidden)frame=requestAnimationFrame(refresh);
}
const visibility=new IntersectionObserver(entries=>{
  let changed=false;
  for(const entry of entries){
    const video=entry.target;
    if(!video.isConnected){
      detach(video);
      changed=true;
    }else if(entry.isIntersecting){
      inView.add(video);
      changed=true;
    }else if(inView.delete(video)){
      overlays.get(video)?.host.remove();
      changed=true;
    }
  }
  if(changed)scheduleRefresh();
},{threshold:[0,0.5,0.85]});
const geometry=new ResizeObserver(entries=>{
  if(entries.some(e=>inView.has(e.target)))scheduleRefresh();
});
function watch(video){
  if(watched.has(video))return;
  watched.add(video);
  visibility.observe(video);
}
function detach(video){
  const state=overlays.get(video);
  if(state){
    clearTimeout(state.timer);
    state.revision++;
    state.host.remove();
    overlays.delete(video);
  }
  inView.delete(video);
  watched.delete(video);
  geometry.unobserve(video);
  visibility.unobserve(video);
  if(current===video)current=null;
}
function reveal(state,delay=hideDelay){
  state.until=performance.now()+delay;
  // One timer per visible overlay. Pointer moves only extend the deadline.
  if(state.timer)return;
  state.timer=setTimeout(function expire(){
    state.timer=0;
    const left=state.until-performance.now();
    if(left>0){state.timer=setTimeout(expire,Math.ceil(left));return;}
    if(state.menu.hidden && !state.hover && !state.shadow.activeElement?.matches(':focus-visible'))state.host.remove();
  },delay);
}
const protectedVideos=new WeakSet();
const playlistPattern=/\.(?:m3u8|mpd)(?:[?#]|$)/i;
const manifestTypes=/mpegurl|dash\+xml/i;
const webLink=value=>/^https?:\/\//i.test(value || '');
const mediaStarted=new WeakMap();
// The browser timing buffer can fill before the user opens the menu.
// Retain only playlist locations in this frame, never segment URLs.
const playlistHistory=new Map();
let listeningForPlaylists=false;
function watchPlaylists(){
  if(listeningForPlaylists || isInstagram || isYoutube || typeof PerformanceObserver!=='function')return;
  listeningForPlaylists=true;
  const observer=new PerformanceObserver(list=>{
    if(document.hidden)return;
    for(const r of list.getEntries()){
      if(!webLink(r.name) || (!playlistPattern.test(r.name) && !manifestTypes.test(r.contentType)))continue;
      const entry=playlistHistory.get(r.name);
      playlistHistory.set(r.name,{first:entry?.first ?? r.startTime,last:r.startTime});
      if(playlistHistory.size>48)playlistHistory.delete(playlistHistory.keys().next().value);
    }
  });
  observer.observe({type:'resource',buffered:true});
}
function playerSources(video,sizes){
  let items=[];
  const receive=e=>{
    if(typeof e.detail!=='string' || e.detail.length>96000)return;
    try {
      const data=JSON.parse(e.detail);
      const links=Array.isArray(data)?data:data.links;
      if(Array.isArray(links))items=links.slice(0,8).filter(s=>typeof s==='string' && webLink(s));
      if(sizes && Array.isArray(data.sizes)){
        for(const size of data.sizes.slice(0,64))if(validSize(size))sizes.add(size);
      }
    }catch{}
  };
  video.addEventListener('dm-player-sources',receive);
  try{video.dispatchEvent(new CustomEvent('dm-read-player',{composed:true}));}
  finally{video.removeEventListener('dm-player-sources',receive);}
  return items;
}

// Keep the identity of a blob local. Only a user click resolves it to a
// playlist or the current frame page, never a random fragment from the tab.
function genericSource(video){
  const current=video.currentSrc || video.src;
  if(webLink(current) || current?.startsWith('blob:'))return current;
  return Array.from(video.querySelectorAll('source[src]')).find(s=>webLink(s.src))?.src || '';
}
function streamTargets(video,key,sizes){
  if(webLink(key))return [key];
  const declared=Array.from(video.querySelectorAll('source[src]'));
  const sources=playerSources(video,sizes);
  for(const s of declared)if(webLink(s.src) && (playlistPattern.test(s.src) || manifestTypes.test(s.type)))sources.push(s.src);
  const unique=[...new Set(sources)];
  // Do not attribute another player or ad's playlist to this video.
  for(const [other] of overlays){
    if(other!==video && other.isConnected && !isPhoto(other) && other.currentSrc)return unique;
  }
  const since=(mediaStarted.get(video) ?? 0)-12000;
  const urls=[...playlistHistory].filter(([,r])=>r.last>=since)
    .sort((a,b)=>a[1].first-b[1].first).map(([url])=>url);
  // Master playlists commonly coexist with variants and separate audio.
  const rank=url=>{
    const path=new URL(url).pathname;
    if(/(?:^|[/_.-])(?:audio|subtitles?|captions?|text)(?:[/_.-]|$)/i.test(path))return 3;
    if(/(?:master|multivariant|manifest)\.m3u8$|\.mpd$/i.test(path))return 0;
    return /(?:\d{3,4}p|variant|chunklist)/i.test(path)?2:1;
  };
  for(const url of urls.sort((a,b)=>rank(a)-rank(b))){
    if(rank(url)!==3 && !unique.includes(url))unique.push(url);
  }
  if(!unique.length && webLink(location.href))unique.push(location.href);
  return unique;
}
function genericRequest(video,key,sizes){
  if(isPhoto(video) || youtubeUrl(video) || (isInstagram && instagramLink(video)))return null;
  const [url='',...alternatives]=streamTargets(video,key,sizes);
  const declared=Array.from(video.querySelectorAll('source')).find(s=>s.src===url);
  const type=declared?.type || video.getAttribute('type') ||
    performance.getEntriesByName(url,'resource').at(-1)?.contentType || '';
  const stream=!webLink(key) || playlistPattern.test(url) || manifestTypes.test(type);
  if(stream && webLink(key) && sizes)playerSources(video,sizes);
  return {url,kind:stream?'stream':'direct',type,alternatives:alternatives.slice(0,6)};
}

function source(video) {
  if (video.mediaKeys || protectedVideos.has(video) || video.srcObject) return '';
  if (isInstagram) return instagramLink(video) || (isPhoto(video)?'':genericSource(video));
  if (isYoutube && (location.pathname.startsWith('/shorts/') || video.closest('.ad-showing'))) return youtubeUrl(video);
  return youtubeUrl(video) || genericSource(video);
}

// Read only full MP4 renditions for this post. DASH fragments and byte ranges
// are not complete files and must stay on the desktop extractor path.
function instagramFormats(code){
  const formats=new Map();
  function receive(event){
    if(typeof event.detail!=='string' || event.detail.length>110000)return;
    try{
      const [key,rows]=JSON.parse(event.detail);
      if(key!==code || !Array.isArray(rows))return;
      for(const row of rows.slice(0,10)){
        if(!Array.isArray(row))continue;
        const [size,src]=row;
        if(typeof size!=='string' || !/^[1-9]\d{1,3}x[1-9]\d{1,3}$/.test(size))continue;
        if(src===null){formats.set(size,null);continue;}
        if(typeof src!=='string' || src.length>10500)continue;
        const u=new URL(src);
        if(u.protocol!=='https:' || u.username || u.password ||
           !/(^|\.)(cdninstagram\.com|fbcdn\.net|instagram\.com)$/.test(u.hostname) ||
           !/\.mp4$/i.test(u.pathname) || /[?&](?:bytestart|byteend|range)=/i.test(u.search))continue;
        formats.set(size,u.href);
      }
    }catch{}
  }
  document.addEventListener('dm-post-formats-result',receive);
  try{document.dispatchEvent(new CustomEvent('dm-post-formats-request',{detail:code}));}
  finally{document.removeEventListener('dm-post-formats-result',receive);}
  return formats;
}

// Share an in-flight lookup across menu closes, then briefly reuse good results.
const qualityLookups=new Map();
function cachedQualities(key,read){
  const previous=qualityLookups.get(key);
  if(previous && performance.now()<previous.until)return previous.promise;
  const entry={until:performance.now()+30000};
  entry.promise=read().then(result=>{
    entry.until=performance.now()+(result?.sizes?.length?90000:2000);
    return result;
  },error=>{
    if(qualityLookups.get(key)===entry)qualityLookups.delete(key);
    throw error;
  });
  qualityLookups.set(key,entry);
  if(qualityLookups.size>32)qualityLookups.delete(qualityLookups.keys().next().value);
  return entry.promise;
}
function desktopQualities(message,identity=''){
  const key=JSON.stringify([message.kind || 'page',message.url,message.page,identity]);
  return cachedQualities(key,()=>chrome.runtime.sendMessage({...message,list:true,alternatives:undefined}));
}
function validSize(size){
  if(typeof size!=='string' || !/^[1-9]\d{0,4}x[1-9]\d{0,4}$/.test(size))return false;
  const [w,h]=size.split('x').map(Number);
  return Math.min(w,h)>=32 && Math.max(w,h)<=16384;
}

// Read just the manifest after a click, never the individual media segments.
// Keep ordinary browser origin restrictions and limit both bytes and time.
async function manifestQualities(url){
  const u=new URL(url);
  if(!webLink(url) || u.username || u.password || !playlistPattern.test(url))return {sizes:[]};
  const controller=new AbortController();
  const timer=setTimeout(()=>controller.abort(),2200);
  try{
    const response=await fetch(u,{signal:controller.signal,credentials:'omit',mode:'cors',
      cache:'force-cache',referrerPolicy:'origin'});
    const limit=512*1024;
    if(!response.ok || !response.body || Number(response.headers.get('content-length'))>limit)return {sizes:[]};
    const reader=response.body.getReader(),decoder=new TextDecoder();
    let bytes=0,text='';
    while(true){
      const chunk=await reader.read();
      if(chunk.done)break;
      bytes+=chunk.value.byteLength;
      if(bytes>limit)return {sizes:[]};
      text+=decoder.decode(chunk.value,{stream:true});
    }
    text+=decoder.decode();
    const sizes=new Set();
    if(/^\s*#EXTM3U/.test(text)){
      for(const line of text.split(/\r?\n/)){
        if(!line.startsWith('#EXT-X-STREAM-INF:'))continue;
        const size=line.match(/[:,]\s*RESOLUTION=(\d+x\d+)(?:,|$)/i)?.[1];
        if(validSize(size))sizes.add(size);
      }
    }else if(/<MPD[\s>]/i.test(text) && !/<!DOCTYPE|<ContentProtection/i.test(text)){
      const doc=new DOMParser().parseFromString(text,'application/xml');
      if(!doc.querySelector('parsererror,ContentProtection')){
        for(const rep of doc.querySelectorAll('Representation[width][height]')){
          const size=rep.getAttribute('width')+'x'+rep.getAttribute('height');
          if(validSize(size))sizes.add(size);
        }
      }
    }
    return {sizes:[...sizes].slice(0,64)};
  }finally{clearTimeout(timer);controller.abort();}
}

function youtubeLevels(video,url){
  const levels=new Set();
  if(!isYoutube || !youtubeUrl(video))return levels;
  const id=new URL(url).searchParams.get('v');
  function collect(event){
    if(typeof event.detail!=='string' || event.detail.length>256)return;
    const [key,...items]=event.detail.split(',');
    if(key!==id)return;
    for(const item of items)if(/^\d{2,4}$/.test(item) && +item>=96)levels.add(+item);
  }
  document.addEventListener('dm-quality-result',collect);
  document.dispatchEvent(new CustomEvent('dm-quality-request',{detail:id}));
  document.removeEventListener('dm-quality-result',collect);
  const player=video.closest('.html5-video-player');
  for(const row of player?.querySelectorAll('.ytp-quality-menu .ytp-menuitem, .ytp-settings-menu [role="menuitemradio"]') || []){
    const text=row.textContent.trim();
    const match=/^(\d{2,4})p/.exec(text);
    if(match && !/premium/i.test(text))levels.add(+match[1]);
  }
  return levels;
}

// Content-Length on a 206 response covers only the returned chunk.
const previewCache=new Map();
function mediaFormat(mime,url){
  const type=(mime || '').split(';')[0].trim().toLowerCase();
  const names={'video/mp4':'MP4','video/webm':'WebM','video/quicktime':'MOV',
    'video/x-matroska':'MKV','video/x-msvideo':'AVI','video/ogg':'OGV',
    'video/mp2t':'TS','video/mpeg':'MPEG','image/jpeg':'JPG','image/png':'PNG',
    'image/webp':'WebP','image/avif':'AVIF'};
  if(Object.hasOwn(names,type))return names[type];
  const ext=url.split(/[?#]/)[0].match(/\.(mp4|webm|m4v|mov|avi|mkv|ogv|mpeg|mpg|3gp|ts|jpe?g|png|webp|avif)$/i)?.[1];
  return ext?.toUpperCase() || '';
}
function displayBytes(bytes){
  if(bytes<1024)return bytes+' B';
  const unit=bytes>=1073741824?3:bytes>=1048576?2:1;
  return (bytes/1024**unit).toFixed(2)+' '+['B','KB','MB','GB'][unit];
}
async function readFileHeaders(url){
  const controller=new AbortController();
  const timer=setTimeout(()=>controller.abort(),3500);
  let format='';
  try{
    for(const method of ['HEAD','GET']){
      const response=await fetch(url,{method,mode:'cors',credentials:'omit',referrerPolicy:'origin',
        signal:controller.signal,headers:method==='GET'?{Range:'bytes=0-0'}:{}});
      // Some hosts ignore Range. Never read a media body for a tooltip.
      if(response.body)response.body.cancel().catch(()=>{});
      if(!response.ok){
        if(method==='HEAD' && [403,405,501].includes(response.status))continue;
        break;
      }
      const mime=response.headers.get('content-type') || '';
      if(manifestTypes.test(mime) || playlistPattern.test(response.url))return {stream:true};
      if(/^text\/|application\/(?:json|xml)/i.test(mime))break;
      format=mediaFormat(mime,response.url) || format;
      const range=response.headers.get('content-range');
      const length=range?.match(/^bytes\s+\d+-\d+\/(\d+)$/i)?.[1] ||
        (response.status===200 && !range ? response.headers.get('content-length') : null);
      const bytes=Number(length);
      if(Number.isSafeInteger(bytes) && bytes>0)return {format,bytes};
    }
  }catch{}finally{clearTimeout(timer);controller.abort();}
  return {format};
}
function filePreview(url){
  const cached=previewCache.get(url);
  if(cached && performance.now()<cached.until)return cached.promise;
  const entry={until:performance.now()+5000};
  entry.promise=readFileHeaders(url).then(info=>{
    entry.until=performance.now()+(info.bytes?120000:15000);
    return info;
  });
  previewCache.set(url,entry);
  if(previewCache.size>32)previewCache.delete(previewCache.keys().next().value);
  return entry.promise;
}

function bindPreview(video,state){
  const {button,shadow,menu,host}=state;
  const tip=shadow.querySelector('.preview');
  const format=tip.querySelector('strong'),size=tip.querySelector('span'),resolution=tip.querySelector('small');
  let timer=0,revision=0;
  function hide(){
    clearTimeout(timer);
    revision++;
    tip.hidden=true;
    button.removeAttribute('aria-describedby');
  }
  state.hidePreview=hide;
  function show(){
    hide();
    if(!menu.hidden || button.disabled || !state.key)return;
    const key=state.key,token=revision;
    timer=setTimeout(async()=>{
      if(token!==revision || !host.isConnected || !menu.hidden || state.key!==key || source(video)!==key)return;
      const photo=isPhoto(video);
      const w=photo?video.naturalWidth:video.videoWidth,h=photo?video.naturalHeight:video.videoHeight;
      const src=video.currentSrc || video.src || '';
      const http=webLink(src);
      const mime=http?performance.getEntriesByName(src,'resource').at(-1)?.contentType || video.getAttribute('type'):'';
      const adaptive=!photo && (!http || !!youtubeUrl(video) || playlistPattern.test(src) ||
        manifestTypes.test(mime) || /[?&](?:bytestart|byteend|range)=/i.test(src));
      const name=mediaFormat(mime,src);
      format.textContent=adaptive?'MP4 output':name?name+' file':photo?'Photo':'Video';
      size.textContent=adaptive?'Size depends on quality':'Checking size…';
      resolution.textContent=w && h?w+' × '+h:'';
      resolution.hidden=!resolution.textContent;
      const rect=button.getBoundingClientRect();
      tip.classList.toggle('below',rect.top<80);
      tip.style.left=Math.max(4-rect.left,Math.min(0,innerWidth-rect.left-240))+'px';
      tip.hidden=false;
      button.setAttribute('aria-describedby','dm-preview');
      if(adaptive)return;
      const info=http?await filePreview(src):{};
      if(token!==revision || state.key!==key || !host.isConnected || !menu.hidden ||
         (video.currentSrc || video.src || '')!==src)return;
      if(info.stream)format.textContent='MP4 output';
      else if(info.format)format.textContent=info.format+' file';
      size.textContent=info.stream?'Size depends on quality':info.bytes?displayBytes(info.bytes):'Size unavailable';
    },180);
  }
  button.addEventListener('pointerenter',e=>{if(e.isTrusted && e.pointerType==='mouse')show();});
  button.addEventListener('pointerleave',hide);
  button.addEventListener('focus',()=>{if(button.matches(':focus-visible'))show();});
  button.addEventListener('blur',hide);
  button.addEventListener('keydown',e=>{if(e.key==='Escape')hide();});
}

function attach(video) {
  if (overlays.has(video)) return;
  watch(video);
  geometry.observe(video);
  if(!isPhoto(video))watchPlaylists();
  const host = document.createElement('div');
  host.style.cssText = 'all:initial;position:fixed!important;z-index:2147483647!important;pointer-events:none!important;overflow:visible!important;display:block!important;width:max-content!important;height:auto!important;';
  const shadow = host.attachShadow({mode:'closed'});
  shadow.innerHTML = `
    <style>
      .bar {display:flex;width:max-content;pointer-events:auto;align-items:stretch;background:#202832;color:#f4f7fa;border:1px solid #687580;border-radius:6px;box-shadow:0 2px 8px #0005;overflow:hidden}
      button {display:inline-flex;align-items:center;gap:6px;white-space:nowrap;border:0;background:transparent;color:inherit;padding:4px 8px;font:600 12px/18px "Segoe UI",system-ui;cursor:pointer}
      button:hover,button:focus-visible {background:#394957}
      button:focus-visible {outline:2px solid #8beacb;outline-offset:-2px}
      .arrow {color:#8beacb;font-size:16px}
      .close {border-left:1px solid #55616d;font-size:16px;padding-inline:7px}
      .choose::after {content:"▾";color:#8beacb;margin-left:3px}
      .preview {position:absolute;bottom:calc(100% + 8px);pointer-events:none;box-sizing:border-box;width:max-content;max-width:min(232px,94vw);padding:9px 12px;border-radius:8px;border:1px solid #536476;background:#17202b;color:#f3f7fb;box-shadow:0 4px 16px #0006;font:12px/17px "Segoe UI",system-ui}
      .preview.below {bottom:auto;top:calc(100% + 8px)}
      .preview strong {font-weight:600}
      .preview span {color:#8beacb;margin-left:9px}
      .preview small:not([hidden]) {display:block;color:#afbece;font:11px/16px "Segoe UI",system-ui;margin-top:2px}
      .sizes {margin-top:4px;width:192px;padding:4px;background:#18212b;color:#f4f7fa;border:1px solid #526373;border-radius:8px;box-shadow:0 6px 18px #0008;overflow:auto;overscroll-behavior:contain;font:12px/18px "Segoe UI",system-ui}
      .sizes button {display:flex;width:100%;justify-content:space-between;border-radius:4px;padding:6px 9px}
      .sizes small {color:#afbece;font:11px "Segoe UI",system-ui}
      .sizes div {padding:6px 9px;color:#8beacb}
      .sizes[hidden]{display:none!important}
      .sizes:not([hidden]){display:block!important;pointer-events:auto}
    </style>
    <div class="bar" role="group" aria-label="Video download">
      <button type="button"><span class="arrow" aria-hidden="true">↓</span><span class="label">Download video</span></button>
      <button type="button" class="close" aria-label="Hide for this video" title="Hide for this video">×</button>
    </div><div class="preview" id="dm-preview" role="tooltip" hidden><strong></strong><span></span><small></small></div>
    <div class="sizes" role="group" aria-label="Video quality" hidden></div>`;
  const button = shadow.querySelector('button');
  const label = shadow.querySelector('.label');
  const caption = isPhoto(video) ? 'Download photo' : 'Download video';
  label.textContent = caption;
  const state = {host,shadow,button,label,caption,key:'',until:0,revision:0,menuRevision:0};
  button.classList.toggle('choose',!isPhoto(video));
  const menu=shadow.querySelector('.sizes');
  state.menu=menu;
  bindPreview(video,state);
  state.hideMenu=()=>{
    ++state.menuRevision;
    state.metadataWatch?.abort();
    menu.hidden=true;
    button.setAttribute('aria-expanded','false');
    reveal(state);
  };
  host.addEventListener('pointerenter',e=>{if(e.pointerType==='mouse')state.hover=true;});
  host.addEventListener('pointerleave',()=>{state.hover=false;reveal(state);});
  for(const type of ['pointerdown','pointerup','mousedown','mouseup','dblclick']){
    shadow.addEventListener(type,event=>{event.stopPropagation();reveal(state);});
  }
  host.addEventListener('focusout',()=>reveal(state));
  function notice(text){
    reveal(state,5000);
    const status=document.createElement('div');
    status.textContent=text;
    menu.replaceChildren(status);
    menu.hidden=false;
    button.setAttribute('aria-expanded','true');
    return status;
  }
  function option(text,detail,size,url,request=null) {
    const item=document.createElement('button');
    item.type='button';
    item.textContent=text;
    const dimensions=document.createElement('small');
    dimensions.textContent=detail;
    item.append(dimensions);
    item.onclick=e=>{
      e.stopPropagation();
      if(!e.isTrusted || menu.hidden)return;
      if(source(video)!==url){
        notice('Video changed. Reopen the menu.');
        return;
      }
      if(request)state.request=request;
      state.hideMenu();
      download(e,item.dataset.size || size);
    };
    menu.append(item);
    return item;
  }
  function activate(event){
    event.stopPropagation();
    if(!event.isTrusted || button.disabled)return;
    state.hidePreview();
    if(!menu.hidden){state.hideMenu();return;}
    try{
      const url=syncSource(video,state);
      if(!url){notice('No video source yet. Play the video and retry.');return;}
      if(!button.classList.contains('choose'))return download(event);
      // Draw the menu synchronously. Neither the page nor the native bridge
      // has to respond before the user gets a visible, clickable Auto option.
      const status=notice('Loading qualities…');
      const revision=++state.menuRevision;
      state.request=null;
      const direct=storyViewer() || (!youtubeUrl(video) && webLink(url) &&
        !playlistPattern.test(url) && (!isInstagram || /\.(mp4|webm)(?:[?#]|$)/i.test(url)));
      const auto=option(direct?'Original':'Auto',direct?'Current stream':'Best available','',url);
      menu.prepend(auto);
      requestAnimationFrame(()=>{
        if(menu.hidden || revision!==state.menuRevision)return;
        loadOptions(url,revision,status,auto).catch(()=>{
          if(!menu.hidden && revision===state.menuRevision)status.textContent='Quality lookup failed. Try Auto or refresh this tab.';
        });
      });
    }catch{
      notice('Cannot read this player. Refresh this tab.');
    }
  }
  // One click, one activation. The local listener is the fallback when the
  // window cannot identify the control (e.g. keyboard or nested shadow DOM).
  state.activate=activate;
  overlayHosts.set(host,state);
  button.addEventListener('click',activate);
  async function streamOptions(url,message,formats,revision,status,auto){
    const rows=new Map();
    const current=video.videoWidth && video.videoHeight ? video.videoWidth+'x'+video.videoHeight : '';
    const direct=!message.kind && message.url!==url;
    const active=()=>!menu.hidden && revision===state.menuRevision && source(video)===url;
    if(direct){
      auto.firstChild.textContent='Original';
      auto.querySelector('small').textContent=current?current.replace('x',' × '):'Current stream';
    }
    function add(size,src,playerOnly=false){
      if(!validSize(size))return;
      const [w,h]=size.split('x').map(Number);
      const level=Math.min(w,h);
      if(rows.has(size)){
        if(!playerOnly)rows.get(size).querySelector('small').textContent=w+' × '+h;
        return;
      }
      const request=src?{kind:'direct',url:src}:null;
      const row=option(level+'p',playerOnly?'Player':w+' × '+h,src?'':size,url,request);
      row.dataset.level=level;
      const next=[...menu.children].find(item=>Number(item.dataset.level)<level);
      if(next)menu.insertBefore(row,next);
      rows.set(size,row);
    }
    if(current && !formats.get(current))formats.set(current,direct?url:null);
    for(const [size,src] of formats)add(size,src,!src);
    // An available choice can be selected while the app looks for more sizes.
    if(rows.size)status.remove();
    else{
      status.textContent='Checking available qualities…';
      state.metadataWatch=new AbortController();
      video.addEventListener('loadedmetadata',()=>{
        if(!active() || !video.videoWidth || !video.videoHeight)return;
        const size=video.videoWidth+'x'+video.videoHeight;
        if(!rows.has(size))add(size,direct?url:null,!direct);
        status.remove();
      },{once:true,signal:state.metadataWatch.signal});
    }
    function merge(result,playerOnly){
      if(!active())return;
      for(const size of result?.sizes || [])add(size,null,playerOnly);
      if(rows.size)status.remove();
      else if(!playerOnly)status.textContent=result?.error || 'No other qualities found';
    }
    if(message.kind==='stream' && playlistPattern.test(message.url) && formats.size<2){
      cachedQualities('manifest:'+message.url,()=>manifestQualities(message.url))
        .then(result=>merge(result,true)).catch(()=>{}); // CORS or timeout: desktop lookup still runs.
    }
    let result;
    try{result=await desktopQualities(message,message.url===location.href?url:'');}
    catch{result={error:'Refresh this tab to reconnect the extension.'};}
    merge(result,false);
  }
  async function loadOptions(url,revision,status,auto){
    const page=isInstagram && /\.mp4(?:[?#]|$)/i.test(url)?instagramLink(video,true):'';
    const post=isInstagram && !storyViewer() && (page || url).match(/^https:\/\/www\.instagram\.com\/(?:reel|p)\/([\w-]+)\/$/);
    if(post)return streamOptions(url,{url:page || url},instagramFormats(post[1]),revision,status,auto);
    const playerSizes=new Set();
    const generic=genericRequest(video,url,playerSizes);
    state.request=generic;
    if(storyViewer() || generic?.kind==='direct' || (isInstagram && !page && /\.(mp4|webm)(?:[?#]|$)/i.test(url))){
      auto.firstChild.textContent='Original';
      auto.querySelector('small').textContent=video.videoWidth && video.videoHeight ?
        video.videoWidth+' × '+video.videoHeight : 'Current stream';
      // Ordinary HTML players sometimes declare one full file per quality.
      if(generic?.kind==='direct' && !isInstagram && !isYoutube){
        const files=new Map();
        for(const el of video.querySelectorAll('source[src]')){
          if(!webLink(el.src) || el.src===url || !/\.(?:mp4|webm)(?:[?#]|$)/i.test(el.src))continue;
          const label=el.getAttribute('size') || el.getAttribute('res') ||
            el.getAttribute('label') || el.getAttribute('data-quality') || '';
          const match=/^\s*(\d{2,4})p?(?:\s|$)/i.exec(label);
          if(!match || files.has(+match[1]))continue;
          files.set(+match[1],{kind:'direct',url:el.src,type:el.type});
        }
        for(const [height,request] of [...files].sort(([a],[b])=>b-a)){
          option(height+'p','Direct file','',url,request);
        }
      }
      status.remove();
      return;
    }
    if(generic?.kind==='stream'){
      auto.firstChild.textContent='Auto';
      auto.querySelector('small').textContent='Best available';
      if(!generic.url){status.textContent='Cannot identify this player’s stream';return;}
      const formats=new Map([...playerSizes].map(size=>[size,null]));
      const lookup=streamOptions(url,generic,formats,revision,status,auto);
      for(const [i,link] of (generic?.alternatives || []).entries()){
        const u=new URL(link);
        const label=u.pathname.split('/').pop() || u.hostname;
        const item=option('Source '+(i+2),label.slice(0,16),'',url,{kind:'stream',url:link});
        item.dataset.level='0';
        item.title=u.hostname+' / '+label;
      }
      return lookup;
    }
    const levels=youtubeLevels(video,url);
    if(isYoutube && !levels.size && video.videoWidth && video.videoHeight){
      levels.add(Math.min(video.videoWidth,video.videoHeight));
    }
    const rows=new Map();
    // Zero width means an advertised YouTube quality, not a guessed aspect ratio.
    for(const level of [...levels].sort((a,b)=>b-a)){
      rows.set(level,option(level+'p','Player','0x'+level,url));
    }
    status.textContent=levels.size?'Checking downloads…':'Loading qualities…';
    menu.append(status);
    let result;
    try {
      result=await desktopQualities({url,page});
    } catch {result={error:'Refresh this tab to reconnect the extension.'};}
    if(revision!==state.menuRevision || menu.hidden)return;
    if(source(video)!==url){notice('Video changed. Reopen the menu.');return;}
    const sizes=(result?.sizes||[]).filter(s=>/^[1-9]\d{0,4}x[1-9]\d{0,4}$/.test(s));
    if(!sizes.length){
      status.textContent=result?.error || (levels.size?'Player options unverified':'Quality lookup failed. Reopen to retry.');
      return;
    }
    status.remove();
    for(const size of sizes){
      const [w,h]=size.split('x').map(Number);
      const level=Math.min(w,h);
      if(!isYoutube){option(level+'p',w+' × '+h,size,url);continue;}
      const old=rows.get(level);
      if(old && !levels.has(level))continue;
      if(old){
        old.querySelector('small').textContent=w+' × '+h;
        old.dataset.size=size;
      }else{
        const row=option(level+'p',w+' × '+h,size,url);
        const next=[...rows.keys()].filter(k=>k<level).sort((a,b)=>b-a)[0];
        if(next)menu.insertBefore(row,rows.get(next));
        rows.set(level,row);
      }
      levels.delete(level);
    }
  };
  overlays.set(video,state);
  shadow.querySelector('.close').onclick = event => {
    event.stopPropagation();
    if (!event.isTrusted) return;
    dismissed.add(state.key);
    state.hideMenu();
    host.remove();
  };
  async function download(event,size='') {
    event.stopPropagation();
    if ((isInstagram || (isYoutube && location.pathname.startsWith('/shorts/'))) && activeMedia() !== video){
      notice('Select the active video and try again.');return;
    }
    const url = source(video);
    if (!event.isTrusted || button.disabled)return;
    if(!url || url!==state.key){notice('Video changed. Reopen the menu.');return;}
    const revision = ++state.revision;
    button.disabled = true;
    label.textContent='Opening…';
    reveal(state,5000);
    try {
      const story = storyViewer();
      const storyId = story && location.pathname.match(/\/stories\/[\w.]+\/(\d+)/)?.[1];
      const needLink=story && url.startsWith('https://www.instagram.com/stories/');
      const details=story ? storyDetails(storyId || url.match(/\/stories\/[\w.]+\/(\d+)\//)?.[1] || '',needLink) : null;
      let target = url;
      if (needLink) {
        target = details.link;
        if (!target) {
          label.textContent = 'Video link unavailable';
          button.title = 'Reopen this Story and try again after playback begins.';
          button.disabled = false;
          reveal(state,3500);
          setTimeout(()=>{if (revision === state.revision) label.textContent=caption;},3500);
          return;
        }
      }
      const page = isInstagram && !story && !isPhoto(video) && /\.mp4(?:[?#]|$)/i.test(target)
        ? instagramLink(video, true) : '';
      const generic=state.request || genericRequest(video,url);
      const result = generic && !generic.url ? {error:'Stream unavailable'} :
        await chrome.runtime.sendMessage({url:target, story, storyId, page, size,title:mediaTitle(video,details),...generic,alternatives:undefined});
      if (revision !== state.revision) return;
      button.title = result?.ok ? 'Download Manager' : result?.error || 'Connection failed';
      if (result?.cancelled) label.textContent = 'Cancelled';
      else if (result?.ok) label.textContent = 'Added to queue';
      else if (result?.error?.startsWith('Tray:')) label.textContent='Restart from tray';
      else if (story || generic) label.textContent = result?.disconnected ? 'App disconnected' : result?.error || 'Stream unavailable';
      else label.textContent = 'Could not add · retry';
    } catch (error) { if (revision !== state.revision) return; button.title=String(error); label.textContent='Refresh this tab'; }
    reveal(state);
    setTimeout(()=>{if (revision === state.revision) {button.disabled=false;button.title='';label.textContent=caption;}},2000);
  };
  reveal(state);
}

function syncSource(video,state) {
  const key=source(video);
  if (key !== state.key) {
    state.hidePreview();
    state.hideMenu();
    state.request=null;
    state.key=key;
    state.revision++;
    state.button.disabled=false;
    state.button.title='';
    state.label.textContent=state.caption;
    reveal(state);
  }
  return key;
}
function position(video,state,rect) {
  if ((isInstagram || (isYoutube && location.pathname.startsWith('/shorts/'))) && current !== video) {
    state.host.remove();
    if(!state.menu.hidden)state.hideMenu();
    state.key='';
    return;
  }
  const key=syncSource(video,state);
  const now=performance.now();
  const {host,shadow}=state;
  if(!key || dismissed.has(key) || document.hidden ||
      (state.menu.hidden && !state.hover && now>=state.until && !shadow.activeElement?.matches(':focus-visible'))){
    if(host.isConnected)host.remove();
    return;
  }
  const box=rect || video.getBoundingClientRect();
  const full=document.fullscreenElement;
  const visible=!video.closest('[aria-hidden="true"]') &&
    box.width>=128 && box.height>=50 && box.bottom>40 && box.right>110 &&
    box.top<innerHeight && box.left<innerWidth && (!full || full.contains(video));
  if (!visible) {if(host.isConnected)host.remove();return;}
  const parent=full || video.closest('dialog[open]') || document.documentElement;
  if(host.parentNode!==parent)parent.append(host);
  const inset = storyViewer() ? Math.min(80, box.height/4) : 8;
  const left=Math.max(4,box.left+8),top=Math.max(4,box.top+inset);
  const height=Math.max(50,Math.min(320,innerHeight-top-56));
  if(state.left!==left){host.style.setProperty('left',left+'px','important');state.left=left;}
  if(state.top!==top){host.style.setProperty('top',top+'px','important');state.top=top;}
  if(state.height!==height){state.menu.style.maxHeight=height+'px';state.height=height;}
}

document.addEventListener('pointerdown',event=>{
  for(const state of overlays.values()){
    if(!state.menu.hidden && !event.composedPath().includes(state.host))state.hideMenu();
  }
},true);
document.addEventListener('keydown',event=>{
  if(event.key!=='Escape')return;
  for(const state of overlays.values()){
    if(state.menu.hidden)continue;
    state.hideMenu();state.button.focus();event.stopPropagation();event.preventDefault();
  }
},true);
let pointerTimer=0, pointerX=0, pointerY=0, lastPointer=-100;
function revealAt(event){
  if(!inView.size || document.hidden)return;
  pointerX=event.clientX;
  pointerY=event.clientY;
  if(pointerTimer)return;
  // Coalesce mouse events, including a final update after the pointer stops.
  pointerTimer=setTimeout(()=>{
    pointerTimer=0;
    if(document.hidden)return;
    lastPointer=performance.now();
    const hits=[];
    for(const video of inView){
      const state=overlays.get(video);
      if(!state || !video.isConnected || (current && video!==current))continue;
      const box=video.getBoundingClientRect();
      if(pointerX>=box.left && pointerX<box.right && pointerY>=box.top && pointerY<box.bottom)
        hits.push({video,state,box});
    }
    for(const {video,state,box} of hits){
      reveal(state);
      if(!state.host.isConnected)position(video,state,box);
    }
  },Math.max(0,80-(performance.now()-lastPointer)));
}
document.addEventListener('pointermove',revealAt,{passive:true,capture:true});
document.addEventListener('pointerdown',revealAt,{passive:true,capture:true});
function refresh(){
  frame=0;
  if(document.hidden)return;
  for(const video of overlays.keys())if(!video.isConnected)detach(video);
  const next=activeMedia();
  if(current && current!==next){
    const old=overlays.get(current);
    if(old){
      old.host.remove();
      old.menu.hidden=true;
      old.key='';
      old.revision++;
    }
  }
  current=next;
  if(current)attach(current);
  if(current)position(current,overlays.get(current));
  else for(const video of inView){
    const state=overlays.get(video);
    if(state)position(video,state);
  }
}

const observedRoots=new WeakSet();
function observePlayers(root){
  if(observedRoots.has(root))return;
  observedRoots.add(root);
  root.addEventListener('loadstart',e=>{
    if(!(e.target instanceof HTMLVideoElement))return;
    protectedVideos.delete(e.target);
    mediaStarted.set(e.target,performance.now());
    const state=overlays.get(e.target);
    if(state){
      if(state.key && youtubeUrl(e.target)===state.key)return;
      state.host.remove();
      state.request=null;
      state.key='';
      state.hideMenu();
      state.revision++;
    }
    watchPlaylists();
  },true);
  root.addEventListener('encrypted',e=>{
    if(e.target instanceof HTMLVideoElement){
      protectedVideos.add(e.target);
      overlays.get(e.target)?.host.remove();
    }
  },true);
  root.addEventListener('playing',e=>{
    const video=e.target;
    if(!(video instanceof HTMLVideoElement))return;
    attach(video);
    reveal(overlays.get(video));
    scheduleRefresh();
  },true);
  root.addEventListener('loadedmetadata',e=>{
    if(e.target instanceof HTMLVideoElement){
      watch(e.target);
      if(isYoutube || !e.target.paused)attach(e.target);
      scheduleRefresh();
    }
  },true);
  if(isInstagram){
    root.addEventListener('load',e=>{
      if(!isPhoto(e.target))return;
      watch(e.target);
      if(inView.has(e.target))scheduleRefresh();
    },true);
  }
  for(const media of root.querySelectorAll(isInstagram?'video,img':'video')){
    watch(media);
    if(!isPhoto(media) && (!media.paused || youtubeUrl(media)))attach(media);
  }
  // Standard video events are captured above. Only nonstandard players need
  // shadow-root discovery. Never traverse whole comment/chat subtrees on updates.
  if(isYoutube || isInstagram)return;
  root.addEventListener('pointerover',event=>{
    for(const node of event.composedPath()){
      if(node instanceof ShadowRoot)observePlayers(node);
      if(node instanceof HTMLVideoElement && node.readyState>0 && !overlays.has(node)){
        attach(node);scheduleRefresh();
      }
    }
  },{passive:true,capture:true});
  const observer=new MutationObserver(records=>{
    for(const record of records)for(const node of record.addedNodes){
      if(node.shadowRoot)observePlayers(node.shadowRoot);
      if(node instanceof HTMLVideoElement && !node.paused){attach(node);scheduleRefresh();}
    }
  });
  observer.observe(root,{subtree:true,childList:true});
  // Find existing custom players in small idle slices, without blocking playback.
  const walker=document.createTreeWalker(root,NodeFilter.SHOW_ELEMENT);
  function findShadowPlayers(deadline){
    if(root!==document && !root.host.isConnected)return;
    for(let i=0;i<200 && (i===0 || deadline.timeRemaining()>1);++i){
      const node=walker.nextNode();
      if(!node)return;
      if(node.shadowRoot)observePlayers(node.shadowRoot);
    }
    requestIdleCallback(findShadowPlayers);
  }
  if(typeof requestIdleCallback==='function')requestIdleCallback(findShadowPlayers);
}

function pageChanged(){
  if(isYoutube){
    const player=document.querySelector('#movie_player video');
    if(player && youtubeUrl(player))attach(player);
  }
  scheduleRefresh();
}
document.addEventListener('visibilitychange',()=>{
  if(!document.hidden){pageChanged();return;}
  cancelAnimationFrame(frame);frame=0;
  clearTimeout(pointerTimer);pointerTimer=0;
  for(const state of overlays.values())state.host.remove();
});
document.addEventListener('fullscreenchange',()=>{
  for(const media of inView){
    const state=overlays.get(media);
    if(state)reveal(state);
  }
  scheduleRefresh();
});
if(isYoutube){
  document.addEventListener('yt-navigate-finish',pageChanged);
  document.addEventListener('yt-page-data-updated',pageChanged);
}
addEventListener('popstate',pageChanged);
addEventListener('pageshow',pageChanged);
addEventListener('scroll',()=>{
  if(!inView.size)return;
  for(const video of inView){
    if(overlays.get(video)?.host.isConnected){scheduleRefresh();break;}
  }
},{capture:true,passive:true});
addEventListener('resize',scheduleRefresh,{passive:true});
observePlayers(document);
