#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace tiff_fixture {
using Bytes=std::vector<std::byte>;
inline void Put(Bytes& b,std::size_t p,std::uint64_t v,unsigned size,bool little=true){
    for(unsigned i=0;i<size;++i)b[p+i]=std::byte((v>>(8*(little?i:size-i-1)))&255u);
}
inline std::uint32_t Get(const Bytes& b,std::size_t p,unsigned size=4){
    std::uint32_t v=0;for(unsigned i=0;i<size;++i)v|=std::uint32_t(std::to_integer<unsigned>(b.at(p+i)))<<(i*8);return v;
}
inline std::size_t Field(const Bytes& b,unsigned tag){
    for(unsigned i=0;i<Get(b,8,2);++i){const auto p=10+i*12;if(Get(b,p,2)==tag)return p;}
    return 0;
}
inline void Scalar(Bytes& b,unsigned tag,std::uint32_t v){const auto p=Field(b,tag);Put(b,p+8,v,Get(b,p+2,2)==3?2:4);}
inline std::uint32_t Adler(const Bytes& b){
    std::uint32_t a=1,s=0;for(auto c:b){a=(a+std::to_integer<unsigned>(c))%65521;s=(s+a)%65521;}return (s<<16)|a;
}
// zlib stream of stored DEFLATE blocks (independent of the library's compressor).
inline Bytes Zlib(const Bytes& b){
    Bytes z{std::byte{0x78},std::byte{1}};std::size_t at=0;
    do{const auto n=std::min<std::size_t>(65535,b.size()-at);const bool last=at+n==b.size();
        const auto p=z.size();z.resize(p+5);z[p]=std::byte(last?1:0);Put(z,p+1,n,2);Put(z,p+3,~std::uint32_t(n)&0xffffu,2);
        z.insert(z.end(),b.begin()+std::ptrdiff_t(at),b.begin()+std::ptrdiff_t(at+n));at+=n;}while(at<b.size());
    const auto p=z.size();z.resize(p+4);Put(z,p,Adler(b),4,false);return z;
}
// TIFF 6.0 LZW encoder: MSB-first, 9-12 bit codes, early change, Clear before
// the table fills, explicit EOI.
inline Bytes Lzw(const Bytes& in){
    Bytes out;std::uint32_t buffer=0;unsigned held=0;
    const auto put=[&](unsigned code,unsigned width){buffer=(buffer<<width)|code;held+=width;
        while(held>=8){out.push_back(std::byte((buffer>>(held-8))&255u));held-=8;}buffer&=(1u<<held)-1u;};
    std::map<std::pair<unsigned,unsigned>,unsigned> table;unsigned next=258,width=9;
    put(256,9);int w=-1;
    for(auto byte:in){const auto c=std::to_integer<unsigned>(byte);
        if(w<0){w=int(c);continue;}
        const auto it=table.find({unsigned(w),c});
        if(it!=table.end()){w=int(it->second);continue;}
        put(unsigned(w),width);table[{unsigned(w),c}]=next++;
        if(next==4093){put(256,width);table.clear();next=258;width=9;}
        else if(next==(1u<<width)&&width<12)++width;
        w=int(c);
    }
    if(w>=0){put(unsigned(w),width);++next;if(next==(1u<<width)&&width<12)++width;}
    put(257,width);if(held)out.push_back(std::byte((buffer<<(8-held))&255u));
    return out;
}
inline Bytes PackBits(const Bytes& raw,std::size_t row_bytes){
    Bytes packed;
    for(std::size_t row=0;row<raw.size();row+=row_bytes)
        for(std::size_t at=0;at<row_bytes;){const auto n=std::min<std::size_t>(128,row_bytes-at);
            packed.push_back(std::byte(n-1));packed.insert(packed.end(),raw.begin()+std::ptrdiff_t(row+at),raw.begin()+std::ptrdiff_t(row+at+n));at+=n;}
    return packed;
}
inline std::byte Reverse(std::byte b){unsigned v=std::to_integer<unsigned>(b),r=0;for(unsigned i=0;i<8;++i)if(v&(1u<<i))r|=0x80u>>i;return std::byte(r);}
inline Bytes Compress(const Bytes& raw,unsigned compression,std::size_t row_bytes,unsigned fill=1){
    Bytes out=compression==8||compression==32946?Zlib(raw):compression==5?Lzw(raw):compression==32773?PackBits(raw,row_bytes):raw;
    if(fill==2)for(auto& b:out)b=Reverse(b);
    return out;
}

