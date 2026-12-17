#pragma once
#include "number_text.h"
// Clear, on-demand HLS and DASH. Manifest URLs are untrusted. They never
// become local filenames, command-line input, or FFmpeg network protocols.
namespace adaptive {
using Text=std::wstring;
using Count=long long;
using Fields=std::map<Text,Text>;
struct Unsupported {};
struct Cancelled {};
struct Protected : std::runtime_error {Protected():std::runtime_error("Encrypted or protected stream. Choose an unprotected source."){}};
void require(bool yes){if(!yes)throw Unsupported{};}
struct Piece {Text url;Count offset=0,length=0,resourceSize=0;};
constexpr size_t maxParts=50000;
// A short DASH template can expand into thousands of long signed URLs.
struct Track {
    std::vector<Piece> parts;
    size_t urlChars=0;
    void push_back(Piece item){
        urlChars+=item.url.size();
        require(parts.size()<maxParts && urlChars<=8*1024*1024);
        parts.push_back(std::move(item));
    }
    bool empty()const{return parts.empty();}
    size_t size()const{return parts.size();}
    const Piece& back()const{return parts.back();}
    const Piece& operator[](size_t i)const{return parts[i];}
    auto begin()const{return parts.begin();}
    auto end()const{return parts.end();}
};
struct Plan {Track video,audio;std::vector<DWORD> sizes;};
const Count maxValue=9007199254740991LL;
Count integer(const Text& s,Count fallback=0){
    if(s.empty())return fallback;
    require(s.size()<=16 && s.find_first_not_of(L"0123456789")==Text::npos);
    Count n=wcstoll(s.c_str(),nullptr,10);require(n<=maxValue);return n;
}
inline Text num(Count n){return decimal(n);}
Text trim(const Text& s){
    auto i=s.find_first_not_of(L" \r\n\t");
    return i==Text::npos?L"":s.substr(i,s.find_last_not_of(L" \r\n\t")-i+1);
}
bool manifestUrl(const Text& url){
    auto path=lowerCase(url.substr(0,url.find_first_of(L"?#")));
    auto dot=path.find_last_of(L'.');
    return dot!=Text::npos && (path.substr(dot)==L".m3u8" || path.substr(dot)==L".mpd");
}
Text resolve(const Text& base,const Text& relative){
    require(relative.size()<=12000 && relative.find_first_of(L"\r\n\\")==Text::npos);
    wchar_t buf[12001]={};DWORD n=12001;
    require(InternetCombineUrlW(base.c_str(),relative.c_str(),buf,&n,ICU_NO_ENCODE));
    Text result(buf);
    require(validStreamUrl(result) && !(base.find(L"https://")==0 && result.find(L"https://")!=0));
    return result;
}
struct Request {
    HINTERNET h=nullptr;
    ~Request(){if(h)InternetCloseHandle(h);}
    Text header(const wchar_t* key){
        wchar_t b[512]={};lstrcpynW(b,key,512);DWORD n=sizeof(b);
        return HttpQueryInfoW(h,HTTP_QUERY_CUSTOM,b,&n,nullptr)?Text(b,n/sizeof(wchar_t)):L"";
    }
};
// Only playlist responses can populate this transfer-local store. No access
// to the browser or WinINet cookie jar. Freeze it before parallel reads.
struct PlaylistCookies {
    struct Cookie {
        Text origin,path,name,value;
        long long expires=0;
    };
    std::vector<Cookie> entries;
    static long long now(){
        FILETIME ft;
        GetSystemTimeAsFileTime(&ft);
        return ((static_cast<long long>(ft.dwHighDateTime)<<32)+ft.dwLowDateTime)/10000000;
    }
    static Text originOf(const Text& url){
        return lowerCase(url.substr(0,url.find_first_of(L"/?#",url.find(L"://")+3)));
    }
    static Text pathOf(const Text& url){
        auto start=url.find_first_of(L"/?#",url.find(L"://")+3);
        if(start==Text::npos || url[start]!=L'/')return L"/";
        return url.substr(start,url.find_first_of(L"?#",start)-start);
    }
    void accept(const Text& url,const Text& field){
        if(field.empty() || field.size()>4096 || field.find_first_of(L"\r\n")!=Text::npos)return;
        std::wistringstream input(field);
        Text part;
        std::getline(input,part,L';');
        auto equal=part.find(L'=');
        if(!equal || equal==Text::npos)return;
        Cookie c;
        c.name=part.substr(0,equal);
        c.value=part.substr(equal+1);
        if(c.name.find_first_not_of(L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789!#$%&'*+-.^_|\x60~")!=Text::npos ||
           std::any_of(c.value.begin(),c.value.end(),[](wchar_t ch){return ch<33 || ch>126;}))return;
        c.origin=originOf(url);
        const auto path=pathOf(url);
        c.path=path.substr(0,std::max<size_t>(1,path.rfind(L'/')));
        auto host=c.origin.substr(c.origin.find(L"://")+3);
        host=host.substr(0,host.find(L':'));
        long long deadline=0;
        while(std::getline(input,part,L';')){
            auto sep=part.find(L'=');
            auto key=lowerCase(trim(part.substr(0,sep)));
            auto value=sep==Text::npos?Text():trim(part.substr(sep+1));
            if(key==L"secure" && url.find(L"https://")!=0)return;
            if(key==L"path" && value.find(L'/')==0)c.path=value;
            if(key==L"domain"){
                if(value.find(L'.')==0)value.erase(0,1);
                if(lowerCase(value)!=host)return;
            }
            if(key==L"max-age" && !value.empty()){
                if(value[0]==L'-')deadline=1;
                else if(value.size()<=10 && value.find_first_not_of(L"0123456789")==Text::npos)
                    deadline=now()+wcstoll(value.c_str(),nullptr,10);
            }
            if(key==L"expires"){
                SYSTEMTIME date{};FILETIME ft{};
                std::string stamp(value.begin(),value.end());
                if(InternetTimeToSystemTime(stamp.c_str(),&date,0) && SystemTimeToFileTime(&date,&ft))
                    c.expires=((static_cast<long long>(ft.dwHighDateTime)<<32)+ft.dwLowDateTime)/10000000;
            }
        }
        if(deadline)c.expires=deadline;
        entries.erase(std::remove_if(entries.begin(),entries.end(),[&](const Cookie& old){
            return old.origin==c.origin && old.path==c.path && old.name==c.name;
        }),entries.end());
        if(!c.value.empty() && (!c.expires || c.expires>now()) && entries.size()<32)
            entries.push_back(std::move(c));
    }
    void read(HINTERNET request,const Text& url){
        for(DWORD index=0;index<32;){
            wchar_t field[4097];
            DWORD bytes=sizeof(field),previous=index;
            if(!HttpQueryInfoW(request,HTTP_QUERY_SET_COOKIE,field,&bytes,&index))break;
            accept(url,Text(field,bytes/sizeof(wchar_t)));
            if(previous==index)break;
        }
    }
    Text header(const Text& url)const{
        if(entries.empty())return {};
        auto origin=originOf(url),path=pathOf(url);
        Text result;
        for(const auto& c:entries){
            if(c.origin!=origin || (c.expires && c.expires<=now()))continue;
            if(path.compare(0,c.path.size(),c.path)!=0 ||
               (path.size()>c.path.size() && c.path.back()!=L'/' && path[c.path.size()]!=L'/'))continue;
            result+=result.empty()?L"Cookie: ":L"; ";
            result+=c.name+L"="+c.value;
        }
        if(!result.empty())result+=L"\r\n";
        return result;
    }
};
struct Reader {
    Text ref;
    std::function<bool()> stop;
    std::shared_ptr<PlaylistCookies> cookies=std::make_shared<PlaylistCookies>();
    void checkStop()const{if(stop && stop())throw Cancelled{};}
    Text get(HINTERNET session,const Piece& p,Count maxBytes,
             const std::function<void(const char*,DWORD,Count)>& consume,
             const char* stage=nullptr)const{
        checkStop();require(validStreamUrl(p.url));
        Text headers=L"Accept-Encoding: identity\r\n";
        if(!ref.empty() && validReferrer(ref) && !(ref.find(L"https://")==0 && p.url.find(L"http://")==0))
            headers+=L"Referer: "+ref+L"\r\nOrigin: "+ref.substr(0,ref.size()-1)+L"\r\n";
        Text bounds;
        if(p.length){
            bounds=num(p.offset)+L"-"+num(p.offset+p.length-1);
            headers+=L"Range: bytes="+bounds+L"\r\n";
        }
        Request r;
        Text url=p.url;
        DWORD code=0;
        for(int redirects=0;;++redirects){
            checkStop();
            auto requestHeaders=headers+cookies->header(url);
            r.h=InternetOpenUrlW(session,url.c_str(),requestHeaders.c_str(),requestHeaders.size(),
                INTERNET_FLAG_KEEP_CONNECTION|INTERNET_FLAG_RELOAD|INTERNET_FLAG_NO_AUTO_REDIRECT|
                INTERNET_FLAG_NO_CACHE_WRITE|INTERNET_FLAG_NO_UI|INTERNET_FLAG_NO_AUTH|INTERNET_FLAG_NO_COOKIES,0);
            DWORD len=sizeof(code);
            if(!r.h || !HttpQueryInfoW(r.h,HTTP_QUERY_STATUS_CODE|HTTP_QUERY_FLAG_NUMBER,&code,&len,nullptr))
                throw TransientTransfer("Stream connection failed.");
            bool redirect=code==301 || code==302 || code==303 || code==307 || code==308;
            if(stage && (redirect || code==200))cookies->read(r.h,url);
            if(!redirect)break;
            wchar_t location[12001];DWORD bytes=sizeof(location);
            if(redirects>=8 || !HttpQueryInfoW(r.h,HTTP_QUERY_LOCATION,location,&bytes,nullptr) || !bytes)
                throw SourceUnavailable("Playlist redirect failed. Refresh the link.");
            url=resolve(url,Text(location,bytes/sizeof(wchar_t)));
            InternetCloseHandle(r.h);r.h=nullptr;
        }
        if(code==429 || code==503)
            throw TransientTransfer("Stream rate limited or busy. Try again later.",engine::retrySeconds(r.h));
        if(code==408 || code==500 || code==502 || code==504)throw TransientTransfer("Stream temporarily unavailable.");
        if(code==401 || code==403 || code==404 || code==410)
            throw SourceUnavailable(std::string(stage?stage:"Media segment")+" (HTTP "+std::to_string(code)+"). Refresh the link.");
        if(p.resourceSize){
            require(code==206 && r.header(L"Content-Range")==L"bytes "+bounds+L"/"+num(p.resourceSize));
            auto mime=lowerCase(r.header(L"Content-Type"));
            require(mime.find(L"video/mp4")==0 || mime.find(L"audio/mp4")==0);
        }
        if(code!=(p.length?206u:200u))throw std::runtime_error("Unexpected stream response.");
        if(p.length)require(r.header(L"Content-Range").find(L"bytes "+bounds+L"/")==0);
        require(lowerCase(r.header(L"Content-Type")).find(L"text/html")==Text::npos);
        Count expected=integer(r.header(L"Content-Length"),p.length);
        require(expected<=maxBytes && (!p.length || p.length==expected));
        wchar_t finalUrl[12001]={};DWORD n=sizeof(finalUrl);
        require(InternetQueryOptionW(r.h,INTERNET_OPTION_URL,finalUrl,&n) && validStreamUrl(finalUrl));
        char data[65536];Count done=0;
        for(;;){
            checkStop();
            DWORD got=0;
            if(!InternetReadFile(r.h,data,sizeof(data),&got))throw TransientTransfer("Stream read interrupted.");
            if(!got)break;
            done+=got;require(done<=maxBytes && (!expected || done<=expected));
            consume(data,got,expected);
        }
        if(!done || (expected && done!=expected))throw TransientTransfer("Incomplete stream response.");
        return finalUrl;
    }
    Text manifest(HINTERNET session,Text& url,const char* stage="Main playlist")const{
        std::string data;
        url=get(session,{url},4*1024*1024,[&](const char* b,DWORD n,Count){data.append(b,n);},stage);
        int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,data.data(),data.size(),nullptr,0);
        require(n>0);Text s(n,0);MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,data.data(),data.size(),&s[0],n);
        require(s.find(L'\0')==Text::npos);
        if(s[0]==0xfeff)s.erase(0,1);
        return trim(s);
    }
};
struct Choice {
    DWORD size=0;
    Count rate=0;
    bool chosen=false;
    bool consider(Plan& plan,DWORD wanted,Count width,Count height,Count bandwidth){
        require(width<=32768 && height<=32768);
        DWORD candidate=MAKELONG(width,height);
        if(width && height && std::find(plan.sizes.begin(),plan.sizes.end(),candidate)==plan.sizes.end())
            plan.sizes.push_back(candidate);
        if(wanted && (LOWORD(wanted)?wanted!=candidate:HIWORD(wanted)!=std::min(width,height)))return false;
        Count area=width*height,old=Count(LOWORD(size))*HIWORD(size);
        if(chosen && (area<old || (area==old && bandwidth<=rate)))return false;
        chosen=true;rate=bandwidth;size=candidate;return true;
    }
};
Fields attributes(const Text& s){
    Fields fields;
    size_t i=s.find(L':');require(i!=Text::npos);++i;
    while(i<s.size()){
        auto equal=s.find(L'=',i);require(equal!=Text::npos);
        Text name=trim(s.substr(i,equal-i));i=equal+1;
        if(i<s.size() && s[i]==L'"'){
            auto end=s.find(L'"',i+1);require(end!=Text::npos);
            fields[name]=s.substr(i+1,end-i-1);i=end+1;
        }else{
            auto end=s.find(L',',i);
            fields[name]=trim(s.substr(i,end-i));i=end;
        }
        if(i==Text::npos || i==s.size())break;
        require(s[i]==L',');++i;
    }
    return fields;
}
void hlsRange(Piece& piece,const Text& range,const Track& track){
    if(range.empty())return;
    auto at=range.find(L'@');
    piece.length=integer(range.substr(0,at));require(piece.length>0);
    if(at==Text::npos){
        require(!track.empty() && track.back().length && track.back().url==piece.url);
        piece.offset=track.back().offset+track.back().length;
    }else piece.offset=integer(range.substr(at+1));
    require(piece.offset<=maxValue-piece.length);
}
void playlist(const Text& base,const Text& body,Track& track){
    require(body.find(L"#EXTM3U")==0 && body.find(L"#EXT-X-ENDLIST")!=Text::npos);
    std::wistringstream input(body);
    Text line,range;
    while(std::getline(input,line)){
        line=trim(line);if(line.empty())continue;
        if(line.find(L"#EXT-X-KEY:")==0 && attributes(line)[L"METHOD"]!=L"NONE")throw Protected{};
        if(line.find(L"#EXT-X-DISCONTINUITY")==0 || line.find(L"#EXT-X-GAP")==0 ||
           line.find(L"#EXT-X-STREAM-INF:")==0 || line.find(L"#EXT-X-DEFINE:")==0)throw Unsupported{};
        if(line.find(L"#EXT-X-BYTERANGE:")==0)range=line.substr(line.find(L':')+1);
        else if(line.find(L"#EXT-X-MAP:")==0){
            auto a=attributes(line);require(track.empty() && !a[L"URI"].empty());
            Piece p{resolve(base,a[L"URI"])};hlsRange(p,a[L"BYTERANGE"],track);track.push_back(p);
        }else if(line[0]!=L'#'){
            Piece p{resolve(base,line)};hlsRange(p,range,track);range.clear();
            track.push_back(std::move(p));
        }
        require(track.size()<=maxParts);
    }
    require(!track.empty());
}
void hls(const Reader& reader,HINTERNET session,const Text& base,const Text& body,Plan& plan,DWORD wanted,bool probe){
    if(body.find(L"#EXT-X-SESSION-KEY:")!=Text::npos)throw Protected{};
    if(body.find(L"#EXT-X-STREAM-INF:")==Text::npos){
        playlist(base,body,plan.video);return;
    }
    std::wistringstream input(body);Text line,url,group;
    std::map<Text,Text> audio;
    Choice best;
    while(std::getline(input,line)){
        line=trim(line);
        if(line.find(L"#EXT-X-MEDIA:")==0){
            auto a=attributes(line);
            if(a[L"TYPE"]==L"AUDIO" && (!audio.count(a[L"GROUP-ID"]) || a[L"DEFAULT"]==L"YES"))
                audio[a[L"GROUP-ID"]]=a[L"URI"];
        }
        if(line.find(L"#EXT-X-STREAM-INF:")!=0)continue;
        auto a=attributes(line);auto res=a[L"RESOLUTION"];auto x=res.find_first_of(L"xX");
        Count w=0,h=0;
        if(x!=Text::npos){w=integer(res.substr(0,x));h=integer(res.substr(x+1));}
        require(bool(std::getline(input,line)));line=trim(line);
        require(!line.empty() && line[0]!=L'#');
        if(best.consider(plan,wanted,w,h,integer(a[L"BANDWIDTH"]))){
            url=resolve(base,line);group=a[L"AUDIO"];
        }
    }
    if(probe)return;
    require(best.chosen);
    auto video=reader.manifest(session,url,"Video playlist");
    playlist(url,video,plan.video);
    if(!group.empty()){
        require(audio.count(group));
        if(!audio[group].empty()){
            auto audioUrl=resolve(base,audio[group]);
            auto text=reader.manifest(session,audioUrl,"Audio playlist");
            playlist(audioUrl,text,plan.audio);
        }
    }
}

