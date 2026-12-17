import hashlib
import json
import re
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

driver = Path(sys.argv[1]).resolve()
payload = bytes(range(256))*32768
seen = []
session_headers = []
class Local(BaseHTTPRequestHandler):
    def log_message(self,*args): pass
    def do_GET(self):
        url=self.path
        r=self.headers.get('Range','')
        seen.append((url,r,self.headers.get('If-Range')))
        if url.startswith('/sports/'):
            cookies = set(self.headers.get('Cookie', '').split('; ')) - {''}
            session_headers.append((url,cookies))
            if url.startswith('/sports/full') and cookies != {'stream=clip','policy=abc=='}:
                self.send_error(403)
                return
        if url=='/sports/start.m3u8':
            self.send_response(302)
            self.send_header('Location','master.m3u8?start=10')
            self.send_header('Set-Cookie','stream=old; Path=/sports/')
            self.end_headers()
            return
        if url=='/clip.mp4?oe=1':
            self.send_error(403)
            return
        if url=='/redirect':
            self.send_response(302)
            self.send_header('Location','/clip.mp4?oe=2')
            self.end_headers()
            return
        if url=='/busy' and sum(x[0]==url for x in seen)==1:
            self.send_error(503)
            return
        if url=='/missing':
            self.send_error(404)
            return
        if url=='/pause.m3u8':
            data=('#EXTM3U\n#EXT-X-TARGETDURATION:3\n'+''.join(
                f'#EXT-X-BYTERANGE:{length}@{start}\n#EXTINF:0.25,\n/v.mp4\n'
                for start,length in pieces)+'#EXT-X-ENDLIST\n').encode()
        elif url=='/video.m3u8':
            data=b'#EXTM3U\n#EXT-X-TARGETDURATION:3\n#EXTINF:2,\n/v.mp4\n#EXT-X-ENDLIST\n'
        elif url=='/sports/master.m3u8?start=10':
            data=(b'#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=400000,RESOLUTION=1280x720\nsmall.m3u8\n'
                  b'#EXT-X-STREAM-INF:BANDWIDTH=900000,RESOLUTION=1920x1080\nfull.m3u8\n')
        elif url=='/sports/full.m3u8':
            data=Path('full.m3u8').read_bytes()
        elif re.fullmatch(r'/sports/full[0-9]+\.ts',url):
            data=Path(url.split('/')[-1]).read_bytes()
        elif url=='/test.mpd':
            data=b'<MPD type="static" mediaPresentationDuration="PT2S"><Period><AdaptationSet contentType="video"><Representation bandwidth="100000" width="160" height="90"><BaseURL>v.mp4</BaseURL></Representation></AdaptationSet><AdaptationSet contentType="audio"><Representation bandwidth="96000"><BaseURL>a.mp4</BaseURL></Representation></AdaptationSet></Period></MPD>'
        elif url in ('/v.mp4','/a.mp4'):
            data=Path(url[1:]).read_bytes()
        else:
            data=payload[:512*1024] if url in ('/drop','/changed') else payload
        total=len(data)
        first=url in ('/drop','/changed') and sum(x[0]==url for x in seen)==1
        if url=='/changed' and not first:r=''
        if r:
            match=re.fullmatch(r'bytes=(\d+)-(\d*)',r)
            start=int(match[1]);end=int(match[2] or total-1)
            if url=='/v.mp4' and start:time.sleep(.25)
            self.send_response(206)
            self.send_header('Content-Range',f'bytes {start}-{end}/{total}')
            data=data[start:end+1]
        else:self.send_response(200)
        if url=='/sports/master.m3u8?start=10':
            self.send_header('Set-Cookie','stream=clip; Path=/sports/; HttpOnly; Max-Age=600')
            self.send_header('Set-Cookie','policy=abc==; Domain=.127.0.0.1; Path=/sports')
            self.send_header('Set-Cookie','expired=bad; Path=/; Max-Age=0')
            self.send_header('Set-Cookie','private=bad; Path=/other/')
            self.send_header('Set-Cookie','secure=bad; Secure; Path=/')
            self.send_header('Set-Cookie','invalid=bad; Domain=elsewhere.example; Path=/')
        self.send_header('ETag','"different"' if url=='/changed' and not first else '"v1"')
        self.send_header('Content-Length',str(len(data)))
        self.end_headers()
        try:
            # A slow redirect without Accept-Ranges still supports ranges.
            if url=='/large' or url=='/clip.mp4?oe=2':
                for i in range(0,len(data),65536):
                    self.wfile.write(data[i:i+65536])
                    time.sleep(.006 if url=='/large' else .018)
            else:self.wfile.write(data[:65536] if first else data)
        # Pausing or splitting a range can close a socket before its old end.
        except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):pass

