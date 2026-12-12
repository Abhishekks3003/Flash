// Share only the requested video's title and resolution labels with the overlay.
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
    for(const player of document.querySelectorAll('#movie_player, #shorts-player, .html5-video-player')){
      try {
        if(player.getVideoData?.()?.video_id!==id || player.classList.contains('ad-showing'))continue;
        for(const name of player.getAvailableQualityLevels?.() || []){
          if(heights.has(name))values.add(heights.get(name));
        }
        const data=player.getPlayerResponse?.();
        if(data?.videoDetails?.videoId!==id)continue;
        const streams=data.streamingData;
        for(const f of [...(streams?.formats || []),...(streams?.adaptiveFormats || [])]){
          if(f.drmFamilies?.length || f.isDrc || f.quality==='hd1080_premium')continue;
          const m=/^(\d{2,4})p/.exec(f.qualityLabel || '');
          if(m && !/premium/i.test(f.qualityLabel))values.add(Number(m[1]));
        }
      } catch {}
    }
    document.dispatchEvent(new CustomEvent('dm-quality-result',{detail:[id,...values].join(',')}));
  });
})();