// MSXML 6 supplies a namespace-aware parser on Windows. DTD and external
// resolution stay disabled. All XPath expressions below are constant.
struct ComScope {
    HRESULT hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ~ComScope(){if(SUCCEEDED(hr))CoUninitialize();}
};
struct Variant:VARIANT {
    Variant(){VariantInit(this);}
    explicit Variant(const Text& s):Variant(){vt=VT_BSTR;bstrVal=SysAllocString(s.c_str());require(bstrVal);}
    explicit Variant(int i):Variant(){vt=VT_I4;lVal=i;}
    Variant(const Variant& v):Variant(){require(SUCCEEDED(VariantCopy(this,const_cast<Variant*>(&v))));}
    ~Variant(){VariantClear(this);}
    Text text()const{return vt==VT_BSTR && bstrVal?Text(bstrVal,SysStringLen(bstrVal)):L"";}
};
struct Node {
    std::shared_ptr<IDispatch> p;
    Node()=default;
    explicit Node(IDispatch* obj):p(obj,[](IDispatch* o){if(o)o->Release();}){}
    explicit Node(const Variant& v):Node(v.vt==VT_DISPATCH?v.pdispVal:nullptr){if(p)p->AddRef();}
    Variant call(const wchar_t* key,WORD flags=DISPATCH_PROPERTYGET,Variant* arg=nullptr)const{
        require(p!=nullptr);
        DISPID id,put=DISPID_PROPERTYPUT;
        auto name=const_cast<wchar_t*>(key);
        const IID empty={};
        require(SUCCEEDED(p->GetIDsOfNames(empty,&name,1,LOCALE_USER_DEFAULT,&id)));
        DISPPARAMS a{};a.rgvarg=arg;a.cArgs=arg?1:0;
        if(flags==DISPATCH_PROPERTYPUT){a.rgdispidNamedArgs=&put;a.cNamedArgs=1;}
        Variant result;
        require(SUCCEEDED(p->Invoke(id,empty,LOCALE_USER_DEFAULT,flags,&a,&result,nullptr,nullptr)));
        return result;
    }
    Text get(const wchar_t* key)const{
        if(!p)return {};
        Variant name{Text(key)};
        return call(L"getAttribute",DISPATCH_METHOD,&name).text();
    }
    std::vector<Node> children(const wchar_t* name)const{
        if(!p)return {};
        Variant path(Text(L"./*[local-name()='")+name+L"']");
        Node list(call(L"selectNodes",DISPATCH_METHOD,&path));
        auto count=list.call(L"length");require(count.vt==VT_I4 && count.lVal>=0 && count.lVal<=int(maxParts));
        std::vector<Node> out;
        for(int i=0;i<count.lVal;++i){
            Variant index(i);
            out.emplace_back(list.call(L"item",DISPATCH_PROPERTYGET,&index));
        }
        return out;
    }
    Node child(const wchar_t* name)const{
        if(!p)return {};
        Variant path(Text(L"./*[local-name()='")+name+L"']");
        return Node(call(L"selectSingleNode",DISPATCH_METHOD,&path));
    }
    Text base(const Text& parent)const{
        Node b=child(L"BaseURL");
        return b.p?resolve(parent,trim(b.call(L"text").text())):parent;
    }
};
Node document(const Text& xml){
    require(xml.find(L"<!DOCTYPE")==Text::npos && xml.find(L"<!ENTITY")==Text::npos);
    CLSID cls;IDispatch* ptr=nullptr;
    const IID dispatch={0x20400,0,0,{0xc0,0,0,0,0,0,0,0x46}};
    require(SUCCEEDED(CLSIDFromProgID(L"Msxml2.DOMDocument.6.0",&cls)) &&
            SUCCEEDED(CoCreateInstance(cls,nullptr,CLSCTX_INPROC_SERVER,dispatch,(void**)&ptr)));
    Node doc(ptr);Variant off;off.vt=VT_BOOL;off.boolVal=VARIANT_FALSE;
    for(auto prop:{L"async",L"resolveExternals",L"validateOnParse"})doc.call(prop,DISPATCH_PROPERTYPUT,&off);
    Variant body(xml);
    auto ok=doc.call(L"loadXML",DISPATCH_METHOD,&body);
    require(ok.vt==VT_BOOL && ok.boolVal);
    Variant protectedPath{Text(L"//*[local-name()='ContentProtection']")};
    if(Node(doc.call(L"selectSingleNode",DISPATCH_METHOD,&protectedPath)).p)throw Protected{};
    Node root(doc.call(L"documentElement"));
    require(root.call(L"baseName").text()==L"MPD" && root.get(L"type")!=L"dynamic");
    return root;
}
double duration(const Text& s){
    if(s.empty())return 0;
    require(s.find(L"PT")==0);
    double seconds=0;
    for(size_t i=2;i<s.size();){
        auto end=s.find_first_not_of(L"0123456789.",i);
        require(end!=Text::npos && end>i);
        auto part=s.substr(i,end-i);wchar_t* rest=nullptr;
        double n=wcstod(part.c_str(),&rest);require(!*rest && n>=0 && n<1e8);
        require(s[end]==L'H' || s[end]==L'M' || s[end]==L'S');
        seconds+=n*(s[end]==L'H'?3600:s[end]==L'M'?60:1);i=end+1;
    }
    return seconds;
}
Text expand(const Text& pattern,const Text& id,Count rate,Count n,Count t){
    Text out;
    for(size_t i=0;i<pattern.size();){
        require(out.size()<12000);
        if(pattern[i]!=L'$'){out+=pattern[i++];continue;}
        size_t end=pattern.find(L'$',++i);require(end!=Text::npos);
        auto key=pattern.substr(i,end-i);i=end+1;
        if(key.empty()){out+=L'$';continue;}
        if(key==L"RepresentationID"){require(!id.empty());out+=id;continue;}
        size_t pad=0;auto fmt=key.find(L'%');
        if(fmt!=Text::npos){
            require(key.back()==L'd' && key[fmt+1]==L'0');
            pad=integer(key.substr(fmt+2,key.size()-fmt-3));require(pad<=16);
            key.resize(fmt);
        }
        require(key==L"Number" || key==L"Time" || key==L"Bandwidth");
        auto digits=num(key==L"Number"?n:key==L"Time"?t:rate);
        if(pad>digits.size())out.append(pad-digits.size(),L'0');
        out+=digits;
    }
    return out;
}
Piece dashPiece(const Text& base,const Text& url,const Text& range){
    Piece p{url.empty()?base:resolve(base,url)};
    if(!range.empty()){
        auto split=range.find(L'-');require(split!=Text::npos);
        p.offset=integer(range.substr(0,split));
        Count last=integer(range.substr(split+1));require(last>=p.offset);
        p.length=last-p.offset+1;
    }
    return p;
}
struct Representation {
    Node group,rep;
    Text root;
    void build(Track& track,double seconds)const{
        Text base=rep.base(group.base(root));
        Node list=rep.child(L"SegmentList");if(!list.p)list=group.child(L"SegmentList");
        if(list.p){
            Node init=list.child(L"Initialization");
            if(init.p)track.push_back(dashPiece(base,init.get(L"sourceURL"),init.get(L"range")));
            auto items=list.children(L"SegmentURL");require(!items.empty());
            for(auto& item:items)track.push_back(dashPiece(base,item.get(L"media"),item.get(L"mediaRange")));
            return;
        }
        Node a=rep.child(L"SegmentTemplate"),b=group.child(L"SegmentTemplate");
        if(!a.p && !b.p){
            require(rep.child(L"BaseURL").p!=nullptr);
            track.push_back({base});return;
        }
        auto attr=[&](const wchar_t* k){auto v=a.get(k);return v.empty()?b.get(k):v;};
        auto media=attr(L"media"),init=attr(L"initialization"),id=rep.get(L"id");
        Count rate=integer(rep.get(L"bandwidth")),scale=integer(attr(L"timescale"),1);
        Count n=integer(attr(L"startNumber"),1),offset=integer(attr(L"presentationTimeOffset"));
        require(!media.empty() && scale && seconds*scale+offset<=maxValue);
        Count limit=Count(std::ceil(seconds*scale))+offset;
        auto add=[&](const Text& pattern,Count t){
            require(track.size()<maxParts);
            track.push_back({resolve(base,expand(pattern,id,rate,n,t))});
        };
        if(!init.empty())add(init,0);
        Node timeline=a.child(L"SegmentTimeline");if(!timeline.p)timeline=b.child(L"SegmentTimeline");
        if(!timeline.p){
            Count d=integer(attr(L"duration"));require(d>0 && seconds>0);
            for(Count t=offset;t<limit;t+=d,++n)add(media,t);
            return;
        }
        auto items=timeline.children(L"S");require(!items.empty());
        Count t=0;
        for(size_t i=0;i<items.size();++i){
            auto& s=items[i];t=integer(s.get(L"t"),t);
            Count d=integer(s.get(L"d"));require(d>0);
            auto repeat=s.get(L"r");Count times;
            if(repeat==L"-1"){
                Count end=i+1<items.size()?integer(items[i+1].get(L"t")):limit;
                require(end>t);times=(end-t+d-1)/d;
            }else times=1+integer(repeat);
            require(times<=Count(maxParts));
            while(times--){require(t<=maxValue);add(media,t);++n;t+=d;}
        }
    }
};
void dash(const Text& url,const Text& body,Plan& plan,DWORD wanted,bool probe){
    ComScope com;Node root=document(body);
    auto periods=root.children(L"Period");require(periods.size()==1);
    auto period=periods[0];Text base=period.base(root.base(url));
    auto length=period.get(L"duration");
    double seconds=duration(length.empty()?root.get(L"mediaPresentationDuration"):length);
    Choice best;
    Representation video,audio;
    Count audioRate=-1;
    for(auto& group:period.children(L"AdaptationSet")){
        for(auto& rep:group.children(L"Representation")){
            auto field=[&](const wchar_t* key){auto s=rep.get(key);return s.empty()?group.get(key):s;};
            auto type=field(L"contentType"),mime=field(L"mimeType");
            Count rate=integer(rep.get(L"bandwidth"));
            if(type==L"audio" || mime.find(L"audio/")==0){
                if((!audio.rep.p || audio.group.p==group.p) && rate>audioRate){
                    audioRate=rate;audio={group,rep,base};
                }
            }else if(type==L"video" || mime.find(L"video/")==0 || (!field(L"width").empty() && mime.empty())){
                if(best.consider(plan,wanted,integer(field(L"width")),integer(field(L"height")),rate))
                    video={group,rep,base};
            }
        }
    }
    if(probe)return;
    require(best.chosen);
    video.build(plan.video,seconds);
    if(audio.rep.p)audio.build(plan.audio,seconds);
}
Plan parse(Text url,const Reader& reader,DWORD wanted,bool probe=false){
    engine::Session session;
    auto body=reader.manifest(session.h,url);
    Plan plan;
    if(body.find(L"#EXTM3U")==0)hls(reader,session.h,url,body,plan,wanted,probe);
    else if(body.find(L'<')==0)dash(url,body,plan,wanted,probe);
    else throw Unsupported{};
    std::sort(plan.sizes.rbegin(),plan.sizes.rend());
    return plan;
}
} // namespace adaptive