// Generic writer: classic or BigTIFF, either byte order, any number of pages.
// Chunk offsets/byte counts (273/279 or 324/325) are filled in from `chunks`.
struct Tag {unsigned type=3;std::vector<std::uint64_t> values;Bytes raw;};
struct Page {std::map<unsigned,Tag> tags;std::vector<Bytes> chunks;bool tiled=false;};
inline unsigned TypeSize(unsigned type){return type==3||type==8?2:type==4||type==9||type==13?4:type==5||type==10||type==16||type==17||type==12?8:1;}
inline Bytes Build(std::vector<Page> pages,bool little=true,bool big=false){
    Bytes b(big?16:8);b[0]=b[1]=std::byte(little?'I':'M');
    Put(b,2,big?43:42,2,little);if(big){Put(b,4,8,2,little);Put(b,6,0,2,little);}
    std::size_t link=big?8:4;const unsigned word=big?8:4,entry=big?20:12;
    for(auto& page:pages){
        std::vector<std::uint64_t> offsets,counts;
        for(const auto& c:page.chunks){if(b.size()%2)b.push_back(std::byte{0});offsets.push_back(b.size());counts.push_back(c.size());b.insert(b.end(),c.begin(),c.end());}
        const unsigned type=big?16:4;
        page.tags[page.tiled?324:273]={type,offsets,{}};page.tags[page.tiled?325:279]={type,counts,{}};
        if(b.size()%2)b.push_back(std::byte{0});
        const auto ifd=b.size();Put(b,link,ifd,word,little);
        b.resize(ifd+(big?8:2)+page.tags.size()*entry+word);Put(b,ifd,page.tags.size(),big?8:2,little);
        std::size_t at=ifd+(big?8:2);
        for(const auto& [id,t]:page.tags){
            const auto size=TypeSize(t.type);const bool raw=t.type==1||t.type==2||t.type==7;
            const std::size_t count=raw?t.raw.size():t.type==5?t.values.size()/2:t.values.size();
            Put(b,at,id,2,little);Put(b,at+2,t.type,2,little);Put(b,at+4,count,big?8:4,little);
            const std::size_t extent=std::size_t(size)*count;std::size_t data=at+(big?12:8);
            if(extent>word){if(b.size()%2)b.push_back(std::byte{0});data=b.size();Put(b,at+(big?12:8),data,word,little);b.resize(data+extent);}
            if(raw)std::copy(t.raw.begin(),t.raw.end(),b.begin()+std::ptrdiff_t(data));
            else if(t.type==5)for(std::size_t i=0;i<t.values.size();++i)Put(b,data+i*4,t.values[i],4,little);
            else for(std::size_t i=0;i<count;++i)Put(b,data+i*size,t.values[i],size,little);
            at+=entry;
        }
        link=ifd+(big?8:2)+page.tags.size()*entry;
    }
    return b;
}
// Sample layout description; `samples` is chunky, width*height*spp values.
struct Spec {
    unsigned width=7,height=5,bits=8,spp=3,photometric=2,compression=1,predictor=1,planar=1,rows=2;
    unsigned tileW=0,tileH=0,fill=1;
    bool little=true;
    std::vector<std::uint32_t> samples;
    std::map<unsigned,Tag> extra;
};
inline Page MakePage(const Spec& s){
    Page page;page.tiled=s.tileW!=0;
    const unsigned planes=s.planar==2?s.spp:1,cs=s.planar==2?1:s.spp;
    const unsigned cw=page.tiled?s.tileW:s.width,ch=page.tiled?s.tileH:s.rows;
    const unsigned across=(s.width+cw-1)/cw,down=(s.height+ch-1)/ch;
    for(unsigned plane=0;plane<planes;++plane)for(unsigned ty=0;ty<down;++ty)for(unsigned tx=0;tx<across;++tx){
        const unsigned x0=tx*cw,y0=ty*ch,dh=page.tiled?ch:std::min(ch,s.height-y0);
        const std::size_t row_bytes=(std::size_t(cw)*cs*s.bits+7)/8;Bytes raw(row_bytes*dh);
        for(unsigned y=0;y<dh;++y){
            std::vector<std::uint32_t> row(std::size_t(cw)*cs);
            for(unsigned x=0;x<cw;++x)for(unsigned c=0;c<cs;++c){const auto X=x0+x,Y=y0+y;
                if(X<s.width&&Y<s.height)row[x*cs+c]=s.samples[(std::size_t(Y)*s.width+X)*s.spp+(s.planar==2?plane:c)];}
            if(s.predictor==2)for(std::size_t i=row.size();i-->cs;)row[i]=(row[i]-row[i-cs])&((1u<<s.bits)-1u);
            for(std::size_t i=0;i<row.size();++i){const auto at=y*row_bytes;
                if(s.bits==16)Put(raw,at+i*2,row[i],2,s.little);
                else if(s.bits==8)raw[at+i]=std::byte(row[i]);
                else for(unsigned k=0;k<s.bits;++k){const auto bit=i*s.bits+k,shift=std::size_t(s.bits-1-k);
                    if(shift<32&&(row[i]>>shift)&1u)raw[at+bit/8]|=std::byte(0x80u>>(bit%8));}
            }
        }
        page.chunks.push_back(Compress(raw,s.compression,row_bytes,s.fill));
    }
    const std::uint64_t w=s.width,h=s.height;
    page.tags={{256,{4,{w},{}}},{257,{4,{h},{}}},{258,{3,std::vector<std::uint64_t>(s.spp,s.bits),{}}},
        {259,{3,{s.compression},{}}},{262,{3,{s.photometric},{}}},{277,{3,{s.spp},{}}}};
    if(s.planar!=1)page.tags[284]={3,{s.planar},{}};
    if(s.predictor!=1)page.tags[317]={3,{s.predictor},{}};
    if(s.fill!=1)page.tags[266]={3,{s.fill},{}};
    if(page.tiled){page.tags[322]={3,{s.tileW},{}};page.tags[323]={3,{s.tileH},{}};}
    else page.tags[278]={4,{s.rows},{}};
    for(const auto& [id,t]:s.extra)page.tags[id]=t;
    return page;
}
inline Bytes Encode(const Spec& s,bool big=false){return Build({MakePage(s)},s.little,big);}
// Deterministic asymmetric sample pattern.
inline std::vector<std::uint32_t> Pattern(unsigned w,unsigned h,unsigned spp,unsigned bits,unsigned seed=0){
    std::vector<std::uint32_t> v(std::size_t(w)*h*spp);const auto mask=bits>=32?~0u:(1u<<bits)-1u;
    for(std::size_t i=0;i<v.size();++i)v[i]=std::uint32_t((i*2654435761u+seed*40503u+(i/spp)*97u)>>7)&mask;
    return v;
}