def run(*args,ok=True):
    result=subprocess.run(args,timeout=45,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    assert (result.returncode==0)==ok,(args,result.returncode,result.stderr[:400])
    return result.stdout

def probe(file):
    return json.loads(run('ffprobe','-v','error','-show_streams','-of','json',file))['streams']

def verify(file,inputs):
    streams=probe(file)
    assert len(streams)==len(inputs)
    for stream,ref in zip(streams,inputs):
        original=probe(ref)[0]
        assert stream['codec_name']==original['codec_name']
        for field in ['start_time','duration']:
            assert abs(float(stream[field])-float(original[field]))<0.002,(field,stream[field],original[field])
    run('ffmpeg','-v','error','-xerror','-i',file,'-f','null','-')

with tempfile.TemporaryDirectory() as folder, ThreadingHTTPServer(('127.0.0.1',0),Local) as server:
    import os
    prior=os.getcwd()
    os.chdir(folder)
    threading.Thread(target=server.serve_forever,daemon=True).start()
    base=f'http://127.0.0.1:{server.server_port}/'
    try:
        run(driver,'rules')
        run(driver,'history',str(Path(folder)/'test.dat'),str(Path(folder)/'never-download.bin'))
        print('PASS isolated history, settings reset and manual restart policy',flush=True)
        print('PASS priority, scheduler, connection limits and relink guards',flush=True)
        for mode,path in [('signed','clip.mp4'),('interrupt','large')]:
            run(driver,mode,base+path,mode)
            assert Path(mode).read_bytes()==payload
            print('PASS',mode,flush=True)
        for key in ['redirect','busy','drop','changed','missing']:
            run(driver,'file',base+key,key,ok=key not in ['changed','missing'])
            if key=='missing':assert not Path(key).exists()
            elif key=='changed':assert Path(key+'.part').stat().st_size==65536 and not Path(key).exists()
            else:
                expected=payload[:524288] if key=='drop' else payload
                assert hashlib.sha256(Path(key).read_bytes()).digest()==hashlib.sha256(expected).digest()
            if key=='drop':assert ('/drop','bytes=65536-','"v1"') in seen
            if key=='redirect':assert sum(bool(r) for u,r,t in seen if u=='/clip.mp4?oe=2')>1
            print('PASS',key,flush=True)
        for name,src,codec in [('v','testsrc2=size=160x90:rate=24','libx264'),('a','sine=frequency=440','aac')]:
            run('ffmpeg','-v','error','-f','lavfi','-i',src,'-t','2','-c',codec,'-movflags','empty_moov+default_base_moof+frag_keyframe','-frag_duration','500000',name+'.mp4')
        run(driver,'mux','v.mp4','a.mp4','combined.mp4')
        verify('combined.mp4',['v.mp4','a.mp4'])
        print('PASS native fragmented MP4 mux and stream timings',flush=True)
        for name,tracks in [('test.mpd',['v.mp4','a.mp4']),('video.m3u8',['v.mp4'])]:
            run(driver,'media',base+name,name+'.mp4')
            verify(name+'.mp4',tracks)
            print('PASS',name,flush=True)
        run('ffmpeg','-v','error','-f','lavfi','-i','color=size=1920x1080:rate=10',
            '-t','2','-c:v','libx264','-preset','ultrafast','-g','10','-hls_time','1',
            '-hls_playlist_type','vod','full.m3u8')
        run(driver,'media',base+'sports/full.m3u8','denied.mp4',ok=False)
        run(driver,'media',base+'sports/start.m3u8','sports.mp4','1080')
        assert session_headers[1:3]==[('/sports/start.m3u8',set()),('/sports/master.m3u8?start=10',{'stream=old'})]
        assert len(session_headers)==6 and all(c=={'stream=clip','policy=abc=='} for _,c in session_headers[3:])
        print('PASS HLS redirect, playlist session, cookie scope, expiry and parallel segment requests',flush=True)
        stream=probe('sports.mp4')[0]
        assert (stream['width'],stream['height'])==(1920,1080)
        assert abs(float(stream['duration'])-2)<0.01
        assert {u for u,_,_ in seen if u.endswith('.ts')}=={'/sports/full0.ts','/sports/full1.ts'}
        run('ffmpeg','-v','error','-xerror','-i','sports.mp4','-f','null','-')
        print('PASS HLS master -> 1080p -> two TS segments -> decoded MP4',flush=True)
        length=Path('v.mp4').stat().st_size
        pieces=[(length*i//8,length*(i+1)//8-length*i//8) for i in range(8)]
        run(driver,'media-pause',base+'pause.m3u8','resume.mp4')
        saved=Path('resume.mp4.dm-transfer/media.native.video').stat().st_size
        assert 0<saved<length
        before=len(seen)
        run(driver,'media',base+'pause.m3u8','resume.mp4')
        starts=[int(r[6:].split('-')[0]) for u,r,t in seen[before:] if u=='/v.mp4']
        assert min(starts)==saved,(saved,starts)
        verify('resume.mp4',['v.mp4'])
        print('PASS HLS restart from checkpoint',saved,'bytes, media decoded',flush=True)
    finally:
        server.shutdown()
        os.chdir(prior)
