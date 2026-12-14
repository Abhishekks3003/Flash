#pragma once
// Remux two clear, self-contained fMP4 tracks. Preserve edit lists, sample
// durations and composition offsets. Reject layouts needing absolute offsets.
namespace fragments {
using Bytes=std::vector<unsigned char>;
struct Incompatible {};
void need(bool ok){if(!ok)throw Incompatible{};}
DWORD get(const Bytes& b,size_t i){
    need(i<=b.size() && b.size()-i>=4);
    return DWORD(b[i])<<24 | DWORD(b[i+1])<<16 | DWORD(b[i+2])<<8 | b[i+3];
}
void put(Bytes& b,size_t i,DWORD n){
    need(i<=b.size() && b.size()-i>=4);
    for(int k=3;k>=0;--k){b[i+k]=BYTE(n);n>>=8;}
}
bool type(const Bytes& b,const char* id){
    return b.size()>=8 && !memcmp(&b[4],id,4);
}
Bytes box(const char* id){
    Bytes b(8);memcpy(&b[4],id,4);put(b,0,8);return b;
}
void append(Bytes& b,const Bytes& part){
    b.insert(b.end(),part.begin(),part.end());put(b,0,b.size());
}
size_t locate(const Bytes& b,const char* id,size_t parent=0){
    size_t len=get(b,parent);need(len>=8 && len<=b.size()-parent);
    size_t end=parent+len,found=0;
    for(size_t i=parent+8;i<end;){
        DWORD n=get(b,i);need(n>=8 && n<=end-i);
        if(!memcmp(&b[i+4],id,4)){need(!found);found=i;}
        i+=n;
    }
    need(found!=0);return found;
}
Bytes child(const Bytes& b,const char* id,size_t parent=0){
    auto i=locate(b,id,parent);return Bytes(b.begin()+i,b.begin()+i+get(b,i));
}
struct Input {
    Handle file;
    Count remaining=0;
    Bytes brand,header,track,defaults,fragment,media;
    DWORD scale=0,oldId=0,id=0;
    double timestamp=0;
    void read(void* dest,DWORD n){
        DWORD got=0;need(remaining>=n && ReadFile(file.h,dest,n,&got,nullptr) && got==n);
        remaining-=n;
    }
    Bytes next(){
        Bytes b(8);read(b.data(),8);DWORD n=get(b,0);
        need(n>=8 && remaining>=n-8);
        if(!type(b,"mdat")){
            need(n<=4*1024*1024);b.resize(n);read(b.data()+8,n-8);
        }
        return b;
    }
    void open(const Text& path,bool audio){
        file.open(path,GENERIC_READ,OPEN_EXISTING);
        LARGE_INTEGER sz{};need(GetFileSizeEx(file.h,&sz));remaining=sz.QuadPart;
        brand=next();need(type(brand,"ftyp"));
        auto movie=next();need(type(movie,"moov"));
        header=child(movie,"mvhd");
        need(header.size()>=108 && header[8]==0 && get(header,20)>0 && !get(header,24));
        track=child(movie,"trak");defaults=child(movie,"trex",locate(movie,"mvex"));
        auto tk=locate(track,"tkhd"),md=locate(track,"mdia");
        auto timing=child(track,"mdhd",md),handler=child(track,"hdlr",md);
        need(get(track,tk)>=32 && track[tk+8]==0 && !get(track,tk+28));
        need(timing.size()>=32 && timing[8]==0 && !get(timing,24));
        scale=get(timing,20);need(scale && handler.size()>=20 && !memcmp(&handler[16],audio?"soun":"vide",4));
        auto table=locate(track,"stbl",locate(track,"minf",md));
        auto desc=child(track,"stsd",table);
        need(get(desc,12)==1 && desc.size()>=24 && !memcmp(&desc[20],audio?"mp4a":"avc1",4));
        need(get(child(track,"stsz",table),16)==0);
        oldId=get(track,tk+20);need(oldId && get(defaults,12)==oldId);
        id=audio?2:1;put(track,tk+20,id);put(defaults,12,id);
    }
    bool advance(){
        fragment.clear();
        while(remaining){
            auto b=next();
            if(type(b,"sidx") || type(b,"styp") || type(b,"free") || type(b,"mfra"))continue;
            need(type(b,"moof"));
            auto traf=locate(b,"traf"),tfhd=locate(b,"tfhd",traf);
            auto tfdt=child(b,"tfdt",traf),trun=child(b,"trun",traf);
            DWORD flags=get(b,tfhd+8);
            need((flags&0x20001)==0x20000 && get(b,tfhd+12)==oldId);
            need((get(trun,8)&1) && get(trun,16)==b.size()+8 && get(trun,12)>0);
            put(b,tfhd+12,id);
            need(tfdt.size()>=16 && tfdt[8]<=1);
            double ticks=get(tfdt,12);
            if(tfdt[8])ticks=ticks*4294967296.0+get(tfdt,16);
            timestamp=ticks/scale;
            media=next();need(type(media,"mdat") && get(media,0)>8);
            fragment.swap(b);return true;
        }
        return false;
    }
    void emit(Handle& out,DWORD seq,const std::function<bool()>& stopped){
        put(fragment,locate(fragment,"mfhd")+12,seq);
        out.write(fragment.data(),fragment.size());out.write(media.data(),8);
        unsigned char buffer[65536];
        DWORD left=get(media,0)-8;
        while(left){
            if(stopped())throw Cancelled{};
            DWORD n=std::min<DWORD>(left,sizeof(buffer));
            read(buffer,n);out.write(buffer,n);left-=n;
        }
    }
};
bool combine(const Text& video,const Text& audio,const Text& path,const std::function<bool()>& stopped){
    bool created=false;
    try{
        Input v,a;v.open(video,false);a.open(audio,true);
        need(get(v.header,20)==get(a.header,20));
        need(v.advance() && a.advance());
        Bytes movie=box("moov"),ext=box("mvex");
        put(v.header,v.header.size()-4,3);
        append(movie,v.header);append(movie,v.track);append(movie,a.track);
        append(ext,v.defaults);append(ext,a.defaults);append(movie,ext);
        Handle out;out.open(path,GENERIC_WRITE,CREATE_NEW);created=true;
        out.write(v.brand.data(),v.brand.size());out.write(movie.data(),movie.size());
        DWORD seq=1;
        while(!v.fragment.empty() || !a.fragment.empty()){
            Input& track=a.fragment.empty() || (!v.fragment.empty() && v.timestamp<=a.timestamp)?v:a;
            track.emit(out,seq++,stopped);track.advance();
        }
        out.flush();return true;
    }catch(const Incompatible&){
        if(created && !DeleteFileW(path.c_str()))throw std::runtime_error("Cannot clear temporary MP4.");
        return false;
    }catch(...){if(created)DeleteFileW(path.c_str());throw;}
}
} // namespace fragments