struct Image {Bytes bytes;std::vector<std::uint8_t> rgba;};
inline Image Make(unsigned channels=4,unsigned photo=2,bool little=true,unsigned compression=1,
    unsigned predictor=1,unsigned rows=2){
    constexpr unsigned w=7,h=3;
    Image result;std::vector<Bytes> strips;
    for(unsigned y=0;y<h;y+=rows){
        Bytes raw;const auto n=std::min(rows,h-y);
        for(unsigned row=0;row<n;++row)for(unsigned x=0;x<w;++x){
            const auto red=std::uint8_t(11+x*17),green=std::uint8_t(27+(y+row)*31),blue=std::uint8_t(201-x*13);
            const auto alpha=std::uint8_t(x%3==0?0:x%3==1?127:255);
            raw.push_back(std::byte(red));
            if(photo==2){raw.push_back(std::byte(green));raw.push_back(std::byte(blue));}
            const bool has_alpha=channels==(photo==2?4u:2u);
            if(has_alpha)raw.push_back(std::byte(alpha));
            if(photo==2)result.rgba.insert(result.rgba.end(),{red,green,blue});
            else result.rgba.insert(result.rgba.end(),3,photo==0?std::uint8_t(255-red):red);
            result.rgba.push_back(has_alpha?alpha:255);
        }
        if(predictor==2)for(unsigned row=0;row<n;++row)
            for(std::size_t i=w*channels;i-->channels;){const auto p=row*w*channels+i;
                raw[p]=std::byte((std::to_integer<unsigned>(raw[p])-std::to_integer<unsigned>(raw[p-channels]))&255u);}
        if(compression==8||compression==32946)strips.push_back(Zlib(raw));
        else if(compression==32773){
            Bytes packed;
            for(unsigned row=0;row<n;++row){packed.push_back(std::byte{128});packed.push_back(std::byte(w*channels-1));
                packed.insert(packed.end(),raw.begin()+row*w*channels,raw.begin()+(row+1)*w*channels);}
            strips.push_back(std::move(packed));
        }else strips.push_back(std::move(raw));
    }
    using Entry=std::pair<unsigned,std::vector<std::uint32_t>>;
    std::map<unsigned,Entry> tags{{256,{4,{w}}},{257,{4,{h}}},{258,{3,std::vector<std::uint32_t>(channels,8)}},
        {259,{3,{compression}}},{262,{3,{photo}}},{273,{4,std::vector<std::uint32_t>(strips.size())}},
        {274,{3,{1}}},{277,{3,{channels}}},{278,{4,{rows}}},{279,{4,{}}},{284,{3,{1}}},{317,{3,{predictor}}}};
    if(channels==(photo==2?4u:2u))tags[338]={3,{2}};
    for(const auto& s:strips)tags[279].second.push_back(s.size());
    auto& b=result.bytes;b.resize(8+2+tags.size()*12+4);
    b[0]=b[1]=std::byte(little?'I':'M');Put(b,2,42,2,little);Put(b,4,8,4,little);Put(b,8,tags.size(),2,little);
    std::size_t at=10,offsets=0;
    for(const auto& [id,e]:tags){
        Put(b,at,id,2,little);Put(b,at+2,e.first,2,little);Put(b,at+4,e.second.size(),4,little);
        const auto size=e.first==3?2u:4u;
        const auto extent=std::size_t(size)*e.second.size();
        std::size_t data=at+8;
        if(extent>4){data=b.size();Put(b,at+8,data,4,little);b.resize(data+extent);}
        if(id==273)offsets=data;
        for(std::size_t i=0;i<e.second.size();++i)Put(b,data+i*size,e.second[i],size,little);
        at+=12;
    }
    for(std::size_t i=0;i<strips.size();++i){Put(b,offsets+i*4,b.size(),4,little);b.insert(b.end(),strips[i].begin(),strips[i].end());}
    return result;
}

