// Keep media associated with exact Story IDs and post shortcodes in this tab.
(() => {
  const videos = new Map();
  const captions = new Map();
  const owners = new Map();
  const postFormats = new Map();
  function rememberFormats(code,item){
    if(typeof code!=='string' || !/^[\w-]{5,32}$/.test(code) || item.carousel_media || item.edge_sidecar_to_children)return;
    const formats=new Map();
    function add(src,w,h){
      if(typeof src!=='string' || src.length>10500 || !Number.isInteger(w) || !Number.isInteger(h) ||
         Math.min(w,h)<64 || Math.max(w,h)>8192 || !/\.mp4(?:[?#]|$)/i.test(src))return;
      const size=w+'x'+h;
      if(!formats.has(size) && formats.size<10)formats.set(size,src);
    }
    for(const list of [item.video_versions,item.video_resources]){
      if(Array.isArray(list))for(const v of list)add(v?.url || v?.src,v?.width,v?.height);
    }
    // original_width/height can describe the upload, not the served MP4.
    const xml=item.video_dash_manifest || item.dash_info?.video_dash_manifest;
    const manifest=typeof xml==='string' && xml.length<=150000 ? xml : '';
    if(!formats.size && !manifest)return;
    postFormats.set(code,{at:Date.now(),formats,manifest});
    if(postFormats.size>40)postFormats.delete(postFormats.keys().next().value);
  }
  const isStory = () => location.pathname.startsWith('/stories/');
  function remember(item) {
    const id = String(item.pk_id || item.id || item.pk || '').split('_')[0];
    const username=item.user?.username || item.owner?.username;
    const code=item.code || item.shortcode;
    if(item.video_versions || item.video_resources || item.video_dash_manifest || item.dash_info)rememberFormats(code,item);
    if(typeof username==='string' && /^[\w.]{1,30}$/.test(username)){
      if(/^\d{8,30}$/.test(id))owners.set('story/'+id,username);
      if(typeof code==='string' && /^[\w-]{5,32}$/.test(code))owners.set('post/'+code,username);
      while(owners.size>160)owners.delete(owners.keys().next().value);
    }
    if (!/^\d{8,30}$/.test(id)) return;
    const text=item.caption?.text || item.title || (typeof item.caption==='string' && item.caption);
    if(typeof text==='string' && text){
      captions.set(id,text.slice(0,400));
      if(captions.size>80)captions.delete(captions.keys().next().value);
    }
    const variants = Array.isArray(item.video_versions) ? item.video_versions : [];
    const urls = variants.concat(item.video_resources || []).map(v => v?.url || v?.src);
    urls.push(item.video_url);
    for (const value of urls) {
      if (typeof value !== 'string') continue;
      try {
        const url = new URL(value);
        if (url.protocol !== 'https:' || !/(^|\.)(cdninstagram\.com|fbcdn\.net|instagram\.com)$/.test(url.hostname) ||
            !/\.(mp4|webm)$/i.test(url.pathname)) continue;
        videos.set(id,url.href);
        if (videos.size > 80) videos.delete(videos.keys().next().value);
        break;
      } catch {}
    }
  }
  function scan(data) {
    const stack = [data];
    while (stack.length) {
      const item = stack.pop();
      if (!item || typeof item !== 'object') continue;
      if (item.video_versions || item.video_url || item.video_resources || item.image_versions2 || item.video_dash_manifest || item.dash_info) remember(item);
      for (const child of Object.values(item)) {
        if (child && typeof child === 'object') stack.push(child);
      }
    }
  }
  function parse(text) {
    if (typeof text !== 'string' || !/video_versions|video_url|video_resources|image_versions2|video_dash_manifest/.test(text)) return;
    // Preserve IDs larger than JavaScript's safe integer range.
    for (const line of text.split('\n')) {
      try { scan(JSON.parse(line.replace(/("(?:pk|pk_id|id)"\s*:\s*)(\d{16,30})\b/g,'$1"$2"'))); } catch {}
    }
  }
  function relevant(value) {
    try {
      const url = new URL(value,location.href);
      return url.origin === location.origin && /graphql|reels_media|feed\/user|stories|\/clips\/|\/feed\/timeline/.test(url.pathname);
    } catch { return false; }
  }
  const originalFetch = window.fetch;
  window.fetch = function(...args) {
    const result = originalFetch.apply(this,args);
    result.then(response => {
      if (relevant(response.url) && /json/.test(response.headers.get('content-type') || ''))
        response.clone().text().then(parse).catch(()=>{});
    }).catch(()=>{});
    return result;
  };
  const send = XMLHttpRequest.prototype.send;
  XMLHttpRequest.prototype.send = function(...args) {
    this.addEventListener('load',function() {
      if (!relevant(this.responseURL)) return;
      if (this.responseType === 'json') scan(this.response);
      else if (!this.responseType || this.responseType === 'text') parse(this.responseText);
    },{once:true});
    return send.apply(this,args);
  };
  document.addEventListener('dm-post-formats-request',event=>{
    const code=event.detail;
    const hit=postFormats.get(code);
    if(!hit || Date.now()-hit.at>120000)return;
    // Parse only on demand. Separate tracks need the desktop merger, so pass
    // dimensions only, never a video-only DASH URL.
    if(hit.manifest){
      try{
        const xml=new DOMParser().parseFromString(hit.manifest,'application/xml');
        if(!xml.querySelector('parsererror, ContentProtection')){
          for(const track of xml.querySelectorAll('Representation[width][height]')){
            const w=Number(track.getAttribute('width')),h=Number(track.getAttribute('height'));
            const key=w+'x'+h;
            if(Number.isInteger(w) && Number.isInteger(h) && Math.min(w,h)>=64 &&
                Math.max(w,h)<=8192 && !hit.formats.has(key) && hit.formats.size<10)hit.formats.set(key,null);
          }
        }
      }catch{}
      hit.manifest='';
    }
    document.dispatchEvent(new CustomEvent('dm-post-formats-result',{detail:JSON.stringify([code,[...hit.formats]])}));
  });
  document.addEventListener('dm-post-owner-request',event=>{
    const code=event.detail;
    if(typeof code!=='string' || !/^[\w-]{5,32}$/.test(code))return;
    const owner=owners.get('post/'+code);
    if(owner)document.dispatchEvent(new CustomEvent('dm-post-owner-result',{detail:JSON.stringify([code,owner])}));
  });
  document.addEventListener('dm-story-request',event => {
    if (!isStory()) return;
    let id,needLink;
    try { ({id,needLink}=JSON.parse(event.detail)); } catch { return; }
    if (!/^\d{8,30}$/.test(id) || !location.pathname.endsWith('/'+id+'/') && !location.pathname.endsWith('/'+id)) return;
    if (needLink ? !videos.has(id) : !captions.has(id) && !videos.has(id)) {
      for (const node of document.querySelectorAll('script[type="application/json"]')) {
        const text=node.textContent;
        if (text.includes(id)) parse(text);
        if (videos.has(id) || (!needLink && captions.has(id))) break;
      }
    }
    const owner=owners.get('story/'+id);
    if (videos.has(id) || captions.has(id) || owner) document.dispatchEvent(new CustomEvent('dm-story-result',{detail:JSON.stringify([id,videos.get(id),captions.get(id),owner])}));
  });
})();
