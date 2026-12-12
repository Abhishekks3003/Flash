// Query the selected player's public source information only on a menu click.
// A blob URL by itself cannot be opened by the desktop downloader.
(() => {
  document.addEventListener('dm-read-player', event => {
    const video=event.composedPath()[0];
    if(!(video instanceof HTMLVideoElement) || video.mediaKeys)return;
    const links=[];
    const sizes=new Set();
    function levels(list){
      for(let i=0;i<Math.min(list?.length || 0,64);i++){
        const track=list[i];
        if(!track || track.drmInfos?.length || track.encrypted)continue;
        const w=Number(track.width),h=Number(track.height);
        if(Number.isInteger(w) && Number.isInteger(h) && Math.min(w,h)>=32 && Math.max(w,h)<=16384)
          sizes.add(w+'x'+h);
      }
    }
    function add(value,type=''){
      try {
        if(typeof value!=='string' || !value || value.length>11000)return;
        const url=new URL(value,document.baseURI);
        if(!/^https?:$/.test(url.protocol) || url.username || url.password)return;
        if(!/\.(m3u8|mpd|mp4|webm)$/i.test(url.pathname) &&
           !/^(hls|dash|mp4|webm)$|mpegurl|dash\+xml|^video\//i.test(type))return;
        if(!links.includes(url.href) && links.length<8)links.push(url.href);
      }catch{}
    }
    try {
      const el=video.closest('.jwplayer[id]');
      if(el && typeof window.jwplayer==='function'){
        const player=window.jwplayer(el.id);
        if(player?.getContainer?.()?.contains(video)){
          const item=player.getPlaylistItem?.();
          add(item?.file,item?.type);
          for(const s of item?.sources || [])add(s.file,s.type);
          levels(player.getQualityLevels?.());
        }
      }
    }catch{}
    try {
      const el=video.closest('.video-js[id]');
      const player=el && window.videojs?.getPlayer?.(el.id);
      if(player?.el?.()?.contains(video)){
        for(const s of player.currentSources?.() || [])add(s.src,s.type);
        levels(player.qualityLevels?.());
      }
    }catch{}
    try {
      for(const hls of [video.hls,video._hls,window.hls]){
        if(hls?.media===video){
          add(hls.url,'hls');
          levels(hls.levels);
        }
      }
      if(window.player?.media===video)add(window.player.source);
    }catch{}
    for(const player of [video.player,window.player,window.shakaPlayer,window.dashPlayer]){
      try{
        if(player?.getMediaElement?.()===video){
          add(player.getAssetUri?.(),'dash');
          levels(player.getVariantTracks?.());
        }
        if(player?.getVideoElement?.()===video){
          add(player.getSource?.(),'dash');
          levels(player.getBitrateInfoListFor?.('video'));
          levels(player.getRepresentationsByType?.('video'));
        }
      }catch{}
    }
    video.dispatchEvent(new CustomEvent('dm-player-sources',{detail:JSON.stringify({links,sizes:[...sizes]})}));
  },true);
})();