// ICC fixtures (big-endian ICC encoding).
inline void Be(Bytes& bytes,std::size_t at,std::uint32_t value){for(unsigned i=0;i<4;++i)bytes.at(at+i)=std::byte((value>>(24-8*i))&255);}
inline Bytes IccHeader(std::size_t size,std::uint32_t space,std::uint32_t pcs,std::uint32_t device_class,unsigned tags){
    Bytes p(size);Be(p,0,std::uint32_t(size));Be(p,8,0x02100000);Be(p,12,device_class);Be(p,16,space);Be(p,20,pcs);
    Be(p,36,0x61637370);Be(p,68,63190);Be(p,72,65536);Be(p,76,54061);Be(p,128,tags);return p;
}
// Matrix/TRC RGB profile with sRGB primaries and a linear (gamma 1) curve.
inline Bytes LinearRgbProfile(){
    auto profile=IccHeader(348,0x52474220,0x58595a20,0x6d6e7472,6);
    const std::uint32_t tags[]={0x7258595a,0x6758595a,0x6258595a,0x72545243,0x67545243,0x62545243};
    const double xyz[][3]={{0.4360747,0.2225045,0.0139322},{0.3850649,0.7168786,0.0971045},{0.1430804,0.0606169,0.7141733}};
    std::size_t at=204;
    for(unsigned i=0;i<6;++i){
        Be(profile,132+12*i,tags[i]);Be(profile,136+12*i,std::uint32_t(at));Be(profile,140+12*i,i<3?20:14);
        if(i<3){Be(profile,at,0x58595a20);for(unsigned c=0;c<3;++c)Be(profile,at+8+4*c,std::uint32_t(std::lround(xyz[i][c]*65536)));at+=20;}
        else{Be(profile,at,0x63757276);Be(profile,at+8,1);profile[at+12]=std::byte{1};at+=28;}
    }
    return profile;
}
// Gray profile with a linear kTRC.
inline Bytes LinearGrayProfile(){
    auto profile=IccHeader(160,0x47524159,0x58595a20,0x6d6e7472,1);
    Be(profile,132,0x6b545243);Be(profile,136,144);Be(profile,140,14);
    Be(profile,144,0x63757276);Be(profile,152,1);profile[156]=std::byte{1};return profile;
}
// CMYK printer profile, lut8 A2B0 to Lab with a 2-point grid whose output
// depends on K only: no black ink is Lab white, full black ink is Lab black.
inline Bytes KOnlyCmykProfile(){
    constexpr std::size_t lut=48+4*256+16*3+3*256;
    auto profile=IccHeader(144+lut,0x434d594b,0x4c616220,0x70727472,1);
    Be(profile,132,0x41324230);Be(profile,136,144);Be(profile,140,std::uint32_t(lut));
    const std::size_t at=144;Be(profile,at,0x6d667431);
    profile[at+8]=std::byte{4};profile[at+9]=std::byte{3};profile[at+10]=std::byte{2};
    for(unsigned i=0;i<3;++i)Be(profile,at+12+i*16,65536);
    std::size_t p=at+48;
    for(unsigned c=0;c<4;++c)for(unsigned i=0;i<256;++i)profile[p++]=std::byte(i);
    for(unsigned g=0;g<16;++g){profile[p++]=std::byte(g&1?0:255);profile[p++]=std::byte{128};profile[p++]=std::byte{128};}
    for(unsigned c=0;c<3;++c)for(unsigned i=0;i<256;++i)profile[p++]=std::byte(i);
    return profile;
}
inline double SrgbEncode(double linear){
    return linear<=0.0031308?12.92*linear:1.055*std::pow(linear,1/2.4)-0.055;
}
// CCITT strips written by libtiff 4.7.2 (through Pillow 13.0.0), independent of
// this repository's decoder: one strip each, MSB-first, black = Black(x,y).
// "runs" codes every terminating and make-up run length once in white and once in
// black; "texture" exercises pass, horizontal and all vertical modes. The number
// after g3 is T4Options (1: two-dimensional, 4: byte-aligned EOLs). fax_file_g4 is
// the complete BlackIsZero file around the G4 texture; gray_jpeg is a Pillow JPEG.
inline unsigned FaxRun(unsigned i){return i<64?i:64*(i-63);}
constexpr unsigned fax_runs_width=5200,fax_runs_height=104,fax_texture_width=67,fax_texture_height=40;
inline bool FaxRuns(unsigned x,unsigned y){const auto w=FaxRun(y);return x>=w&&x<w+FaxRun((y*37+5)%104);}
inline bool FaxTexture(unsigned x,unsigned y,unsigned seed=0){return (x*x/7+y*3+((x*y)>>4)+seed)%11<4;}
inline Bytes Hex(const char* text){
    const auto digit=[](char c){return unsigned(c<='9'?c-'0':c-'a'+10);};
    Bytes b;for(;*text;text+=2)b.push_back(std::byte(digit(text[0])*16+digit(text[1])));return b;
}
inline constexpr const char* fax_runs_mh=
    "35301f01fda01c36807c07c580703a06e03e9ad080e03e03fb1cb06501f01f48c02a86e03ed740e0ce03e03eb0f02801f01fac980d0dc07d9930a06500f80f8200383380f80ff8400e06e03edf00201ac07c07c5000c0d43701f"
    "0158d201f01f34d41b007c07d580a80e41b80fa6cd40ac200f80f9204e0ae03e03fa80180530dc07db0640100c00f80f96002e07003e03f8060203701f66ad800805c07c07c480500b403e03c9405602c1b80f9b2c00260d203e"
    "03e100480661b80f80b12030807c07d500020d601f01f0c00302606e03e0214c1a1407c07ca81b05501f01f81203b86e03eda0a0130c00f80f8d001402401f01e5a01503206e03ed32d01606e03e03e5c01702b01f01e0a02801"
    "40dc07d90a80290cd01f01f4002a0c90dc07c070a02b01f0dc07c5c02c0d401f01f1c02d02506e03e0345404201f01f020050db01f01e5800a03a86e03e981200b0401f01f185205201f01e0405302d06e03ed5030540d003e03"
    "f45505801f01e140240120dc07da1200250cb01f01e3405803c3701f01e5605901d0dc07e4a05a0d201f01e2405b03606e03e0260c4a603e03f5804b06d01f01e2c03203986e03e9a180330a03e03fe03406401f01e120d9a815"
    "03701f6bd491a81003e03a665cd409c07c0715806e6a0303701f65a8363503003e02cb00373506601f0154e064350170dc076a653506a01f0130b068350340dc07d8a86735c07c04b4661a86b80f80c2a0669a81343701f6ad40"
    "691a8803e023c0699a82b00fb0266a1a81483701f37a806a9a82e03e9a356b1a81b80fa612006b9a819437017a806c1a82801f6d2d006c9a81600fb644006d1a80a86ec5406d9a83400fb5d4c04c1a82d86e03ed3a8001f01fdd"
    "404d1a86a80fb50b0060d40961b80fb7a84d9a8c07da740106a0a803ecd1500186a0760dc056a001a6a0e03ecc700123505301f680200133502d86e99a80014350d803ec89400153505901f37060016350130dda7500017350cc"
    "01f6eaa001c350c80dc07e550001d3501e0ddbd401e350d301fd820001f3503686e02750";
