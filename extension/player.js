const isInstagram = /^(www\.|m\.)?instagram\.com$/.test(location.hostname);
const isHotstar = /(^|\.)hotstar\.com$/i.test(location.hostname);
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
  if (isPhoto(media) && !pageOnly) {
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
let overlayTheme='system', nextThemeCheck=0;
function refreshTheme(){
  if(performance.now()<nextThemeCheck)return;
  nextThemeCheck=performance.now()+15000;
  try{
    chrome.runtime.sendMessage({action:'leap-theme'}).then(theme=>{
      if(!['light','dark','system'].includes(theme) || theme===overlayTheme)return;
      overlayTheme=theme;
      for(const {shadow} of overlays.values())shadow.querySelector('section').dataset.theme=theme;
    }).catch(()=>{});
  }catch{}
}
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
  refreshTheme();
  state.timer=setTimeout(function expire(){
    state.timer=0;
    const left=state.until-performance.now();
    if(left>0){state.timer=setTimeout(expire,Math.ceil(left));return;}
    if(!state.drag && state.menu.hidden && !state.hover && !state.shadow.activeElement?.matches(':focus-visible'))state.host.remove();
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
// Keep only the directory and timing of recent transport segments. A single
// .ts file is a fragment, never a substitute for the whole video.
const segmentFolders=new Map();
function rememberResource(r){
  if(!webLink(r.name))return;
  if(/^[^?#]+\.ts(?:[?#]|$)/i.test(r.name) || /^video\/mp2t/i.test(r.contentType)){
    const dir=new URL('.',r.name);
    if(dir.pathname==='/' || dir.username || dir.password)return;
    const previous=segmentFolders.get(dir.href);
    if(previous && previous.last>=r.startTime)return;
    segmentFolders.delete(dir.href);
    segmentFolders.set(dir.href,{last:r.startTime,previous:previous?.last});
    if(segmentFolders.size>32)segmentFolders.delete(segmentFolders.keys().next().value);
    return;
  }
  if(!playlistPattern.test(r.name) && !manifestTypes.test(r.contentType))return;
  const entry=playlistHistory.get(r.name);
  playlistHistory.delete(r.name);
  playlistHistory.set(r.name,{first:entry?.first ?? r.startTime,last:r.startTime});
  if(playlistHistory.size>48)playlistHistory.delete(playlistHistory.keys().next().value);
}
let listeningForPlaylists=false;
function watchPlaylists(){
  if(listeningForPlaylists || isInstagram || isYoutube || typeof PerformanceObserver!=='function')return;
  listeningForPlaylists=true;
  const observer=new PerformanceObserver(list=>{
    if(document.hidden)return;
    for(const r of list.getEntries())rememberResource(r);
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
// Resolve only the selected player's declared media. No fetch, cookies or
// script evaluation. A JSON-LD object must match an existing source/poster.
function declaredMedia(video,base=document.baseURI,doc=document){
  if(video.mediaKeys || video.srcObject)return [];
  const tracks=new Map();
  function link(raw){
    if(!raw || typeof raw!=='string' || raw.length>11000)return '';
    try{
      const u=new URL(raw,base);
      if(!/^https?:$/.test(u.protocol) || u.username || u.password)return '';
      u.hash='';return u.href;
    }catch{return '';}
  }
  function put(raw,type='',label='',height='',width='',rate=''){
    const url=link(raw);
    if(!url || tracks.size>=48)return;
    const path=new URL(url).pathname;
    type=String(type).split(';')[0].toLowerCase();
    const audio=/^audio\//.test(type) || /\.(m4a|mp3|aac|opus|flac|wav|oga)$/i.test(path);
    if(/\.(?:m3u8|mpd|m4s|ts)$/i.test(path) || /mpegurl|dash\+xml/.test(type))return;
    if(!audio && !/^video\//.test(type) && !/\.(?:mp4|webm|mov|m4v|mkv|ogv)$/i.test(path))return;
    const h=Number(height)||Number(/(?:^|\D)(\d{2,4})p?(?:$|[^\d])/i.exec(String(label))?.[1]);
    const size=width && h?Math.min(Number(width),h):h;
    const kbps=Number(rate)>10000?Math.round(Number(rate)/1000):Number(rate);
    const quality=audio?(kbps>0 && kbps<10000?kbps+' kbps':String(label).slice(0,24)):
      (Number.isInteger(size) && size>=32 && size<=16384?size+'p':'');
    if(!quality && tracks.has(url))return;
    tracks.set(url,{kind:'direct',url,type,audio,quality});
  }
  const current=link(video.currentSrc || video.src);
  for(const el of [video,...Array.from(video.querySelectorAll('source')).slice(0,48)]){
    const attr=k=>el.getAttribute(k);
    put(attr('src') || attr('data-src'),attr('type'),attr('label')||attr('data-quality')||attr('size')||attr('res')||'',
        attr('data-height'),attr('data-width'),attr('data-bitrate'));
    put(attr('data-audio-src'),'audio/mp4',attr('data-language')||'','','',attr('data-audio-bitrate'));
  }
  let budget=256000;
  for(const tag of Array.from(doc.querySelectorAll('script[type="application/ld+json"]')).slice(0,12)){
    const raw=tag.textContent;
    if(!raw || (budget-=raw.length)<0)break;
    try{
      const root=JSON.parse(raw);
      const objects=Array.isArray(root)?root:Array.isArray(root?.['@graph'])?root['@graph']:[root];
      for(const obj of objects.slice(0,64)){
        if(obj?.['@type']!=='VideoObject')continue;
        const url=link(obj.contentUrl),poster=link(video.poster);
        if(!(url && (current===url || tracks.has(url))) &&
           !(poster && [obj.thumbnailUrl].flat().some(t=>link(t)===poster)))continue;
        for(const t of [obj,...[obj.encoding,obj.associatedMedia,obj.audio].flat().slice(0,48)]){
          if(!t || t.isAccessibleForFree===false || t.drm)continue;
          put(t.contentUrl,t.encodingFormat || (t['@type']==='AudioObject'?'audio/mp4':''),t.name,t.height,t.width,t.bitrate);
        }
      }
    }catch{}
  }
  return [...tracks.values()].sort((a,b)=>Number(a.audio)-Number(b.audio) ||
    (parseInt(b.quality)||0)-(parseInt(a.quality)||0));
}
function genericSource(video){
  const current=video.currentSrc || video.src;
  if(webLink(current) || current?.startsWith('blob:'))return current;
  return Array.from(video.querySelectorAll('source[src]')).find(s=>webLink(s.src))?.src || '';
}
function otherPlayer(video,playingOnly=false){
  const competing=other=>other!==video && other.currentSrc && (!playingOnly || (!other.paused && !other.ended));
  for(const [other] of overlays){
    if(other.isConnected && !isPhoto(other) && competing(other))return true;
  }
  return Array.from(document.querySelectorAll('video,audio')).some(competing);
}
function playlistRank(url){
  const path=new URL(url).pathname;
  if(/(?:^|[/_.-])(?:ads?|advert|preroll|audio|subtitles?|captions?|text|iframe|trickplay)(?:[/_.-]|$)/i.test(path))return 3;
  if(/(?:master|multivariant|manifest)(?:[._-][^/]*)?\.m3u8$|\.mpd$/i.test(path))return 0;
  return /(?:\d{3,4}p|variant|chunklist)/i.test(path)?2:1;
}
function activePlaylist(video,urls){
  if(otherPlayer(video,true))return '';
  const since=Math.max(mediaStarted.get(video) ?? 0,performance.now()-90000);
  const folders=[...segmentFolders].filter(([,r])=>r.previous>=since);
  if(!folders.length)return '';
  const candidates=[];
  for(const url of new Set(urls)){
    if(!webLink(url) || playlistRank(url)===3 || !/\.m3u8$/i.test(new URL(url).pathname))continue;
    const dir=new URL('.',url);
    if(dir.pathname==='/' || !folders.some(([path])=>path.startsWith(dir.href)))continue;
    candidates.push({url,dir:dir.href,rank:playlistRank(url)});
  }
  const masters=candidates.filter(c=>c.rank===0);
  if(masters.length===1 && candidates.every(c=>c.dir.startsWith(masters[0].dir)))return masters[0].url;
  // Some services call the top-level playlist index.m3u8. Accept only a
  // unique parent of the observed variant directories.
  const parents=candidates.filter(c=>c.rank===1 && candidates.every(other=>
    other===c || (other.dir!==c.dir && other.dir.startsWith(c.dir))));
  if(parents.length===1 && !masters.length)return parents[0].url;
  return candidates.length===1?candidates[0].url:'';
}
function streamTargets(video,key,sizes){
  if(webLink(key))return [key];
  const declared=Array.from(video.querySelectorAll('source[src]'));
  const sources=playerSources(video,sizes);
  for(const s of declared)if(webLink(s.src) && (playlistPattern.test(s.src) || manifestTypes.test(s.type)))sources.push(s.src);
  const unique=[...new Set(sources.filter(url=>!isHotstar || url!==location.href))];
  if(unique.length)return unique;
  const since=(mediaStarted.get(video) ?? 0)-12000;
  const urls=[...playlistHistory].filter(([,r])=>r.last>=since)
    .sort((a,b)=>a[1].first-b[1].first).map(([url])=>url);
  // The master may have been prefetched well before loadstart. Only use
  // that older history if current segments corroborate its directory.
  const matched=activePlaylist(video,playlistHistory.keys());
  if(matched)return [matched];
  if(otherPlayer(video))return [];
  // Master playlists commonly coexist with variants and separate audio.
  for(const url of urls.sort((a,b)=>playlistRank(a)-playlistRank(b))){
    if(playlistRank(url)!==3 && !unique.includes(url))unique.push(url);
  }
  if(!unique.length && !isHotstar && webLink(location.href))unique.push(location.href);
  return unique;
}
async function observedSource(video,key,generic){
  if(!generic || isYoutube || isInstagram || !key.startsWith('blob:') ||
     video.mediaKeys || protectedVideos.has(video) || video.srcObject)return generic;
  if(otherPlayer(video,true))return generic;
  const since=performance.timeOrigin+(mediaStarted.get(video) ?? 0)-12000;
  let rows;
  try{rows=await chrome.runtime.sendMessage({action:'flash-media',since});}catch{return generic;}
  if(!Array.isArray(rows) || !rows.length)return generic;
  const playlists=rows.filter(r=>r.manifest && webLink(r.url) && playlistRank(r.url)!==3);
  if(!generic.url || generic.url===location.href || playlistHistory.has(generic.url)){
    const links=playlists.map(r=>r.url);
    if(playlistHistory.has(generic.url))links.push(generic.url);
    const matched=activePlaylist(video,links);
    if(matched)return {...generic,kind:'stream',url:matched};
  }
  if(otherPlayer(video))return generic;
  if(playlists.length){
    const masters=playlists.filter(r=>playlistRank(r.url)===0);
    const candidates=masters.length?masters:playlists;
    if(candidates.length===1 && (generic.url===location.href || !generic.url ||
       generic.alternatives?.includes(candidates[0].url)))return {...generic,kind:'stream',
         url:candidates[0].url,alternatives:[generic.url,...(generic.alternatives||[])]
           .filter(u=>u && u!==location.href && u!==candidates[0].url)};
    return generic;
  }
  if(rows.length===1 && !rows[0].manifest && (generic.url===rows[0].url || !generic.url || generic.url===location.href))
    return {kind:'direct',url:rows[0].url,type:rows[0].type};
  return generic;
}
function genericRequest(video,key,sizes){
  if(isPhoto(video) || youtubeUrl(video) || (isInstagram && instagramLink(video)))return null;
  const [url='',...alternatives]=streamTargets(video,key,sizes);
  const declared=Array.from(video.querySelectorAll('source')).find(s=>s.src===url);
  const type=declared?.type || video.getAttribute('type') ||
    performance.getEntriesByName(url,'resource').at(-1)?.contentType || '';
  const stream=!webLink(key) || playlistPattern.test(url) || manifestTypes.test(type);
  if(stream && webLink(key) && sizes)playerSources(video,sizes);
  const request={url,kind:stream?'stream':'direct',type,alternatives:alternatives.slice(0,6)};
  if(stream && isHotstar)request.watchPage=location.origin+location.pathname;
  return request;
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
    if(result?.cold && qualityLookups.get(key)===entry)qualityLookups.delete(key);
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
async function desktopQualities(message,identity=''){
  const key=JSON.stringify([message.kind || 'page',message.url,message.page,identity]);
  const read=()=>chrome.runtime.sendMessage({...message,list:true,alternatives:undefined});
  const result=await cachedQualities(key,read);
  // A click can join a hover probe just as it discovers Flash is closed.
  if(!message.warm && result?.cold)return cachedQualities(key,read);
  return result;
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

function youtubeLevels(video,url,formats,candidates){
  const levels=new Set();
  if(!isYoutube || !youtubeUrl(video))return levels;
  const id=new URL(url).searchParams.get('v');
  function collect(event){
    if(typeof event.detail!=='string' || event.detail.length>12000)return;
    let data;
    try{data=JSON.parse(event.detail);}catch{return;}
    if(data?.[0]!==id || !Array.isArray(data[1]))return;
    if(Array.isArray(data[2]))for(const candidate of data[2].slice(0,40)){
      if(validSize(candidate?.size) && Array.isArray(candidate.tracks))candidates.push(candidate);
    }
    for(const row of data[1].slice(0,32)){
      if(!Array.isArray(row))continue;
      const [level,size,bytes]=row;
      if(!Number.isInteger(level) || level<96 || level>9999)continue;
      levels.add(level);
      if(validSize(size) && Math.min(...size.split('x').map(Number))===level)
        formats.set(level,{size,bytes:Number.isSafeInteger(bytes) && bytes>0?bytes:0});
    }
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
  host.style.cssText = 'all:initial;position:fixed!important;left:0!important;top:0!important;z-index:2147483647!important;pointer-events:none!important;overflow:visible!important;display:block!important;width:max-content!important;height:auto!important;';
  const shadow = host.attachShadow({mode:'closed'});
  shadow.innerHTML = `
    <style>
      section {--bg:rgba(26,28,32,.97);--fg:#fafbff;--muted:#c3cbd8;--line:#ffffff38;--hover:#ffffff20;--accent:#81beff;color-scheme:dark}
      section[data-theme=light] {--bg:rgba(255,255,255,.98);--fg:#16191e;--muted:#495569;--line:#10294a32;--hover:#dcecff;--accent:#005fcf;color-scheme:light}
      @media(prefers-color-scheme:light){
        section[data-theme=system] {--bg:rgba(255,255,255,.98);--fg:#16191e;--muted:#495569;--line:#10294a32;--hover:#dcecff;--accent:#005fcf;color-scheme:light}
      }
      .bar,.sizes,.preview {background:var(--bg);color:var(--fg);border:1px solid var(--line);border-radius:11px;box-shadow:0 5px 20px #0004;font:13px/18px "Segoe UI",system-ui}
      .bar {display:flex;width:max-content;pointer-events:auto;align-items:stretch;overflow:hidden;padding:3px}
      button {display:inline-flex;align-items:center;gap:6px;white-space:nowrap;border:0;background:transparent;color:inherit;padding:5px 9px;font:500 13px/18px "Segoe UI",system-ui;cursor:pointer;border-radius:7px}
      button:hover,button:focus-visible,.grip:hover {background:var(--hover)}
      button:focus-visible {outline:2px solid var(--accent);outline-offset:-2px}
      .bar button:first-of-type {background:#006fea;color:white}
      .bar button:first-of-type:hover {background:#1083fa}
      .bar button:first-of-type:active {background:#005ac2}
      button:disabled {opacity:.75;cursor:wait}
      .close {font-size:18px;padding-inline:7px}
      .grip {display:grid;place-items:center;cursor:grab;touch-action:none;user-select:none;width:16px;color:var(--muted);border-radius:6px}
      .grip::before {content:"";width:10px;height:15px;background:radial-gradient(circle,currentColor 1px,transparent 1.4px) 0 0/5px 5px}
      .grip:active {cursor:grabbing}
      .label {max-width:min(240px,45vw);overflow:hidden;text-overflow:ellipsis}
      .chevron {display:none;flex:none;pointer-events:none}
      .choose .chevron {display:block}
      .choose[aria-expanded=true] .chevron {transform:rotate(180deg)}
      .preview {position:absolute;bottom:calc(100% + 7px);pointer-events:none;box-sizing:border-box;width:max-content;max-width:min(232px,94vw);padding:10px 13px}
      .preview.below {bottom:auto;top:calc(100% + 7px)}
      .preview span {color:var(--accent);margin-left:9px}
      .preview small:not([hidden]) {display:block;color:var(--muted);font-size:12px;margin-top:2px}
      .sizes {position:absolute;top:calc(100% + 5px);box-sizing:border-box;width:min(206px,94vw);padding:5px;overflow:auto;overscroll-behavior:contain;scrollbar-width:thin}
      .sizes.above {top:auto;bottom:calc(100% + 5px);transform-origin:bottom right}
      .sizes button {display:flex;width:100%;justify-content:space-between;padding:7px 10px;font-variant-numeric:tabular-nums}
      .sizes small {color:var(--muted);font:12px "Segoe UI",system-ui}
      .sizes div {padding:7px 10px;color:var(--accent)}
      .sizes[hidden],.preview[hidden]{display:none!important}
      .sizes:not([hidden]){display:block!important;pointer-events:auto}
      @media(prefers-reduced-motion:no-preference){
        button,.grip {transition:background-color .15s ease,opacity .15s ease}
        .chevron {transition:transform .18s cubic-bezier(.2,.8,.2,1)}
        .bar {animation:appear .14s ease-out}
        .sizes.above,.preview:not(.below) {--offset:4px}
        .sizes:not([hidden]),.preview:not([hidden]) {animation:enter .17s cubic-bezier(.2,.8,.2,1)}
        @keyframes appear {from {opacity:0} to {opacity:1}}
        @keyframes enter {from {opacity:0;transform:translateY(var(--offset,-4px))} to {opacity:1;transform:none}}
      }
    </style>
    <section data-theme="${overlayTheme}"><div class="bar" role="group" aria-label="Video download">
      <span class="grip" title="Drag to move · Double-click to reset"></span>
      <button type="button"><span class="label">Download video</span><svg class="chevron" width="14" height="14" viewBox="0 0 16 16" aria-hidden="true" focusable="false"><path d="M3.5 5.75 8 10.25 12.5 5.75" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/></svg></button>
      <button type="button" class="close" aria-label="Hide for this video" title="Hide for this video">×</button>
    </div><div class="preview" id="dm-preview" role="tooltip" hidden><strong></strong><span></span><small></small></div>
    <div class="sizes" role="group" aria-label="Video quality" hidden></div></section>`;
  const button = shadow.querySelector('button');
  const label = shadow.querySelector('.label');
  const caption = isPhoto(video) ? 'Download photo' : 'Download video';
  label.textContent = caption;
  const state = {host,shadow,button,label,caption,key:'',until:0,revision:0,menuRevision:0};
  button.classList.toggle('choose',!isPhoto(video));
  const menu=shadow.querySelector('.sizes');
  state.menu=menu;
  const grip=shadow.querySelector('.grip');
  grip.addEventListener('pointerdown',e=>{
    if(!e.isPrimary || e.button!==0)return;
    e.preventDefault();
    grip.setPointerCapture(e.pointerId);
    state.hidePreview();
    if(!menu.hidden)state.hideMenu();
    state.drag={id:e.pointerId,dx:e.clientX-state.left,dy:e.clientY-state.top};
  });
  grip.addEventListener('pointermove',e=>{
    const drag=state.drag;
    if(!drag || drag.id!==e.pointerId)return;
    e.stopPropagation();
    drag.x=e.clientX-drag.dx;
    drag.y=e.clientY-drag.dy;
    if(!drag.frame)drag.frame=requestAnimationFrame(()=>{
      drag.frame=0;
      if(state.drag===drag)position(video,state);
    });
  });
  grip.addEventListener('lostpointercapture',e=>{
    if(state.drag?.id!==e.pointerId)return;
    if(state.drag.frame){
      cancelAnimationFrame(state.drag.frame);
      position(video,state);
    }
    state.drag=null;
    reveal(state);
  });
  grip.addEventListener('click',e=>e.stopPropagation());
  grip.addEventListener('dblclick',()=>{state.anchor=null;position(video,state);});
  bindPreview(video,state);
  // Reuse the current player's metadata between hover and click. Never cache
  // missing levels while the player is still starting or switching videos.
  let playerSnapshot;
  function playerOptions(url){
    if(playerSnapshot?.url===url && performance.now()<playerSnapshot.until)return playerSnapshot;
    const formats=new Map(),candidates=[];
    const levels=youtubeLevels(video,url,formats,candidates);
    const result={url,formats,candidates,levels,until:performance.now()+2500};
    if(levels.size>1)playerSnapshot=result;
    return result;
  }
  if(isYoutube){
    let warmed='',until=0;
    state.warmQualities=(downloadIntent=true)=>{
      const url=state.key;
      if(!url || (url===warmed && performance.now()<until) || !menu.hidden ||
         button.disabled || document.hidden || !host.isConnected || youtubeUrl(video)!==url)return;
      // A complete list of player labels still lacks the signed download
      // addresses. Prepare those only when the user approaches this button.
      if(playerOptions(url).levels.size>1 && !downloadIntent)return;
      warmed=url;
      until=performance.now()+90000;
      desktopQualities({url,page:'',warm:true}).then(result=>{
        if(!result?.sizes?.length && warmed===url)until=performance.now()+5000;
      }).catch(()=>{if(warmed===url)until=performance.now()+5000;});
    };
    for(const name of ['pointerenter','focus','pointerdown']){
      button.addEventListener(name,e=>{if(e.isTrusted)state.warmQualities();});
    }
  }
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
      const picked=item.dataset.size || size;
      download(e,picked,item.trackSize===picked?item.tracks:null);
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
      state.warmQualities?.();
      // Draw the menu synchronously. Neither the page nor the native bridge
      // has to respond before the user gets a visible, clickable Auto option.
      const status=notice('Loading qualities…');
      const revision=++state.menuRevision;
      state.request=null;
      state.playerLevels=null;
      const direct=storyViewer() || (!youtubeUrl(video) && webLink(url) &&
        !playlistPattern.test(url) && (!isInstagram || /\.(mp4|webm)(?:[?#]|$)/i.test(url)));
      const auto=option(direct?'Original':'Auto',direct?'Current stream':'Best available','',url);
      menu.prepend(auto);
      const draw=()=>{
        if(menu.hidden || revision!==state.menuRevision)return;
        loadOptions(url,revision,status,auto).catch(()=>{
          if(!menu.hidden && revision===state.menuRevision)status.textContent='Quality lookup failed. Try Auto or refresh this tab.';
        });
      };
      if(youtubeUrl(video))draw();
      else requestAnimationFrame(draw);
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
    let generic=genericRequest(video,url,playerSizes);
    if(generic && url.startsWith('blob:')){
      generic=await observedSource(video,url,generic);
      if(menu.hidden || revision!==state.menuRevision || source(video)!==url)return;
    }
    state.request=generic;
    if(generic && !isInstagram && !isYoutube && !protectedVideos.has(video)){
      const tracks=declaredMedia(video);
      for(const track of tracks){
        if(track.url===url || track.url===generic.url)continue;
        const item=option(track.audio?'Audio':track.quality || 'Video',
          track.audio?track.quality || 'Audio file':track.type.split('/')[1]?.toUpperCase() || 'Direct file',
          '',url,{kind:'direct',type:track.type,url:track.url});
        item.title=new URL(track.url).hostname;
      }
    }
    if(storyViewer() || generic?.kind==='direct' || (isInstagram && !page && /\.(mp4|webm)(?:[?#]|$)/i.test(url))){
      auto.firstChild.textContent='Original';
      auto.querySelector('small').textContent=video.videoWidth && video.videoHeight ?
        video.videoWidth+' × '+video.videoHeight : 'Current stream';
      status.remove();
      return;
    }
    if(generic?.kind==='stream'){
      auto.firstChild.textContent='Auto';
      auto.querySelector('small').textContent='Best available';
      if(!generic.url){
        status.textContent='No playlist found. Play the video for a few seconds and reopen this menu.';
        auto.remove();
        return;
      }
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
    const snapshot=playerOptions(url);
    const {formats,candidates}=snapshot;
    const levels=new Set(snapshot.levels);
    if(isYoutube && !levels.size && video.videoWidth && video.videoHeight){
      levels.add(Math.min(video.videoWidth,video.videoHeight));
    }
    const rows=new Map();
    function detail(level,size){
      const track=formats.get(level);
      if(track?.bytes && track.size===size)return '≈ '+displayBytes(track.bytes);
      return size?size.replace('x',' × '):'Player';
    }
    // Keep the flexible level selector until the desktop confirms exact dimensions.
    for(const level of [...levels].sort((a,b)=>b-a)){
      const size=formats.get(level)?.size;
      const row=option(level+'p',detail(level,size),'0x'+level,url);
      row.title='Player option'+(size?' · '+size.replace('x',' × '):'')+' · Select now to try this quality';
      rows.set(level,row);
    }
    const instant=isYoutube && levels.size>1;
    if(instant){
      state.playerLevels=[...levels].sort((a,b)=>b-a);
      status.remove();
    }else{
      status.textContent=levels.size?'Looking for more qualities…':'Loading qualities…';
      menu.append(status);
    }
    const matched=new Set();
    async function matchTracks(){
      if(!candidates.length)return;
      let indexes;
      try{indexes=await chrome.runtime.sendMessage({action:'flash-renditions',candidates});}catch{}
      if(menu.hidden || revision!==state.menuRevision || source(video)!==url)return;
      for(const i of indexes || []){
        const {size,tracks}=candidates[i];
        const level=Math.min(...size.split('x').map(Number));
        const row=rows.get(level);
        if(!row || matched.has(level))continue;
        matched.add(level);
        row.dataset.size=row.trackSize=size;
        row.tracks=tracks;
        row.title='Browser stream · '+size.replace('x',' × ');
        row.querySelector('small').textContent='≈ '+displayBytes(tracks.reduce((n,t)=>n+t.length,0));
      }
    }
    const matching=matchTracks();
    if(instant){
      const verify=document.createElement('button');
      verify.type='button';
      verify.textContent='Check downloadable formats';
      verify.style.color='var(--accent)';
      verify.onclick=e=>{
        e.stopPropagation();
        if(!e.isTrusted || menu.hidden || revision!==state.menuRevision || source(video)!==url)return;
        status.textContent='Checking downloads…';
        verify.replaceWith(status);
        verifyOptions();
      };
      menu.append(verify);
      await matching;
      if(matched.size===levels.size)verify.remove();
      return;
    }
    await verifyOptions();
    async function verifyOptions(){
      const [result]=await Promise.all([
        desktopQualities({url,page}).catch(()=>({error:'Refresh this tab to reconnect the extension.'})),matching
      ]);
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
        if(matched.has(level))continue;
        const old=rows.get(level);
        if(old && !levels.has(level))continue;
        if(old){
          old.querySelector('small').textContent=detail(level,size);
          old.title=w+' × '+h+(formats.get(level)?.bytes?' · Size estimated from player':'');
          old.dataset.size=size;
        }else{
          const row=option(level+'p',w+' × '+h,size,url);
          const next=[...rows.keys()].filter(k=>k<level).sort((a,b)=>b-a)[0];
          if(next)menu.insertBefore(row,rows.get(next));
          rows.set(level,row);
        }
        levels.delete(level);
      }
      // A playback level alone does not confirm a matching downloadable stream.
      if(isYoutube)for(const level of levels)if(!matched.has(level))rows.get(level)?.remove();
      state.playerLevels=null;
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
  async function download(event,size='',tracks=null) {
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
      const storyId = story && (location.pathname.match(/\/stories\/[\w.]+\/(\d+)/)?.[1] ||
        url.match(/\/stories\/[\w.]+\/(\d+)\//)?.[1]);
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
      const page = isInstagram && !story && (isPhoto(video) || /\.mp4(?:[?#]|$)/i.test(target))
        ? instagramLink(video, true) : '';
      let generic=state.request || genericRequest(video,url);
      // Auto can be clicked before the menu lookup finishes, or before a
      // playlist arrives. Recheck the active player before handing off.
      if(generic && url.startsWith('blob:') &&
         (!state.request || !generic.url || generic.url===location.href)){
        generic=await observedSource(video,url,genericRequest(video,url));
        if(revision!==state.revision)return;
        if(source(video)!==url || !generic?.url){
          button.disabled=false;
          label.textContent=caption;
          notice('Play the video and reopen the menu to refresh its source.');
          return;
        }
      }
      let timeout,result;
      try {
        result = generic && !generic.url ? {error:'Stream unavailable'} :
          await Promise.race([
            chrome.runtime.sendMessage({url:target, story, storyId, page, size,tracks,levels:state.playerLevels,title:mediaTitle(video,details),...generic,alternatives:undefined}),
            new Promise(resolve=>{
              timeout=setTimeout(()=>resolve({timeout:true,error:'Desktop did not reply. Check the tray or try again.'}),12000);
            })
          ]);
      } finally {clearTimeout(timeout);}
      if (revision !== state.revision) return;
      button.title = result?.ok ? 'Flash Download Manager' : result?.error || 'Connection failed';
      if (result?.cancelled) label.textContent = 'Cancelled';
      else if (result?.ok) label.textContent = 'Sent to app';
      else if (result?.timeout) label.textContent = 'No reply · retry';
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
      (!state.drag && state.menu.hidden && !state.hover && now>=state.until && !shadow.activeElement?.matches(':focus-visible'))){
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
  const w=host.offsetWidth,h=host.offsetHeight;
  const right=Math.max(4,Math.min(innerWidth-w-4,box.right-w-8));
  const bottom=Math.max(4,Math.min(innerHeight-h-4,box.bottom-h-8));
  const x0=Math.min(right,Math.max(4,box.left+8));
  const y0=Math.min(bottom,Math.max(4,box.top+8));
  const ratio=(v,a,b)=>b>a?Math.max(0,Math.min(1,(v-a)/(b-a))):0;
  const drag=state.drag;
  if(drag && drag.x!=null)
    state.anchor={x:ratio(drag.x,x0,right),y:ratio(drag.y,y0,bottom)};
  const left=state.anchor?x0+state.anchor.x*(right-x0):right;
  const top=state.anchor?y0+state.anchor.y*(bottom-y0):Math.min(bottom,Math.max(4,box.top+inset));
  const below=innerHeight-top-h;
  const above=below<330 && top>below;
  const height=Math.max(50,Math.min(320,(above?top:below)-20));
  state.menu.classList.toggle('above',above);
  const menuLeft=Math.max(4-left,Math.min(w-206,innerWidth-left-210));
  if(state.menuLeft!==menuLeft){state.menu.style.left=menuLeft+'px';state.menuLeft=menuLeft;}
  if(state.left!==left || state.top!==top){
    host.style.setProperty('transform',`translate3d(${left}px,${top}px,0)`,'important');
    state.left=left;
    state.top=top;
  }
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
let nextWatchProbe=0,lastWatchProbe='';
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
      if(event.isTrusted && state.warmQualities && !state.drag){
        const near=pointerX>=state.left-48 && pointerX<=state.left+260 &&
          pointerY>=state.top-40 && pointerY<=state.top+80;
        // Start early on an actively watched video. In feeds, Shorts and
        // embeds only warm near the button to avoid probing unrelated clips.
        const watch=window===top && location.pathname==='/watch' && !video.paused &&
          state.key && state.key!==lastWatchProbe && performance.now()>=nextWatchProbe &&
          youtubeUrl(video)===state.key;
        if(watch){lastWatchProbe=state.key;nextWatchProbe=performance.now()+30000;}
        if(near || watch)state.warmQualities(near);
      }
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
      old.button.setAttribute('aria-expanded','false');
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
