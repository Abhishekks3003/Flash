// Share display metadata only. Never expose stream URLs or signatures.
(() => {
  document.addEventListener('dm-short-title-request',event=>{
    const id=event.detail;
    if(typeof id!=='string' || !/^[\w-]{11}$/.test(id))return;
    for(const player of document.querySelectorAll('#shorts-player, #movie_player, .html5-video-player')){
      try {
        if(player.classList.contains('ad-showing'))continue;
        const video=player.getVideoData?.();
        if(video?.video_id && video.video_id!==id)continue;
        const details=player.getPlayerResponse?.()?.videoDetails;
        const title=details?.videoId===id && details.title || (video?.video_id===id && video.title);
        if(typeof title!=='string' || !title.trim())continue;
        document.dispatchEvent(new CustomEvent('dm-short-title-result',{detail:JSON.stringify([id,title.slice(0,400)])}));
        break;
      } catch {}
    }
  });
  const heights = new Map(Object.entries({
    tiny:144, small:240, medium:360, large:480, hd720:720, hd1080:1080,
    hd1440:1440, hd2160:2160, hd2880:2880, hd4320:4320
  }));
  document.addEventListener('dm-quality-request', event => {
    const id=event.detail;
    if(typeof id!=='string' || !/^[\w-]{11}$/.test(id))return;
    const values=new Set();
    const formats=new Map();
    const candidates=[];
    // Only send identity fields for matching responses seen by the worker.
    function track(f){
      if(!f?.url || !f.contentLength)return null;
      let u;
      try{u=new URL(f.url);}catch{return null;}
      if(!u.hostname.endsWith('.googlevideo.com') || !u.searchParams.get('id'))return null;
      return {id:u.searchParams.get('id'),itag:String(f.itag),length:Number(f.contentLength)};
    }
    function readFormats(data){
      if(data?.videoDetails?.videoId!==id || data.videoDetails.isLive)return;
      const streams=data.streamingData;
      const tracks=[...(streams?.formats || []),...(streams?.adaptiveFormats || [])]
        .filter(f=>!f.drmFamilies?.length && !f.licenseInfos?.length && !f.isDrc &&
          !/premium/i.test((f.quality || '')+' '+(f.qualityLabel || '')));
      const audio=tracks.filter(f=>f.mimeType?.startsWith('audio/mp4') && f.contentLength &&
        (!f.audioTrack || f.audioTrack.audioIsDefault)).sort((a,b)=>b.bitrate-a.bitrate)[0];
      for(const f of tracks){
        if(!f.mimeType?.startsWith('video/') || !f.width || !f.height)continue;
        const level=Math.min(f.width,f.height);
        if(level<96 || level>9999)continue;
        values.add(level);
        // Match Flash's MP4 preference. Only estimate when both tracks have
        // declared lengths. The desktop may pick a different codec or bitrate.
        const muxed=!!f.audioQuality || !!f.audioChannels;
        const bytes=Number(f.contentLength)+(muxed?0:Number(audio?.contentLength));
        const rank=(f.mimeType.startsWith('video/mp4')?4:0)+(Number.isSafeInteger(bytes)?2:0)+(!muxed?1:0);
        const tracks=muxed?[track(f)]:[track(f),track(audio)];
        const size=f.width+'x'+f.height;
        if(candidates.length<40 && f.mimeType.startsWith('video/mp4') && tracks.every(Boolean))
          candidates.push({size,tracks});
        if((formats.get(level)?.rank ?? -1)>=rank)continue;
        formats.set(level,{rank,size,bytes});
      }
    }
    for(const player of document.querySelectorAll('#movie_player, #shorts-player, .html5-video-player')){
      try {
        if(player.classList.contains('ad-showing'))continue;
        if(player.getVideoData?.()?.video_id===id)
          for(const name of player.getAvailableQualityLevels?.() || []){
            if(heights.has(name))values.add(heights.get(name));
          }
        readFormats(player.getPlayerResponse?.());
      } catch {}
    }
    if(formats.size<Math.max(2,values.size))try{readFormats(window.ytInitialPlayerResponse);}catch{}
    const rows=[...values].slice(0,32).map(level=>{
      const f=formats.get(level);
      return [level,f?.size,f?.bytes];
    });
    document.dispatchEvent(new CustomEvent('dm-quality-result',{detail:JSON.stringify([id,rows,candidates])}));
  });
})();