inline constexpr const char* fax_runs_g3=
    "00135301f01fda000470da01f01f16001703a06e03e9ad00060380f80fec7001b06501f01f4800380550dc07dae8001e0ce03e03eb0003e05003e03f5800cc0686e03ecc9800d032807c07c10004e0ce03e03fe002801c0dc07d"
    "be000900d603e03e28002181a86e03e02b0003a403e03e68003a83600f80fab001a80e41b80fa6cd4006b0803e03e480029c15c07c07f5001180530dc07db064002201801f01f2c0012e07003e03f80020c0406e03ecd5b00108"
    "05c07c07c48005402d00f80f25000ab0160dc07cd960004983480f80f84001480661b80f80b1200098403e03ea8002041ac03e03e18008181303701f010a600234280f80f950008d82a80f80fc0008901dc3701f6d0500089860"
    "07c07c680045009007c07968004540c81b80fb4cb4004581b80f80f970011702b01f01e0a001280140dc07d90a8004a433407c07d0002541921b80f80e140009580f86e03e2e002581a803e03e38009681283701f01a2a002084"
    "03e03e040020a1b603e03cb0002140750dc07d3024002160803e03e300054814807c078100054c0b41b80fb540c005503400f80fd00055416007c07850004900483701f68480024a19603e03c68002b00786e03e03cac0056407"
    "43701f9280015a0d201f01e240015b03606e03e0260c0052980f80fd6002960da03e03c58002640730dc07d3430004cc280f80ff8009a03200f80f09000ecd40a81b80fb5ea00191a81003e03a66002b9a81380f80e2b0016e6a"
    "0303701f65a8004d8d40c00f80b2c0009b9a83300f80aa700164350170dc076a001653506a01f0130b00168350340dc07d8a80059cd701f012d0005986a1ae03e030a80059a6a04d0dc07dab5000b48d4401f011e002d3350560"
    "1f604c005a86a0520dc07cdea0016a9a82e03e9a350016b1a81b80fa612000b5cd40ca1b80bd4002d83505003eda5a0016c9a81600fb644000b68d40543762a0016d9a83400fb5d4c005306a0b61b80fb4ea00101f01fdd40029"
    "a350d501f6a16000b06a04b0dc07dbd40029b35180fb4e8002020d415007d9a2a002030d40ec1b80ad4002034d41c07d98e0020246a0a603ed0040020266a05b0dd33500080a1a86c01f644a0010153505901f370600202c6a02"
    "61bb4ea001017350cc01f6eaa0020386a1901b80fcaa00101d3501e0ddbd400203c6a1a603fb0400101f3503686e027500";
inline constexpr const char* fax_runs_g4=
    "26a76436807c07c59903a06e03e9ad190e03e03fb1d906501f01f48c81543701f6ba190ce03e03eb0c81400f80fd6c80d0dc07d9936432807c07c11906701f01ff640703701f6f8c83580f80f8a3206a1b80f80ac3300f80f9a3"
    "20d803e03ead903906e03e9b3564200f80f92320ae03e03fab20530dc07db064c83003e03e58c81c00f80fe320203701f66adb205c07c07c49905a01f01e4a640583701f3658641a407c07c2320661b80f80b1232807c07d5190"
    "d601f01f0d902606e03e0214d91407c07ca9905501f01f8640ee1b80fb682990c00f80f8d3204803e03cb4c81903701f6996b20dc07c07cbb205603e03c14c80a06e03ec854c86680f80fa190c90dc07c070a1901f0dc07c5d90"
    "d401f01f1d902506e03e034559201f01f026436c07c07961903a86e03e9812641007c07c6320a403e03c08c81683701f6a81b21a007c07e8c82c00f80f0a320241b80fb4246432c07c078d1903c3701f01e56c80e86e03f250c8"
    "6900f80f123206c0dc07c04c1b2c07c07eb641b407c078b1903986e03e9a18c8501f01ff6419007c07849902a06e03ed7a8c8d408890502789a00c0de4d8d40c449403344b80b86f2ca6a0d512360681bcb39af12661af12ac09"
    "a1bcb48d448958056894e0520de5aa6a0bc48581bc4a00ca1bcb60d414449501644d80a86f2db35068891305b0de329a350d5894804b0de5366a3895a05489100760de4069a83c4a9829c48605b0de4050d436449602cc4f0098"
    "6f202e6a199122a1901bc80e9a80f06f203c6a1a7120406d0de0020020";
inline constexpr const char* fax_texture_mh=
    "3528dd3a1d0e874e9d453a13a743a1d0e9d38035b374e8743a1d0e9d3f8589f1d3a1d0e9d3a0ee13a1d621d3ef527dd513a1c0bed3ab43a743a8583bdd3a1d421d3a703577ba743a1d0e9d3a8cfc2c43a1d0e9d3a0f509d0e874"
    "3a1d3a7ec5bdd3a1d0e874e9d0e0ce13a1d621d3ef1f84e9d0e8757b808e3743a743a743a85625a7c7569d0e9f35ad42b43a1d3a7519e84e8758874e9ce509d0e8743a1d3a7ec5bdd3a1d0e8743a7500bdf743ac43a751a274f8"
    "e8743a1d3a7c3571bab43a743a7ec4bdd3a1d0e874e9d38035ed42743a1d0e9d3a844709d3a1d0e9d3a740be13a1d0e8743a74eac25a7c74ead0fba1c08df743af4ea32384e87508743a84e035a37568743a74fc595a74e8743a"
    "1d0e9f74c509d0e8743a743ef87be3a743a1d0e9d421c08e13a1d421d3a750f2b4e9d0e8743a74fb801e84ead5a74fe9be3a743ab4ea1035ed3a743a1d0e9d3abfe8dd0e9d5a74f8e0bdd3a1d0e8743a750baedd3af43eea0085"
    "09d7a1d3f1d38588750874fbe035a13a743a1d3a1f7583b509d0e8743a1d3a84e035569d3a1d0e874e9d467e13a743a1d0e9d3f08dd3a1d0e8743a74fd8b6a10e9d0e874e9d4607dd3a743ab4ea34709d5a1d3a74fb835e13a74"
    "3a1d0e9d3f625a7c74ead0ea1580b4e9d0e8743a1d3ef91c2743ac43a7578084e9d7a1f75663bb4e9d0e8743a1d3a8dc1f7c74e8743a74e9f0f84e8743a1d0e9d3f08035df1d3a1d0e874e9d43cad3a743a1d0e9d3a8c78dd0eb"
    "10e9d3f359be3a743a1d3a1f7e00750874e87569f8ba8dd5a1d3a1d42b4035e13a1d0e8743a750b0f37c756ad3a88735509d0eb10e9f8e93eea89d3f6084e9d0e874e8750b077ba743ac4e9d5e1f74e8743a1d3a1f78f3ee8743"
    "a843e3f1b835dd3ac43a74eac246e9d0e8743a1d3a8ec084e9d0e874e9d4646fba1d0e8743a74fde74e9d0e8743a74fc3871ba743a1d0e9d3a89c0";
inline constexpr const char* fax_texture_g3_0=
    "0013528dd3a1d0e874e9d453a13a743a1d0e9d38009ad9ba743a1d0e874e9fc2c4f8e9d0e874e9d000f709d0eb10e9f7a93eea89d0e0037da756874e8750b077ba743a843a74e0026aef74e8743a1d3a7519f8588743a1d3a740"
    "03ea13a1d0e8743a74fd8b7ba743a1d0e9d3a1c007384e8758874fbc7e13a743a1d5ee0031c6e874e874e8750ac4b4f8ead3a1d3e0026b5a8568743a74ea33d09d0eb10e9d3800f284e8743a1d0e9d3f62dee9d0e8743a1d3a80"
    "01bdf743ac43a751a274f8e8743a1d3a7c004d5c6ead0e9d0e9fb12f74e8743a1d3a74e0026bda84e8743a1d3a75088e13a743a1d3a74e8006f84e8743a1d0e9d3ab0969f1d3ab43ee870018df743af4ea32384e87508743a84e"
    "0026b46ead0e874e9f8b2b4e9d0e8743a1d3ee8007142743a1d0e9d0fbe1ef8e9d0e8743a750870018e13a1d421d3a750f2b4e9d0e8743a74fb8008f42756ad3a7f4df1d3a1d5a7508004d7b4e9d0e8743a74eaffa3743a7569d"
    "3e3800dee9d0e8743a1d3a85d76e9d7a1f7500030a13af43a7e3a70b10ea10e9f7c004d684e9d0e874e87dd60ed42743a1d0e874ea138009aab4e9d0e8743a74ea33f09d3a1d0e874e9f80018dd3a1d0e8743a74fd8b6a10e9d0"
    "e874e9d46002fba74e87569d468e13ab43a74e9f700135e13a743a1d0e9d3f625a7c74ead0ea15800da74e8743a1d0e9f7c8e13a1d621d3abc00613a75e87dd598eed3a743a1d0e874ea370011f7c74e8743a74e9f0f84e8743a"
    "1d0e9d3f08004d77c74e8743a1d3a750f2b4e9d0e8743a74ea31c0063743ac43a74fcd66f8e9d0e874e87df8001750874e87569f8ba8dd5a1d3a1d42b40026bc2743a1d0e874ea161e6f8ead5a7510e0026aa13a1d621d3f1d27"
    "dd513a7ec00613a743a1d3a1d42c1dee9d0eb13a7578008fba743a1d0e9d0fbc79f743a1d421f1f8dc004d774eb10e9d3ab091ba743a1d0e874ea3b00184e9d0e874e9d4646fba1d0e8743a74fde002e9d3a1d0e874e9f870e37"
    "4e8743a1d3a75138";
inline constexpr const char* fax_texture_g3_1=
    "0019a946e9d0e8743a74ea29d09d3a1d0e874e9c00504924924924104c267c258134104d24924a003ee13a1d621d3ef527dd513a1c0041049242474104d040832b08ec2082650e5402492800cd5dee9d0e8743a74ea33f0b10e8"
    "743a74e80042824924924820984c1091c5109174924924925001e709d0eb10e9f78fc274e8743abdc004104124922e8209a0810655821082682085a0450e1050019ad6a15a1d0e9d3a8cf42743ac43a74e002149204092492082"
    "6130424714184c2688e81024924a003bdf743ac43a751a274f8e8743a1d3a7c0044d5a49091d04134104c1091c406904924924920a00335ed42743a1d0e9d3a844709d3a1d0e9d3a7400210924924924104c260848e104209a08"
    "268520925001c6fba1d7a75191c2743a843a1d427001020924848e88e820984c1066c042104c2681024924824a003c509d0e8743a743ef87be3a743a1d0e9d421c0041249249a08261040832f010a09249249248250018f42756"
    "ad3a7f4df1d3a1d5a7508004824920409223a08261304247cfc18490413492412800ef74e8743a1d0e9d42ebb74ebd0fba800120924845a08261091f104083085943950904120a00335a13a743a1d3a1f7583b509d0e8743a1d3"
    "a84e00284924924904130820848f88208420984d24924904a0038dd3a1d0e8743a74fd8b6a10e9d0e874e9d460024924bc584c10674042104d34924904140066bc274e8743a1d3a7ec4b4f8e9d5a1d42b0010a49249249041308"
    "be208214124104292410421400709d3af43eeacc7769d3a1d0e8743a751b800824a9174474104c2082670c214924924924820940066bbe3a743a1d0e9d3a8795a74e8743a1d3a7518e00214b485a0826133ccac09a0826924920"
    "90414006ea10e9d0ead3f1751bab43a743a8568004124b49223a08260832b09e041223a69a082104a00335509d0eb10e9f8e93eea89d3f60021492c8e8209a081065611d84104ca1cac492082800c7dd3a1d0e874e87de3cfba1"
    "d0ea10f8fc6e002492485a08261045582082082692040924120820a00384e9d0e874e9d4646fba1d0e8743a74fde0024924924820984c1065c020c208269249249040828";
inline constexpr const char* fax_texture_g3_4=
    "00013528dd3a1d0e874e9d453a13a743a1d0e9d3800135b374e8743a1d0e9d3f8589f1d3a1d0e9d3a001ee13a1d621d3ef527dd513a1c001bed3ab43a743a8583bdd3a1d421d3a70013577ba743a1d0e9d3a8cfc2c43a1d0e9d3"
    "a001f509d0e8743a1d3a7ec5bdd3a1d0e874e9d0e001ce13a1d621d3ef1f84e9d0e8757b80018e3743a743a743a85625a7c7569d0e9f000135ad42b43a1d3a7519e84e8758874e9c0001e509d0e8743a1d3a7ec5bdd3a1d0e874"
    "3a750001bdf743ac43a751a274f8e8743a1d3a7c00013571bab43a743a7ec4bdd3a1d0e874e9d3800135ed42743a1d0e9d3a844709d3a1d0e9d3a74001be13a1d0e8743a74eac25a7c74ead0fba1c0018df743af4ea32384e875"
    "08743a84e00135a37568743a74fc595a74e8743a1d0e9f740001c509d0e8743a743ef87be3a743a1d0e9d421c0018e13a1d421d3a750f2b4e9d0e8743a74fb80011e84ead5a74fe9be3a743ab4ea10000135ed3a743a1d0e9d3a"
    "bfe8dd0e9d5a74f8e001bdd3a1d0e8743a750baedd3af43eea00018509d7a1d3f1d38588750874fbe00135a13a743a1d3a1f7583b509d0e8743a1d3a84e00135569d3a1d0e874e9d467e13a743a1d0e9d3f000018dd3a1d0e874"
    "3a74fd8b6a10e9d0e874e9d460017dd3a743ab4ea34709d5a1d3a74fb8000135e13a743a1d0e9d3f625a7c74ead0ea158001b4e9d0e8743a1d3ef91c2743ac43a757800184e9d7a1f75663bb4e9d0e8743a1d3a8dc00011f7c74"
    "e8743a74e9f0f84e8743a1d0e9d3f0800135df1d3a1d0e874e9d43cad3a743a1d0e9d3a8c700018dd0eb10e9d3f359be3a743a1d3a1f7e0001750874e87569f8ba8dd5a1d3a1d42b400135e13a1d0e8743a750b0f37c756ad3a8"
    "87000135509d0eb10e9f8e93eea89d3f600184e9d0e874e8750b077ba743ac4e9d5e00011f74e8743a1d3a1f78f3ee8743a843e3f1b8000135dd3ac43a74eac246e9d0e8743a1d3a8ec00184e9d0e874e9d4646fba1d0e8743a7"
    "4fde000174e9d0e8743a74fc3871ba743a1d0e9d3a89c0";
inline constexpr const char* fax_texture_g3_5=
    "00019a946e9d0e8743a74ea29d09d3a1d0e874e9c001412492492490413099f09604d041349249280001f709d0eb10e9f7a93eea89d0e001041249091d041341020cac23b082099439500924a0019abbdd3a1d0e874e9d467e16"
    "21d0e874e9d000010a09249249208261304247144245d2492492494001e709d0eb10e9f78fc274e8743abdc001041049248ba082682041956084209a0821681143841400019ad6a15a1d0e9d3a8cf42743ac43a74e00010a4902"
    "049249041309821238a0c2613447408124925001defba1d621d3a8d13a7c743a1d0e9d3e000113569242474104d041304247101a41249249248280019af6a13a1d0e874e9d422384e9d0e874e9d3a00108492492492082613042"
    "47082104d041342904928001c6fba1d7a75191c2743a843a1d427001020924848e88e820984c1066c042104c2681024924824a0001e284e8743a1d3a1f7c3df1d3a1d0e874ea10e001049249268209841020cbc0428249249249"
    "209400018f42756ad3a7f4df1d3a1d5a75080001209248102488e820984c1091f3f06124104d24904a0001dee9d0e8743a1d3a85d76e9d7a1f75000120924845a08261091f104083085943950904120a00019ad09d3a1d0e9d0f"
    "bac1da84e8743a1d0e9d427001424924924820984104247c41042104c269249248250001c6e9d0e8743a1d3a7ec5b50874e8743a74ea300124925e2c260833a02108269a4924820a00019af09d3a1d0e874e9fb12d3e3a756875"
    "0ac0010a49249249041308be20821412410429241042140001c274ebd0fbab31dda74e8743a1d0e9d46e0001049522e88e820984104ce184292492492490412800019aef8e9d0e8743a74ea1e569d3a1d0e874e9d46380010a5a"
    "42d0413099e65604d04134924904820a0001ba843a743ab4fc5d46ead0e9d0ea15a0010492d2488e8209820cac27810488e9a68208412800019aa84e8758874fc749f7544e9fb0010a496474104d040832b08ec2082650e56249"
    "041400018fba743a1d0e9d0fbc79f743a1d421f1f8dc0001249242d04130822ac104104134902049209041050001c274e8743a74ea3237dd0e8743a1d3a7ef000124924924104c260832e01061041349249248204140";
inline constexpr const char* fax_texture_g4=
    "26a4632e8ba23a23a23a2e8ba3119c611745d11d11d11d020b04924924924104c267c258134104d24924a210492490b4104c22f091e6124222925082492123a082682041958476104132872a0124949ab0924081249041341042"
    "47c41020c21681024924945049249249041309821238a2122e924924924a12492485a0826117841020c26134924d4208249245d041341020cab042104d0410b408a1c20a08241242924104d04108239c2141244742924828a490"
    "2049249041309821238a0c2613447408124925090492485a08260833a020826924924920a4d5a49091d04134104c1091c406904924924920b090490204924104d2081144020c26134924924a2124924924820984c1091c208413"
    "4104d0a4124a90492484584c2104720214124104208124824a082492123a23a0826130419b010841309a040924920928a092040924924820811c309a08269249241250924924d041308204197808504924924924128492484208"
    "584c267d0268209a4852412a09248102488e820984c1091f3f06124104d24904a2124924924820984208ae3704104d0a4124150492422d04130848f882041842ca1ca84820905049248ba23a08268208115808420848e9248102"
    "4924120b09249249208261041091f10410841309a4924920944249249249041309821238a2104290413492492082a4925e2c260833a02108269a4924820a104924924474104c260848e208413447490a41042828a49249249041"
    "308be208214124104292410421524921168208204247323b1082613447408124924105092a45d11d0413082099c30852492492492082549249249208261304197808420984d2492492082514b485a0826133ccac09a082692492"
    "090415049245d0410b098462123c184934924824128492d2488e8209820cac27810488e9a68208412d249242d04130848f88208209214920814524b23a082682041958476104132872b124820a1249249208268104cc70824924"
    "474904824105492485a08261045582082082692040924120820a29245d0416c26108239010492492492482082a4924924104c260832e0106104134924924820414004004";
inline constexpr const char* fax_tile_left=
    "26a4630416092494420924a10492526ac24928a0924a12492508209249410482486292408250904924a4d5a490e12092041288492492a412492820924854004004";
inline constexpr const char* fax_tile_right=
    "3f97c250824b93524124b0412092514924a104821526ad22fa510924942090492849254a10492494424924a124924a082412a4b092a49884824904a0020020";
inline constexpr const char* fax_file_g4=
    "49492a001c03000026a4632e8ba23a23a23a2e8ba3119c611745d11d11d11d020b04924924924104c267c258134104d24924a210492490b4104c22f091e6124222925082492123a082682041958476104132872a0124949ab092"
    "408124904134104247c41020c21681024924945049249249041309821238a2122e924924924a12492485a0826117841020c26134924d4208249245d041341020cab042104d0410b408a1c20a08241242924104d04108239c2141"
    "244742924828a4902049249041309821238a0c2613447408124925090492485a08260833a020826924924920a4d5a49091d04134104c1091c406904924924920b090490204924104d2081144020c26134924924a212492492482"
    "0984c1091c2084134104d0a4124a90492484584c2104720214124104208124824a082492123a23a0826130419b010841309a040924920928a092040924924820811c309a08269249241250924924d04130820419780850492492"
    "4924128492484208584c267d0268209a4852412a09248102488e820984c1091f3f06124104d24904a2124924924820984208ae3704104d0a4124150492422d04130848f882041842ca1ca84820905049248ba23a082682081158"
    "08420848e92481024924120b09249249208261041091f10410841309a4924920944249249249041309821238a2104290413492492082a4925e2c260833a02108269a4924820a104924924474104c260848e208413447490a4104"
    "2828a49249249041308be208214124104292410421524921168208204247323b1082613447408124924105092a45d11d0413082099c30852492492492082549249249208261304197808420984d2492492082514b485a0826133"
    "ccac09a082692492090415049245d0410b098462123c184934924824128492d2488e8209820cac27810488e9a68208412d249242d04130848f88208209214920814524b23a082682041958476104132872b124820a1249249208"
    "268104cc70824924474904824105492485a08261045582082082692040924120820a29245d0416c26108239010492492492482082a4924924104c260832e01061041349249248204140040040900000103000100000043000000"
    "0101030001000000280000000201030001000000010000000301030001000000040000000601030001000000010000001101040001000000080000001601030001000000280000001701040001000000140300001c0103000100"
    "00000100000000000000";
inline constexpr const char* gray_jpeg=
    "ffd8ffe000104a46494600010100000100010000ffdb0043000302020302020303030304030304050805050404050a070706080c0a0c0c0b0a0b0b0d0e12100d0e110e0b0b1016101113141515150c0f171816141812141514ff"
    "c0000b080010001801011100ffc400160001010100000000000000000000000000080709ffc40026100000010b04030000000000000000000002000103040607122233415105081113182123ffda0008010100003f00163ad646"
    "8c98b1301d6b23464c58980eb591a3262c59d4eb591a3262c4c075ac8d193162a06e61ef78c5b70d71aa53175348b90e91a0c9cf0be98228127b46307c8004a9e1486847d301ce638cc5ffd9";
}
