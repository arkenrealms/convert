#include "arken_image_codecs_v1/encode.hpp"
#include "../test_support/tiff_fixtures.hpp"
#include <array>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>

namespace image=arken::image::v1;
namespace tf=tiff_fixture;
namespace fs=std::filesystem;
void Require(bool value,const char* why){if(!value)throw std::runtime_error(why);}
template<class T>void Write(const fs::path& path,const std::vector<T>& bytes){
    std::ofstream f(path,std::ios::binary);f.write(reinterpret_cast<const char*>(bytes.data()),bytes.size()*sizeof(T));Require(bool(f),"Fixture write failed");
}
tf::Bytes Read(const fs::path& path){
    const auto size=fs::file_size(path);Require(size<=64ull*1024*1024,"Fixture too large");tf::Bytes b(size);
    std::ifstream f(path,std::ios::binary);f.read(reinterpret_cast<char*>(b.data()),b.size());Require(bool(f),"Fixture read failed");return b;
}
void Reject(const tf::Bytes& b){Require(!image::DecodeImage(image::Format::tiff,b),"Invalid TIFF accepted");}
using image::DecodeError;
image::DecodeResult Decode(const tf::Bytes& b,const image::DecodeOptions& o={}){return image::DecodeImage(image::Format::tiff,b,o);}
void Expect(const tf::Bytes& b,DecodeError error,const char* why,const image::DecodeOptions& o={}){
    const auto d=Decode(b,o);
    if(d||d.issue.code!=error){std::cerr<<why<<": got "<<int(d.issue.code)<<" expected "<<int(error)<<'\n';throw std::runtime_error(why);}
}
std::vector<std::uint8_t> Expected(const tf::Spec& s,int alpha=-1){
    std::vector<std::uint8_t> out;
    for(std::size_t p=0;p<std::size_t(s.width)*s.height;++p){
        for(unsigned c=0;c<3;++c)out.push_back(std::uint8_t(s.samples[p*s.spp+c]));
        out.push_back(alpha<0?255:std::uint8_t(s.samples[p*s.spp+unsigned(alpha)]));
    }
    return out;
}
tf::Spec Rgb(unsigned w,unsigned h,unsigned spp=3,unsigned bits=8,unsigned seed=0){
    tf::Spec s;s.width=w;s.height=h;s.spp=spp;s.bits=bits;s.samples=tf::Pattern(w,h,spp,bits,seed);return s;
}
void Same(const image::DecodeResult& d,unsigned w,unsigned h,const std::vector<std::uint8_t>& rgba,const char* why,unsigned tolerance=0){
    if(!d){std::cerr<<why<<": decode failed "<<int(d.issue.code)<<'\n';throw std::runtime_error(why);}
    Require(d.image.width==w&&d.image.height==h&&d.image.rgba8.size()==rgba.size(),why);
    for(std::size_t i=0;i<rgba.size();++i)if(unsigned(std::abs(int(d.image.rgba8[i])-int(rgba[i])))>tolerance){
        std::cerr<<why<<": sample "<<i<<" got "<<int(d.image.rgba8[i])<<" expected "<<int(rgba[i])<<'\n';throw std::runtime_error(why);}
}
tf::Tag Short(std::vector<std::uint64_t> v){return {3,std::move(v),{}};}
tf::Tag Undefined(tf::Bytes raw){return {7,{},std::move(raw)};}
// Independent BT.601 YCbCr -> RGB with TIFF ReferenceBlackWhite scaling.
std::uint8_t Clamp(double v){return std::uint8_t(v<=0?0:v>=255?255:std::floor(v+0.5));}
std::array<std::uint8_t,3> FromYcbcr(double y,double cb,double cr,const double* ref){
    y=(y-ref[0])*255/(ref[1]-ref[0]);cb=(cb-ref[2])*127/(ref[3]-ref[2]);cr=(cr-ref[4])*127/(ref[5]-ref[4]);
    const double r=y+1.402*cr,b=y+1.772*cb,g=(y-0.114*b-0.299*r)/0.587;
    return {Clamp(r),Clamp(g),Clamp(b)};
}
unsigned Luma(unsigned x,unsigned y){return 40+x*20+y*7;}
unsigned Blue(unsigned bx,unsigned by){return 90+bx*20+by*5;}
unsigned Red(unsigned bx,unsigned by){return 170-by*20-bx*3;}
tf::Bytes YcbcrTiff(unsigned w,unsigned h,unsigned sh,unsigned sv,unsigned rows,unsigned compression,
    std::vector<std::uint8_t>& expected,const std::vector<std::uint64_t>& reference={}){
    tf::Page page;
    for(unsigned y0=0;y0<h;y0+=rows){
        tf::Bytes raw;const unsigned n=std::min(rows,h-y0);
        for(unsigned by=0;by<(n+sv-1)/sv;++by)for(unsigned bx=0;bx<(w+sh-1)/sh;++bx){
            for(unsigned j=0;j<sv;++j)for(unsigned i=0;i<sh;++i)
                raw.push_back(std::byte(Luma(std::min(bx*sh+i,w-1),std::min(y0+by*sv+j,h-1))));
            raw.push_back(std::byte(Blue(bx,y0/sv+by)));raw.push_back(std::byte(Red(bx,y0/sv+by)));
        }
        page.chunks.push_back(tf::Compress(raw,compression,((w+sh-1)/sh)*(sh*sv+2)));
    }
    page.tags={{256,{4,{w},{}}},{257,{4,{h},{}}},{258,Short({8,8,8})},{259,Short({compression})},{262,Short({6})},
        {277,Short({3})},{278,{4,{rows},{}}},{530,Short({sh,sv})}};
    double ref[6]={0,255,128,255,128,255};
    if(!reference.empty()){page.tags[532]={5,reference,{}};for(unsigned i=0;i<6;++i)ref[i]=double(reference[i*2])/double(reference[i*2+1]);}
    expected.clear();
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
        const auto rgb=FromYcbcr(Luma(x,y),Blue(x/sh,y/sv),Red(x/sh,y/sv),ref);
        expected.insert(expected.end(),{rgb[0],rgb[1],rgb[2],255});
    }
    return tf::Build({page});
}
std::pair<tf::Bytes,tf::Bytes> SplitJpegTables(const tf::Bytes& jpeg){
    tf::Bytes tables{std::byte{255},std::byte{216}},stream{std::byte{255},std::byte{216}};
    for(std::size_t at=2;at+4<=jpeg.size();){
        const auto marker=std::to_integer<unsigned>(jpeg[at+1]);
        if(marker==0xda){stream.insert(stream.end(),jpeg.begin()+std::ptrdiff_t(at),jpeg.end());break;}
        const auto length=(std::to_integer<unsigned>(jpeg[at+2])<<8)|std::to_integer<unsigned>(jpeg[at+3]);
        auto& target=marker==0xdb||marker==0xc4?tables:stream;
        target.insert(target.end(),jpeg.begin()+std::ptrdiff_t(at),jpeg.begin()+std::ptrdiff_t(at+2+length));at+=2+length;
    }
    tables.push_back(std::byte{255});tables.push_back(std::byte{217});
    return {tables,stream};
}
// Relabels a three-component JPEG's frame and scan component ids as 'R','G','B'.
tf::Bytes RgbCoded(tf::Bytes jpeg){
    for(std::size_t at=2;at+4<=jpeg.size();){
        const auto marker=std::to_integer<unsigned>(jpeg[at+1]);
        if(marker==0xd8){at+=2;continue;}
        const auto length=(std::to_integer<unsigned>(jpeg[at+2])<<8)|std::to_integer<unsigned>(jpeg[at+3]);
        if(marker==0xc0)for(unsigned c=0;c<3;++c)jpeg[at+4+6+c*3]=std::byte("RGB"[c]);
        if(marker==0xda){for(unsigned c=0;c<3;++c)jpeg[at+4+1+c*2]=std::byte("RGB"[c]);break;}
        at+=2+length;
    }
    return jpeg;
}
std::vector<std::uint8_t> Gradient(unsigned w,unsigned h,unsigned seed){
    std::vector<std::uint8_t> v(std::size_t(w)*h*4);
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){const auto p=(std::size_t(y)*w+x)*4;
        v[p]=std::uint8_t(x*9+seed);v[p+1]=std::uint8_t(y*13+seed*3);v[p+2]=std::uint8_t((x+y)*5);v[p+3]=255;}
    return v;
}
void Sweep(const tf::Bytes& seed,const char* name){
    for(std::size_t size=0;size<seed.size();++size)
        if(Decode(tf::Bytes(seed.begin(),seed.begin()+std::ptrdiff_t(size)))){std::cerr<<name<<" prefix "<<size<<'\n';throw std::runtime_error("Truncated TIFF accepted");}
    image::DecodeOptions bounded;bounded.maximumPixels=4096;bounded.maximumDimension=128;bounded.allowPng16BitRenderingDerivative=true;
    for(std::size_t p=0;p<seed.size();++p)for(unsigned bit:{1u,128u}){
        auto mutated=seed;mutated[p]^=std::byte(bit);
        const auto result=Decode(mutated,bounded);
        if(result)Require(result.image.rgba8.size()==std::size_t(result.image.width)*result.image.height*4,"Mutated TIFF result extent differs");
    }
}
// Adversarial page walk (external review): one valid 1x1 gray first page, then
// `pages-1` directories that all reference the same StripOffsets/StripByteCounts
// arrays of `strips` LONG entries, each a valid 1-byte extent. With 4096 pages
// and 2^19 strips this is ~4.5 MiB yet asked the old decoder for ~2.1 billion
// strip range checks before it decoded page 0. `loop` links the last directory
// back to the first.
tf::Bytes SharedStripArrays(std::size_t pages,std::uint32_t strips,bool loop){
    constexpr unsigned entries=9;constexpr std::size_t ifd_size=2+entries*12+4;
    tf::Bytes b(8);b[0]=b[1]=std::byte{'I'};tf::Put(b,2,42,2);
    const auto pixel=std::uint32_t(b.size());b.push_back(std::byte{200});b.push_back(std::byte{0});
    const auto offsets=std::uint32_t(b.size());b.resize(offsets+std::size_t(strips)*4);
    for(std::size_t i=0;i<strips;++i)tf::Put(b,offsets+i*4,pixel,4);
    const auto counts=std::uint32_t(b.size());b.resize(counts+std::size_t(strips)*4);
    for(std::size_t i=0;i<strips;++i)tf::Put(b,counts+i*4,1,4);
    const auto first=b.size();b.resize(first+pages*ifd_size);tf::Put(b,4,first,4);
    for(std::size_t p=0;p<pages;++p){
        const auto at=first+p*ifd_size;const bool shared=p>0;const std::uint32_t n=shared?strips:1;
        const std::uint32_t e[entries][4]={{256,4,1,1},{257,4,1,1},{258,3,1,8},{259,3,1,1},{262,3,1,1},
            {273,4,n,shared?offsets:pixel},{277,3,1,1},{278,4,1,1},{279,4,n,shared?counts:1}};
        tf::Put(b,at,entries,2);
        for(unsigned i=0;i<entries;++i){const auto q=at+2+i*12;
            tf::Put(b,q,e[i][0],2);tf::Put(b,q+2,e[i][1],2);tf::Put(b,q+4,e[i][2],4);tf::Put(b,q+8,e[i][3],e[i][1]==3?2:4);}
        tf::Put(b,at+2+entries*12,p+1<pages?at+ifd_size:loop?first:0,4);
    }
    return b;
}
// Overlapping directories: IFD k starts 12*k bytes after IFD 0, so each one
// reuses 511 of its predecessor's 512 entries. Every directory is in-file with
// unique tags and the chain has no loop, but `pages` x 512 entries are walked
// from a ~55 KiB file: work no honest file of that size needs, so the aggregate
// budget must reject it with resource_limit.
tf::Bytes OverlappingDirectories(unsigned pages){
    constexpr unsigned c=512;constexpr std::size_t o=8;
    Require(o+12*(std::size_t(pages)+c)<60000,"Overlapping directory fixture too large");
    tf::Bytes b(o+2+12*(std::size_t(pages)+c));b[0]=b[1]=std::byte{'I'};tf::Put(b,2,42,2);tf::Put(b,4,o,4);
    tf::Put(b,o,c,2);
    for(std::size_t j=0;j<pages+c;++j){const auto at=o+2+12*j;
        // Bytes 0-3 double as IFD (j-c)'s next link; bytes 10-11 as IFD (j+1)'s entry count.
        const std::uint64_t head=j<c?60000+j:j+1<pages+c?o+12*(j-c+1):0;
        tf::Put(b,at,head,4);
        if(j+1<pages+c){tf::Put(b,at+4,1,4);tf::Put(b,at+8,std::uint64_t(j+1<pages?c:0)<<16,4);}
    }
    return b;
}
// Instrumented builds get a proportionally looser bound.
#if defined(__SANITIZE_ADDRESS__)
constexpr double time_scale=8;
#else
constexpr double time_scale=1;
#endif
// Processor time, so that a busy host cannot fail a work bound.
template<class F>double Seconds(F f){const auto t=std::clock();f();return double(std::clock()-t)/CLOCKS_PER_SEC;}
// Page around ready-made CCITT chunks.
tf::Page FaxPage(unsigned w,unsigned h,unsigned compression,unsigned options,unsigned photo,std::vector<tf::Bytes> chunks,unsigned rows,bool reversed=false){
    tf::Page page;page.chunks=std::move(chunks);
    if(reversed)for(auto& c:page.chunks)for(auto& b:c)b=tf::Reverse(b);
    page.tags={{256,{4,{w},{}}},{257,{4,{h},{}}},{258,Short({1})},{259,Short({compression})},{262,Short({photo})},{277,Short({1})},{278,{4,{rows},{}}}};
    if(reversed)page.tags[266]=Short({2});
    if(compression==3)page.tags[292]={4,{options},{}};
    return page;
}
template<class F>std::vector<std::uint8_t> Bilevel(unsigned w,unsigned h,unsigned photo,F black){
    std::vector<std::uint8_t> v;v.reserve(std::size_t(w)*h*4);
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){const auto g=std::uint8_t(black(x,y)==(photo==0)?0:255);v.insert(v.end(),{g,g,g,255});}
    return v;
}
// Bits written as text, e.g. "000000000001 1", padded to a byte.
tf::Bytes Bits(std::string_view text){
    tf::Bytes b;unsigned n=0;
    for(char c:text){if(c==' ')continue;if(n%8==0)b.push_back(std::byte{0});if(c=='1')b.back()|=std::byte(0x80u>>(n%8));++n;}
    return b;
}
void FaxTests(unsigned& checked,std::vector<tf::Bytes>& seeds){
    struct Fixture {const char* hex;unsigned compression,options;bool runs;};
    const Fixture fixtures[]={{tf::fax_runs_mh,2,0,true},{tf::fax_runs_g3,3,0,true},{tf::fax_runs_g4,4,0,true},
        {tf::fax_texture_mh,2,0,false},{tf::fax_texture_g3_0,3,0,false},{tf::fax_texture_g3_1,3,1,false},
        {tf::fax_texture_g3_4,3,4,false},{tf::fax_texture_g3_5,3,5,false},{tf::fax_texture_g4,4,0,false}};
    const auto runs=[](unsigned x,unsigned y){return tf::FaxRuns(x,y);};
    const auto texture=[](unsigned x,unsigned y){return tf::FaxTexture(x,y);};
    constexpr unsigned tw=tf::fax_texture_width,th=tf::fax_texture_height;
    for(const auto& f:fixtures){
        const auto strip=tf::Hex(f.hex);
        const unsigned w=f.runs?tf::fax_runs_width:tw,h=f.runs?tf::fax_runs_height:th;
        for(unsigned photo:{0u,1u}){
            const auto expected=f.runs?Bilevel(w,h,photo,runs):Bilevel(w,h,photo,texture);
            for(bool reversed:{false,true}){
                const auto page=FaxPage(w,h,f.compression,f.options,photo,{strip},h,reversed);
                Same(Decode(tf::Build({page},!reversed,photo==1)),w,h,expected,"CCITT TIFF mismatch");++checked;
            }
        }
        if(f.runs)continue;
        // Every strip restarts its coding, whatever the strip before it held.
        const auto stacked=Bilevel(w,2*h,0,[](unsigned x,unsigned y){return tf::FaxTexture(x,y%th);});
        Same(Decode(tf::Build({FaxPage(w,2*h,f.compression,f.options,0,{strip,strip},h)})),w,2*h,stacked,"Multi-strip CCITT mismatch");++checked;
        // A strip cut anywhere rejects, unless only the end-of-data code was cut.
        const auto expected=Bilevel(w,h,0,texture);std::size_t accepted=0;
        for(std::size_t n=1;n<strip.size();++n){
            const auto d=Decode(tf::Build({FaxPage(w,h,f.compression,f.options,0,{tf::Bytes(strip.begin(),strip.begin()+std::ptrdiff_t(n))},h)}));
            if(d){++accepted;Require(d.image.rgba8==expected,"Cut CCITT strip gave a partial image");}
            else Require(d.issue.code==DecodeError::truncated||d.issue.code==DecodeError::invalid_run,"Cut CCITT strip misreported");
        }
        Require(accepted<=4,"Cut CCITT strips accepted");
        seeds.push_back(tf::Build({FaxPage(w,h,f.compression,f.options,0,{strip},h)}));
    }
    // The complete file as libtiff wrote it.
    Same(Decode(tf::Hex(tf::fax_file_g4)),tw,th,Bilevel(tw,th,1,texture),"libtiff Group 4 file mismatch");
    // Tiles, the right one cropped.
    for(unsigned w:{32u,24u}){
        auto page=FaxPage(w,16,4,0,0,{tf::Hex(tf::fax_tile_left),tf::Hex(tf::fax_tile_right)},16);
        page.tiled=true;page.tags.erase(278);page.tags[322]=Short({16});page.tags[323]=Short({16});
        Same(Decode(tf::Build({page})),w,16,Bilevel(w,16,0,[](unsigned x,unsigned y){return x<16?tf::FaxTexture(x,y):tf::FaxTexture(x-16,y,5);}),"Tiled CCITT mismatch");++checked;
    }
    // Hand-coded strips, 8 pixels wide. White 8: 10011. Black 8: 000101. White 0: 00110101.
    const auto white=[](unsigned,unsigned){return false;};
    const auto small=[&](unsigned compression,unsigned options,unsigned h,std::string_view bits){return FaxPage(8,h,compression,options,0,{Bits(bits)},h);};
    {
        auto page=small(4,0,2,"1 1");page.tags.erase(262);page.tags.erase(258);
        Same(Decode(tf::Build({page})),8,2,Bilevel(8,2,0,white),"CCITT defaults mismatch");
        Same(Decode(tf::Build({small(3,0,2,"10011 10011")})),8,2,Bilevel(8,2,0,white),"Group 3 without EOLs mismatch");
        Same(Decode(tf::Build({small(3,0,2,"000000000001 10011 00000000000000000000000000000000000000000001 00110101 000101")})),8,2,
            Bilevel(8,2,0,[](unsigned,unsigned y){return y==1;}),"Group 3 fill mismatch");
        Same(Decode(tf::Build({small(3,1,2,"000000000001 1 00110101 000101 000000000001 0 1 1")})),8,2,Bilevel(8,2,0,[](unsigned,unsigned){return true;}),"Group 3 2-D row mismatch");
        // Zero-length runs (white 0, black 0, white 4, black 4) are changing elements for
        // the next row's pass mode, as in files from some scanners and as libtiff reads them.
        Same(Decode(tf::Build({small(4,0,2,"001 00110101 0000110111 001 1011 011 0001 1 1")})),8,2,
            Bilevel(8,2,0,[](unsigned x,unsigned){return x>=4;}),"Zero-length run reference mismatch");
        checked+=5;
    }
    const auto reject=[&](unsigned compression,unsigned options,unsigned h,std::string_view bits,DecodeError error,const char* why){
        Expect(tf::Build({small(compression,options,h,bits)}),error,why);};
    reject(4,0,1,"0000001111 0000000000",DecodeError::unsupported_compression,"Group 4 uncompressed mode accepted");
    reject(3,3,1,"000000000001 0 0000001111 0000000000",DecodeError::unsupported_compression,"Group 3 uncompressed mode accepted");
    reject(2,0,1,"11011 00110101 0000000000",DecodeError::invalid_run,"Run past the row accepted");
    reject(2,0,1,"0111 00011 0000000000",DecodeError::invalid_run,"Runs summing past the row accepted"); // 2+7
    reject(2,0,1,"000000000001 10011 0000",DecodeError::invalid_run,"EOL inside Modified Huffman accepted");
    reject(4,0,2,"1 000000000001 000000000001",DecodeError::truncated,"Early EOFB accepted");
    reject(3,0,2,"000000000001 10011 000000000001 000000000001 000000000001",DecodeError::truncated,"Early RTC accepted");
    reject(3,1,1,"1 10011 000000000000",DecodeError::invalid_run,"Two-dimensional Group 3 without EOL accepted");
    reject(3,0,1,"000000000001 0111 000000000001 0000",DecodeError::invalid_run,"Premature EOL accepted");
    reject(4,0,1,"0001 1 0000000",DecodeError::invalid_run,"Pass beyond the reference row accepted");
    reject(4,0,1,"011 0000000000",DecodeError::invalid_run,"Vertical mode past the row accepted");
    reject(4,0,2,"1",DecodeError::invalid_run,"Zero padding decoded as a row");
    reject(4,0,9,"11111111",DecodeError::truncated,"Missing last row accepted");
    {
        auto page=small(4,0,1,"1");page.tags[258]=Short({8});Expect(tf::Build({page}),DecodeError::unsupported_content,"8-bit CCITT accepted");
        page=small(4,0,1,"1");page.tags[277]=Short({2});Expect(tf::Build({page}),DecodeError::unsupported_content,"Two-sample CCITT accepted");
        page=small(4,0,1,"1");page.tags[317]=Short({2});Expect(tf::Build({page}),DecodeError::unsupported_content,"CCITT with predictor accepted");
        page=small(4,0,1,"1");page.tags[259]=Short({32771});Expect(tf::Build({page}),DecodeError::unsupported_compression,"Word-aligned Modified Huffman accepted");
    }
}
std::size_t FieldAt(const tf::Bytes& b,unsigned tag){
    const auto ifd=tf::Get(b,4);
    for(unsigned i=0;i<tf::Get(b,ifd,2);++i)if(tf::Get(b,ifd+2+i*12,2)==tag)return ifd+2+i*12;
    throw std::runtime_error("Fixture tag missing");
}
// Old-style JPEG: `stream` as the only strip, JPEGInterchangeFormat pointing at it.
tf::Page OldJpegPage(const tf::Bytes& stream,unsigned w,unsigned h){
    tf::Page page;page.chunks={stream};
    page.tags={{256,{4,{w},{}}},{257,{4,{h},{}}},{258,Short({8,8,8})},{259,Short({6})},{262,Short({6})},{277,Short({3})},{278,{4,{h},{}}},{513,{4,{0},{}}}};
    return page;
}
tf::Bytes OldJpeg(const tf::Page& page){
    auto b=tf::Build({page});const auto strip=tf::Get(b,FieldAt(b,273)+8);
    tf::Put(b,FieldAt(b,513)+8,strip,4);return b;
}
void OldJpegTests(unsigned& checked,std::vector<tf::Bytes>& seeds){
    const auto jpeg=image::EncodeImage(image::Format::jpeg,24,16,Gradient(24,16,6)).bytes;Require(!jpeg.empty(),"JPEG fixture encoding failed");
    const auto expected=image::DecodeImage(image::Format::jpeg,jpeg).image.rgba8;
    const auto page=OldJpegPage(jpeg,24,16);
    Same(Decode(OldJpeg(page)),24,16,expected,"Old-style JPEG mismatch");seeds.push_back(OldJpeg(page));
    auto p=page;p.tags[514]={4,{jpeg.size()},{}};p.tags[512]=Short({1});p.tags[530]=Short({2,2});
    Same(Decode(OldJpeg(p)),24,16,expected,"Old-style JPEG with length mismatch");
    // Files without SamplesPerPixel or BitsPerSample, or labelled gray or RGB.
    p=page;p.tags.erase(277);p.tags.erase(258);Same(Decode(OldJpeg(p)),24,16,expected,"Old-style JPEG without SamplesPerPixel mismatch");
    p=page;p.tags[277]=Short({1});p.tags[258]=Short({8});p.tags[262]=Short({1});Same(Decode(OldJpeg(p)),24,16,expected,"Gray-labelled old-style JPEG mismatch");
    p=page;p.tags[262]=Short({2});Same(Decode(OldJpeg(p)),24,16,expected,"RGB-labelled old-style JPEG mismatch");
    p.chunks={RgbCoded(jpeg)};Same(Decode(OldJpeg(p)),24,16,image::DecodeImage(image::Format::jpeg,RgbCoded(jpeg)).image.rgba8,"RGB-coded old-style JPEG mismatch");
    // The interchange length covers the headers only and the strip holds the scan.
    std::size_t scan=2;while(std::to_integer<unsigned>(jpeg[scan+1])!=0xda)scan+=2+((std::to_integer<std::size_t>(jpeg[scan+2])<<8)|std::to_integer<std::size_t>(jpeg[scan+3]));
    p=page;p.tags[514]={4,{scan},{}};auto b=OldJpeg(p);const auto start=tf::Get(b,FieldAt(b,273)+8);
    tf::Put(b,FieldAt(b,273)+8,start+scan,4);tf::Put(b,FieldAt(b,279)+8,jpeg.size()-scan,4);
    Same(Decode(b),24,16,expected,"Split old-style JPEG mismatch");
    // Several strips declared inside the one stream.
    p=page;p.chunks={tf::Bytes(jpeg.begin(),jpeg.end()-20),tf::Bytes(jpeg.end()-20,jpeg.end())};p.tags[278]={4,{8},{}};
    if(p.chunks[0].size()%2)p.chunks={tf::Bytes(jpeg.begin(),jpeg.end()-21),tf::Bytes(jpeg.end()-21,jpeg.end())};
    b=tf::Build({p});tf::Put(b,FieldAt(b,513)+8,tf::Get(b,tf::Get(b,FieldAt(b,273)+8)),4);
    Same(Decode(b),24,16,expected,"Multi-strip old-style JPEG mismatch");
    const auto gray=tf::Hex(tf::gray_jpeg);
    p=OldJpegPage(gray,24,16);p.tags[277]=Short({1});p.tags[258]=Short({8});p.tags[262]=Short({1});
    Same(Decode(OldJpeg(p)),24,16,image::DecodeImage(image::Format::jpeg,gray).image.rgba8,"Gray old-style JPEG mismatch");
    checked+=9;
    // Every other layout and damaged streams.
    p=page;p.tags.erase(513);Expect(tf::Build({p}),DecodeError::unsupported_compression,"Old-style JPEG without interchange stream accepted");
    p=page;p.tags[512]=Short({14});Expect(OldJpeg(p),DecodeError::unsupported_compression,"Lossless old-style JPEG accepted");
    p=page;p.tags[322]=Short({32});p.tags[323]=Short({16});Expect(OldJpeg(p),DecodeError::unsupported_compression,"Tiled old-style JPEG accepted");
    p=page;p.chunks={SplitJpegTables(jpeg).first};Expect(OldJpeg(p),DecodeError::unsupported_compression,"Tables-only old-style JPEG accepted");
    p=page;p.chunks[0].erase(p.chunks[0].begin());Expect(OldJpeg(p),DecodeError::unsupported_compression,"Old-style JPEG without SOI accepted");
    b=OldJpeg(page);tf::Put(b,FieldAt(b,513)+8,tf::Get(b,FieldAt(b,273)+8)+2,4);Expect(b,DecodeError::unsupported_compression,"Strip before the old-style JPEG stream accepted");
    tf::Put(b,FieldAt(b,513)+8,b.size()-1,4);Expect(b,DecodeError::truncated,"Old-style JPEG stream past the file accepted");
    b=OldJpeg(page);tf::Put(b,FieldAt(b,513)+8,4,4);Expect(b,DecodeError::invalid_layout,"Old-style JPEG stream over the header accepted");
    p=page;p.tags[514]={4,{jpeg.size()},{}};p.chunks[0].resize(jpeg.size()-2);p.chunks[0].resize(jpeg.size());
    Expect(OldJpeg(p),DecodeError::truncated,"Old-style JPEG without EOI accepted");
    p=page;p.tags[257]={4,{17},{}};Expect(OldJpeg(p),DecodeError::invalid_dimensions,"Old-style JPEG size mismatch accepted");
    p=page;p.tags[266]=Short({2});Expect(OldJpeg(p),DecodeError::unsupported_content,"FillOrder 2 old-style JPEG accepted");
    p=page;p.tags[277]=Short({4});Expect(OldJpeg(p),DecodeError::invalid_layout,"Four-sample old-style JPEG accepted");
    const auto frame=[&](unsigned marker,unsigned precision){auto j=jpeg;std::size_t at=2;
        while(std::to_integer<unsigned>(j[at+1])!=0xc0)at+=2+((std::to_integer<std::size_t>(j[at+2])<<8)|std::to_integer<std::size_t>(j[at+3]));
        j[at+1]=std::byte(marker);j[at+4]=std::byte(precision);return j;};
    p=page;p.chunks={frame(0xc1,12)};Expect(OldJpeg(p),DecodeError::unsupported_content,"12-bit JPEG accepted");
    for(unsigned marker:{0xc3u,0xc9u}){p.chunks={frame(marker,8)};Expect(OldJpeg(p),DecodeError::unsupported_compression,"Lossless or arithmetic JPEG accepted");}
    // Each scan costs a pass over the frame: their number is bounded, in both JPEG schemes.
    auto many=jpeg;many.resize(jpeg.size()-2);
    for(unsigned i=0;i<100;++i)many.insert(many.end(),jpeg.begin()+std::ptrdiff_t(scan),jpeg.end()-2);
    many.insert(many.end(),jpeg.end()-2,jpeg.end());
    p=page;p.chunks={many};Expect(OldJpeg(p),DecodeError::resource_limit,"JPEG scan flood accepted");
    p.tags.erase(513);p.tags[259]=Short({7});Expect(tf::Build({p}),DecodeError::resource_limit,"New-style JPEG scan flood accepted");
}
// JPEGTables of just under 64 KiB shared by `strips` one-row strips: thousands of
// Huffman table redefinitions (or one long comment), the real tables last. Copying
// and parsing them for every strip was work unrelated to the file size.
tf::Bytes SharedJpegTables(unsigned strips,bool comments,std::vector<std::uint8_t>& expected){
    const auto jpeg=image::EncodeImage(image::Format::jpeg,8,1,Gradient(8,1,9)).bytes;
    const auto row=image::DecodeImage(image::Format::jpeg,jpeg).image.rgba8;Require(row.size()==32,"JPEG row fixture failed");
    const auto split=SplitJpegTables(jpeg);
    tf::Bytes tables(split.first.begin(),split.first.begin()+2);
    const std::size_t room=65536-split.first.size();
    if(comments){
        const auto n=std::min<std::size_t>(room,65000);tables.resize(2+n);
        tables[2]=std::byte{255};tables[3]=std::byte{0xfe};tf::Put(tables,4,n-2,2,false);
    }else while(tables.size()+22<=room+2){ // DHT, AC table 1, one 1-bit code
        const auto at=tables.size();tables.resize(at+22);
        tables[at]=std::byte{255};tables[at+1]=std::byte{0xc4};tf::Put(tables,at+2,20,2,false);tables[at+4]=std::byte{0x11};tables[at+5]=std::byte{1};
    }
    tables.insert(tables.end(),split.first.begin()+2,split.first.end());
    Require(tables.size()>64000&&tables.size()<=65536,"JPEGTables fixture size wrong");
    tf::Page page;page.chunks.assign(strips,split.second);
    page.tags={{256,{4,{8},{}}},{257,{4,{strips},{}}},{258,Short({8,8,8})},{259,Short({7})},{262,Short({6})},{277,Short({3})},{278,{4,{1},{}}},{347,Undefined(tables)}};
    expected.clear();for(unsigned y=0;y<strips;++y)expected.insert(expected.end(),row.begin(),row.end());
    return tf::Build({page});
}
void JpegTablesTests(){
    constexpr unsigned strips=4096;constexpr double limit=1*time_scale;double worst=0;
    for(bool comments:{false,true}){
        std::vector<std::uint8_t> expected;const auto b=SharedJpegTables(strips,comments,expected);
        image::DecodeResult d;worst=std::max(worst,Seconds([&]{d=Decode(b);}));
        Same(d,8,strips,expected,"Shared JPEGTables mismatch");
    }
    std::cout<<"TIFF JPEGTables: worst decode "<<int(worst*1000)<<" ms ("<<strips<<" strips sharing 64 KiB)\n";
    Require(worst<limit,"Shared JPEGTables exceeded their time bound");
    // Many scans in each of many tiles that reach far past the image: the bound is
    // on the whole image, not per stream. One scan per tile stays accepted.
    {
        const auto tile=image::EncodeImage(image::Format::jpeg,16,2048,Gradient(16,2048,9)).bytes;
        std::size_t scan=2;while(std::to_integer<unsigned>(tile[scan+1])!=0xda)scan+=2+((std::to_integer<std::size_t>(tile[scan+2])<<8)|std::to_integer<std::size_t>(tile[scan+3]));
        const auto body=scan+2+((std::to_integer<std::size_t>(tile[scan+2])<<8)|std::to_integer<std::size_t>(tile[scan+3]));
        tf::Bytes many(tile.begin(),tile.end()-2);
        for(unsigned i=0;i<99;++i){many.insert(many.end(),tile.begin()+std::ptrdiff_t(scan),tile.begin()+std::ptrdiff_t(body));many.push_back(std::byte{0});}
        many.insert(many.end(),tile.end()-2,tile.end());
        const auto tiled=[&](const tf::Bytes& chunk){tf::Page page;page.tiled=true;page.chunks.assign(512,chunk);
            page.tags={{256,{4,{8192},{}}},{257,{4,{1},{}}},{258,Short({8,8,8})},{259,Short({7})},{262,Short({6})},{277,Short({3})},{322,Short({16})},{323,Short({2048})}};
            return tf::Build({page});};
        Require(bool(Decode(tiled(tile))),"Padded JPEG tiles rejected");
        const auto flood=tiled(many);const auto spent=Seconds([&]{Expect(flood,DecodeError::resource_limit,"JPEG scan flood across tiles accepted");});
        Require(spent<limit,"JPEG scan flood rejected too late");
        // A cut stream is damage, not a partly gray image.
        auto cut=tile;cut.resize(cut.size()/2);
        Expect(tiled(cut),DecodeError::truncated,"Cut JPEG tiles accepted");
    }
    // Zero-length runs cannot grow a row with the input.
    tf::Bytes flood;while(flood.size()<8u*1024*1024)for(auto c:Bits("00110101 0000110111 00110101 0000110111 00110101 0000110111 00110101 0000110111"))flood.push_back(c);
    const auto fax=tf::Build({FaxPage(8192,1,2,0,0,{flood},1)});image::DecodeResult d;
    const auto seconds=Seconds([&]{d=Decode(fax);});
    Require(!d&&d.issue.code==DecodeError::invalid_run&&seconds<limit,"Zero-length run flood not bounded");
    // Anything but table, restart and application segments is damage.
    std::vector<std::uint8_t> expected;const auto jpeg=image::EncodeImage(image::Format::jpeg,8,1,Gradient(8,1,9)).bytes;const auto split=SplitJpegTables(jpeg);
    const auto with=[&](tf::Bytes segment){
        auto tables=split.first;tables.insert(tables.begin()+2,segment.begin(),segment.end());
        tf::Page page;page.chunks={split.second};
        page.tags={{256,{4,{8},{}}},{257,{4,{1},{}}},{258,Short({8,8,8})},{259,Short({7})},{262,Short({6})},{277,Short({3})},{278,{4,{1},{}}},{347,Undefined(tables)}};
        return tf::Build({page});};
    Require(bool(Decode(with({})))&&bool(Decode(with(tf::Hex("ffe000074a46494600"))))&&bool(Decode(with(tf::Hex("ffdd00040000")))),"JPEGTables segments rejected");
    for(const char* bad:{"ffc0000b08000100080101110000","ffdb000405ff","ffdb000324","ffc4000330","ffdd000300","ffdbffff","00"})
        Expect(with(tf::Hex(bad)),DecodeError::invalid_layout,"Damaged JPEGTables accepted");
}
void Tests(){
    unsigned checked=0;
    for(bool little:{true,false})for(unsigned compression:{1u,32773u,8u,32946u})
        for(auto shape:{std::pair{3u,2u},{4u,2u},{1u,0u},{1u,1u},{2u,1u}}){
            const auto f=tf::Make(shape.first,shape.second,little,compression,compression==8?2:1);
            const auto d=image::DecodeImage(image::Format::tiff,f.bytes);
            Require(bool(d)&&d.image.width==7&&d.image.height==3&&d.image.rgba8==f.rgba,"TIFF sample/alpha/strip/predictor mismatch");++checked;
        }
    // Byte order x classic/BigTIFF x compression x predictor x strips/tiles x chunky/planar.
    std::vector<tf::Bytes> seeds;
    for(bool little:{true,false})for(bool big:{false,true})for(unsigned compression:{1u,5u,8u,32773u})
        for(unsigned predictor:{1u,2u})for(bool tiled:{false,true})for(unsigned planar:{1u,2u}){
            auto s=Rgb(20,18,4,8,compression+predictor);s.little=little;s.compression=compression;s.predictor=predictor;s.planar=planar;
            s.rows=5;if(tiled){s.tileW=16;s.tileH=16;}
            s.extra[338]=Short({2});
            const auto b=tf::Encode(s,big);
            Same(Decode(b),20,18,Expected(s,3),"TIFF layout/codec matrix mismatch");++checked;
            if(!little&&big&&tiled&&planar==2&&predictor==2&&(compression==5||compression==8))seeds.push_back(b);
        }
    // 16-bit samples: rendering derivative only by explicit consent.
    image::DecodeOptions allow16;allow16.allowPng16BitRenderingDerivative=true;
    for(bool little:{true,false})for(unsigned compression:{1u,5u,8u})for(unsigned predictor:{1u,2u}){
        auto s=Rgb(9,4,3,16,7);s.little=little;s.compression=compression;s.predictor=predictor;
        const auto b=tf::Encode(s);
        Expect(b,DecodeError::unsupported_content,"16-bit TIFF silently rounded");
        std::vector<std::uint8_t> expected;
        for(std::size_t p=0;p<36;++p){for(unsigned c=0;c<3;++c)expected.push_back(std::uint8_t((s.samples[p*3+c]+128)/257));expected.push_back(255);}
        const auto d=Decode(b,allow16);Same(d,9,4,expected,"16-bit TIFF derivative mismatch");
        Require(d.image.sourceBitsPerChannel==16,"16-bit TIFF source depth not reported");++checked;
    }
    // Gray 1/2/4/8/16-bit, WhiteIsZero and BlackIsZero, odd width row padding.
    for(unsigned bits:{1u,2u,4u,8u,16u})for(unsigned photo:{0u,1u})for(unsigned compression:{1u,5u,32773u}){
        auto s=Rgb(11,3,1,bits,bits);s.photometric=photo;s.compression=compression;
        const auto max=(1u<<bits)-1;std::vector<std::uint8_t> expected;
        for(auto v:s.samples){auto g=photo==0?max-v:v;const auto e=std::uint8_t(bits==16?(g+128)/257:g*255/max);expected.insert(expected.end(),{e,e,e,255});}
        const auto b=tf::Encode(s);
        if(bits==16)Expect(b,DecodeError::unsupported_content,"16-bit gray height data silently rounded");
        Same(Decode(b,allow16),11,3,expected,"Gray TIFF depth/polarity mismatch");++checked;
    }
    // FillOrder 2 (LSB-first bytes) for raw sub-byte and LZW/Deflate data.
    for(unsigned compression:{1u,5u,8u}){
        auto s=Rgb(13,3,1,1,3);s.photometric=1;s.fill=2;s.compression=compression;
        std::vector<std::uint8_t> expected;for(auto v:s.samples){const auto e=std::uint8_t(v*255);expected.insert(expected.end(),{e,e,e,255});}
        Same(Decode(tf::Encode(s)),13,3,expected,"FillOrder 2 TIFF mismatch");++checked;
    }
    // Palette with 16-bit ColorMap entries scaled to 8 bits.
    for(unsigned bits:{1u,2u,4u,8u}){
        auto s=Rgb(6,5,1,bits,bits+1);s.photometric=3;const unsigned n=1u<<bits;
        std::vector<std::uint64_t> map(3*n);for(unsigned i=0;i<3*n;++i)map[i]=(i*7919u+1234u)%65536u;
        s.extra[320]=Short(map);std::vector<std::uint8_t> expected;
        for(auto v:s.samples){for(unsigned c=0;c<3;++c)expected.push_back(std::uint8_t((map[c*n+v]+128)/257));expected.push_back(255);}
        Same(Decode(tf::Encode(s)),6,5,expected,"Palette TIFF mismatch");++checked;
        auto missing=s;missing.extra.erase(320);Expect(tf::Encode(missing),DecodeError::invalid_palette,"Palette without ColorMap accepted");
        auto shortMap=s;map.pop_back();shortMap.extra[320]=Short(map);Expect(tf::Encode(shortMap),DecodeError::invalid_palette,"Short ColorMap accepted");
    }
    // LZW stress: table growth through 12 bits, Clear codes and KwKwK runs.
    {
        auto noise=Rgb(96,64,3,8,99);noise.compression=5;noise.rows=64;
        const auto b=tf::Encode(noise);Same(Decode(b),96,64,Expected(noise),"LZW table growth mismatch");
        auto flat=Rgb(64,64,1,8);flat.photometric=1;flat.compression=5;flat.rows=64;for(auto& v:flat.samples)v=77;
        std::vector<std::uint8_t> expected(64*64*4);for(std::size_t i=0;i<expected.size();++i)expected[i]=i%4==3?255:77;
        Same(Decode(tf::Encode(flat)),64,64,expected,"LZW KwKwK mismatch");
        auto page=tf::MakePage(flat);
        page.chunks[0]=tf::Lzw(tf::Bytes(64*64+1,std::byte{77}));Expect(tf::Build({page}),DecodeError::invalid_layout,"LZW overrun accepted");
        page.chunks[0]=tf::Lzw(tf::Bytes(64*64-1,std::byte{77}));Expect(tf::Build({page}),DecodeError::truncated,"Short LZW accepted");
        page.chunks[0]={std::byte{0},std::byte{1},std::byte{2},std::byte{3}};Expect(tf::Build({page}),DecodeError::unsupported_compression,"Old-style LZW accepted");
        checked+=2;
    }
    // Orientation 1-8 against an asymmetric 3x2 image.
    for(unsigned orientation=1;orientation<=8;++orientation){
        auto s=Rgb(3,2,3,8,5);s.extra[274]=Short({orientation});
        const bool transpose=orientation>=5;const unsigned ow=transpose?2:3,oh=transpose?3:2;
        std::vector<std::uint8_t> expected(ow*oh*4);
        for(unsigned y=0;y<2;++y)for(unsigned x=0;x<3;++x){
            unsigned dx=x,dy=y;
            switch(orientation){case 2:dx=2-x;break;case 3:dx=2-x;dy=1-y;break;case 4:dy=1-y;break;
                case 5:dx=y;dy=x;break;case 6:dx=1-y;dy=x;break;case 7:dx=1-y;dy=2-x;break;case 8:dx=y;dy=2-x;break;default:break;}
            for(unsigned c=0;c<3;++c)expected[(dy*ow+dx)*4+c]=std::uint8_t(s.samples[(y*3+x)*3+c]);
            expected[(dy*ow+dx)*4+3]=255;
        }
        Same(Decode(tf::Encode(s)),ow,oh,expected,"TIFF orientation mismatch");++checked;
    }
    // Multi-page: page count, frame selection, classic and BigTIFF chains.
    for(bool big:{false,true})for(bool little:{true,false}){
        auto a=Rgb(7,5,3,8,1),g=Rgb(3,2,1,8,2),p=Rgb(4,4,1,4,3);
        a.little=g.little=p.little=little;g.photometric=1;p.photometric=3;
        std::vector<std::uint64_t> map(48);for(unsigned i=0;i<48;++i)map[i]=i*1300;p.extra[320]=Short(map);
        const auto b=tf::Build({tf::MakePage(a),tf::MakePage(g),tf::MakePage(p)},little,big);
        image::DecodeOptions o;
        for(unsigned page=0;page<3;++page){o.frameIndex=page;const auto d=Decode(b,o);
            Require(bool(d)&&d.image.frameCount==3,"TIFF page count wrong");
            Require(d.image.width==(page==0?7u:page==1?3u:4u),"TIFF page selection wrong");}
        Same(Decode(b),7,5,Expected(a),"First TIFF page mismatch");
        o.frameIndex=1;std::vector<std::uint8_t> gray;for(auto v:g.samples)gray.insert(gray.end(),{std::uint8_t(v),std::uint8_t(v),std::uint8_t(v),255});
        Same(Decode(b,o),3,2,gray,"Second TIFF page mismatch");
        o.frameIndex=3;Expect(b,DecodeError::selection_out_of_range,"Missing TIFF page accepted",o);
        if(big&&!little)seeds.push_back(b);
        checked+=3;
    }
    // CMYK: inversion formula without a profile, skcms A2B with one.
    {
        auto s=Rgb(5,4,5,8,4);s.photometric=5;s.extra[338]=Short({2});
        std::vector<std::uint8_t> expected;
        for(std::size_t i=0;i<20;++i){const auto* c=&s.samples[i*5];
            for(unsigned k=0;k<3;++k)expected.push_back(std::uint8_t(((255-c[k])*(255-c[3])+127)/255));
            expected.push_back(std::uint8_t(c[4]));}
        Same(Decode(tf::Encode(s)),5,4,expected,"CMYK inversion mismatch");
        auto s16=Rgb(5,4,4,16,4);s16.photometric=5;expected.clear();
        for(std::size_t i=0;i<20;++i){const auto* c=&s16.samples[i*4];
            for(unsigned k=0;k<3;++k)expected.push_back(std::uint8_t(((std::uint64_t(65535-c[k])*(65535-c[3])+32767)/65535+128)/257));
            expected.push_back(255);}
        Expect(tf::Encode(s16),DecodeError::unsupported_content,"16-bit CMYK silently rounded");
        Same(Decode(tf::Encode(s16),allow16),5,4,expected,"16-bit CMYK mismatch");
        tf::Spec ink;ink.width=3;ink.height=1;ink.spp=4;ink.photometric=5;ink.rows=1;
        ink.samples={255,0,0,0, 0,0,0,255, 40,200,90,128};ink.extra[34675]=Undefined(tf::KOnlyCmykProfile());
        const auto d=Decode(tf::Encode(ink));
        Require(bool(d),"CMYK ICC TIFF rejected");
        for(unsigned c=0;c<3;++c)Require(d.image.rgba8[c]>=250&&d.image.rgba8[4+c]<=5,"CMYK profile not applied (pure cyan must be white under a K-only profile)");
        Require(d.image.rgba8[8]==d.image.rgba8[9]&&d.image.rgba8[9]==d.image.rgba8[10]&&d.image.rgba8[8]>90&&d.image.rgba8[8]<150,"CMYK profile midpoint wrong");
        auto assoc=s;assoc.extra[338]=Short({1});Expect(tf::Encode(assoc),DecodeError::unsupported_content,"Premultiplied CMYK accepted");
        auto inks=s;inks.extra[332]=Short({2});Expect(tf::Encode(inks),DecodeError::unsupported_content,"Non-CMYK ink set accepted");
        seeds.push_back(tf::Encode(ink));checked+=3;
    }
    // Uncompressed YCbCr 1x1, 2x1, 2x2 with chroma replication, BT.601, ReferenceBlackWhite.
    for(auto sub:{std::pair{1u,1u},{2u,1u},{2u,2u}})for(unsigned compression:{1u,5u,32773u}){
        std::vector<std::uint8_t> expected;
        Same(Decode(YcbcrTiff(7,5,sub.first,sub.second,sub.second==2?2:3,compression,expected)),7,5,expected,"YCbCr TIFF mismatch",1);
        Same(Decode(YcbcrTiff(7,5,sub.first,sub.second,4,compression,expected,{16,1,235,1,128,1,240,1,128,1,240,1})),7,5,expected,"YCbCr ReferenceBlackWhite mismatch",1);
        checked+=2;
    }
    {
        std::vector<std::uint8_t> expected;seeds.push_back(YcbcrTiff(7,5,2,2,2,1,expected));
        Expect(YcbcrTiff(7,5,2,2,3,1,expected),DecodeError::invalid_layout,"YCbCr strip splitting a chroma block accepted");
        auto s=Rgb(4,4,3,8);s.photometric=6;s.extra[530]=Short({4,2});Expect(tf::Encode(s),DecodeError::unsupported_content,"YCbCr 4x2 accepted");
        s.extra[530]=Short({1,2});Expect(tf::Encode(s),DecodeError::unsupported_content,"YCbCr 1x2 accepted");
        s.extra[530]=Short({1,1});s.planar=2;Expect(tf::Encode(s),DecodeError::unsupported_content,"Planar YCbCr accepted");
    }
    // New-style JPEG: inline tables, JPEGTables, multiple strips and tiles.
    {
        const auto encode=[](unsigned w,unsigned h,const std::vector<std::uint8_t>& rgba){
            const auto j=image::EncodeImage(image::Format::jpeg,w,h,rgba);Require(bool(j),"JPEG fixture encoding failed");return j.bytes;};
        const auto reference=[](const tf::Bytes& j){const auto d=image::DecodeImage(image::Format::jpeg,j);Require(bool(d),"JPEG reference decode failed");return d.image.rgba8;};
        const auto top=Gradient(24,8,1),bottom=Gradient(24,8,2);
        const auto jtop=encode(24,8,top),jbottom=encode(24,8,bottom);
        auto expected=reference(jtop);const auto lower=reference(jbottom);expected.insert(expected.end(),lower.begin(),lower.end());
        for(bool shared:{false,true}){
            tf::Page page;page.tags={{256,{4,{24},{}}},{257,{4,{16},{}}},{258,Short({8,8,8})},{259,Short({7})},{262,Short({6})},
                {277,Short({3})},{278,{4,{8},{}}},{530,Short({2,2})}};
            if(shared){const auto a=SplitJpegTables(jtop),b=SplitJpegTables(jbottom);
                Require(a.first==b.first,"JPEG fixture tables differ");page.tags[347]=Undefined(a.first);page.chunks={a.second,b.second};}
            else page.chunks={jtop,jbottom};
            const auto b=tf::Build({page});Same(Decode(b),24,16,expected,shared?"JPEGTables TIFF mismatch":"Inline JPEG TIFF mismatch");
            if(shared)seeds.push_back(b);
            auto rgb=page;rgb.tags[262]=Short({2});Expect(tf::Build({rgb}),DecodeError::unsupported_content,"YCbCr-coded JPEG labelled RGB accepted");
            // An RGB-coded stream (component ids R,G,B: no colour transform) under Photometric RGB.
            for(auto& chunk:rgb.chunks)chunk=RgbCoded(chunk);
            auto rgb_expected=reference(RgbCoded(jtop));const auto rgb_lower=reference(RgbCoded(jbottom));
            rgb_expected.insert(rgb_expected.end(),rgb_lower.begin(),rgb_lower.end());
            Require(rgb_expected!=expected,"RGB-coded JPEG fixture did not change the colour transform");
            Same(Decode(tf::Build({rgb})),24,16,rgb_expected,"RGB-coded JPEG TIFF mismatch");
            rgb.tags[262]=Short({6});Expect(tf::Build({rgb}),DecodeError::unsupported_content,"RGB-coded JPEG labelled YCbCr accepted");
            auto gray=page;gray.tags[262]=Short({1});gray.tags[277]=Short({1});gray.tags[258]=Short({8});
            Expect(tf::Build({gray}),DecodeError::unsupported_content,"JPEG component mismatch accepted");
            auto fill=page;fill.tags[266]=Short({2});Expect(tf::Build({fill}),DecodeError::unsupported_content,"FillOrder 2 JPEG accepted");
            if(shared){auto broken=page;auto t=broken.tags[347].raw;t.pop_back();broken.tags[347]=Undefined(t);
                Expect(tf::Build({broken}),DecodeError::invalid_layout,"Malformed JPEGTables accepted");}
            checked++;
        }
        // Two 16x16 tiles; the right tile is padded and cropped.
        auto left=Gradient(16,16,3),right=Gradient(16,16,4);
        const auto jl=encode(16,16,left),jr=encode(16,16,right);const auto rl=reference(jl),rr=reference(jr);
        std::vector<std::uint8_t> tiled(24*16*4);
        for(unsigned y=0;y<16;++y)for(unsigned x=0;x<24;++x)for(unsigned c=0;c<4;++c)
            tiled[(y*24+x)*4+c]=x<16?rl[(y*16+x)*4+c]:rr[(y*16+x-16)*4+c];
        tf::Page page;page.tiled=true;page.chunks={jl,jr};
        page.tags={{256,{4,{24},{}}},{257,{4,{16},{}}},{258,Short({8,8,8})},{259,Short({7})},{262,Short({6})},
            {277,Short({3})},{322,Short({16})},{323,Short({16})}};
        Same(Decode(tf::Build({page})),24,16,tiled,"Tiled JPEG TIFF mismatch");
        page.tags[259]=Short({6});Expect(tf::Build({page}),DecodeError::unsupported_compression,"Old-style JPEG accepted");
        checked++;
    }
    FaxTests(checked,seeds);
    OldJpegTests(checked,seeds);
    JpegTablesTests();
    // ExtraSamples: associated alpha un-premultiplied, unspecified dropped.
    {
        auto s=Rgb(6,4,4,8,8);
        for(std::size_t i=0;i<24;++i){auto* p=&s.samples[i*4];if(i==3)p[3]=0;for(unsigned c=0;c<3;++c)p[c]=p[c]*p[3]/255;}
        s.extra[338]=Short({1});std::vector<std::uint8_t> expected;
        for(std::size_t i=0;i<24;++i){const auto* p=&s.samples[i*4];
            for(unsigned c=0;c<3;++c)expected.push_back(std::uint8_t(p[3]?std::min(255u,(p[c]*255+p[3]/2)/p[3]):0));
            expected.push_back(std::uint8_t(p[3]));}
        Same(Decode(tf::Encode(s)),6,4,expected,"Associated alpha mismatch");
        s.extra[338]=Short({0});Same(Decode(tf::Encode(s)),6,4,Expected(s),"Unspecified extra sample not dropped");
        auto two=Rgb(6,4,5,8,9);two.extra[338]=Short({0,2});Same(Decode(tf::Encode(two)),6,4,Expected(two,4),"Second extra sample alpha mismatch");
        two.extra[338]=Short({3,2});Expect(tf::Encode(two),DecodeError::unsupported_content,"Unknown ExtraSamples value accepted");
        two.extra[338]=Short({2});Expect(tf::Encode(two),DecodeError::invalid_layout,"ExtraSamples count mismatch accepted");
        auto gray=Rgb(5,2,2,8,1);gray.photometric=1;gray.extra[338]=Short({1});
        for(std::size_t i=0;i<10;++i)gray.samples[i*2]=gray.samples[i*2]*gray.samples[i*2+1]/255;
        expected.clear();
        for(std::size_t i=0;i<10;++i){const auto v=gray.samples[i*2],a=gray.samples[i*2+1];
            const auto e=std::uint8_t(a?std::min(255u,(v*255+a/2)/a):0);expected.insert(expected.end(),{e,e,e,std::uint8_t(a)});}
        Same(Decode(tf::Encode(gray)),5,2,expected,"Associated gray alpha mismatch");
        auto wide=Rgb(3,2,4,16,2);wide.extra[338]=Short({1});
        for(std::size_t i=0;i<6;++i)for(unsigned c=0;c<3;++c)wide.samples[i*4+c]=std::uint32_t(std::uint64_t(wide.samples[i*4+c])*wide.samples[i*4+3]/65535);
        expected.clear();
        for(std::size_t i=0;i<6;++i){const auto* p=&wide.samples[i*4];
            for(unsigned c=0;c<3;++c){const auto u=p[3]?std::min<std::uint64_t>(65535,(std::uint64_t(p[c])*65535+p[3]/2)/p[3]):0;expected.push_back(std::uint8_t((u+128)/257));}
            expected.push_back(std::uint8_t((p[3]+128)/257));}
        Same(Decode(tf::Encode(wide),allow16),3,2,expected,"16-bit associated alpha mismatch");
        checked+=5;
    }
    // ICC profiles (tag 34675) converted to sRGB through skcms.
    {
        auto s=Rgb(8,2,3,8,6);s.extra[34675]=Undefined(tf::LinearRgbProfile());
        std::vector<std::uint8_t> expected;
        for(std::size_t i=0;i<16;++i){for(unsigned c=0;c<3;++c)expected.push_back(Clamp(255*tf::SrgbEncode(s.samples[i*3+c]/255.0)));expected.push_back(255);}
        Same(Decode(tf::Encode(s)),8,2,expected,"RGB ICC TIFF mismatch",2);
        seeds.push_back(tf::Encode(s));
        auto g=Rgb(8,2,1,8,6);g.photometric=1;g.extra[34675]=Undefined(tf::LinearGrayProfile());
        expected.clear();for(auto v:g.samples){const auto e=Clamp(255*tf::SrgbEncode(v/255.0));expected.insert(expected.end(),{e,e,e,255});}
        Same(Decode(tf::Encode(g)),8,2,expected,"Gray ICC TIFF mismatch",2);
        auto w=Rgb(4,2,3,16,6);w.extra[34675]=Undefined(tf::LinearRgbProfile());
        expected.clear();
        for(std::size_t i=0;i<8;++i){for(unsigned c=0;c<3;++c)expected.push_back(Clamp(255*tf::SrgbEncode(w.samples[i*3+c]/65535.0)));expected.push_back(255);}
        Same(Decode(tf::Encode(w),allow16),4,2,expected,"16-bit ICC TIFF mismatch",2);
        auto mismatch=g;mismatch.extra[34675]=Undefined(tf::LinearRgbProfile());Expect(tf::Encode(mismatch),DecodeError::unsupported_content,"RGB profile on gray accepted");
        auto cmyk=s;cmyk.extra[34675]=Undefined(tf::KOnlyCmykProfile());Expect(tf::Encode(cmyk),DecodeError::unsupported_content,"CMYK profile on RGB accepted");
        auto corrupt=s;auto profile=tf::LinearRgbProfile();tf::Be(profile,0,1000);corrupt.extra[34675]=Undefined(profile);
        Expect(tf::Encode(corrupt),DecodeError::invalid_layout,"ICC size mismatch accepted");
        auto huge=s;profile.assign(4*1024*1024+1,std::byte{0});huge.extra[34675]=Undefined(profile);
        Expect(tf::Encode(huge),DecodeError::resource_limit,"Oversized ICC accepted");
        checked+=3;
    }
    // Explicit rejections.
    {
        const auto base=Rgb(6,4);
        const auto variant=[&](auto change){auto s=base;change(s);return tf::Encode(s);};
        for(unsigned compression:{6u,32771u,32809u,34676u,34677u,34712u,34887u})
            Expect(variant([&](tf::Spec& s){s.compression=compression;}),DecodeError::unsupported_compression,"Unsupported TIFF compression accepted");
        for(unsigned compression:{2u,3u,4u}) // bilevel codings of 8-bit RGB
            Expect(variant([&](tf::Spec& s){s.compression=compression;}),DecodeError::unsupported_content,"Eight-bit CCITT TIFF accepted");
        Expect(variant([](tf::Spec& s){s.predictor=3;}),DecodeError::unsupported_content,"Floating-point predictor accepted");
        Expect(variant([](tf::Spec& s){s.extra[339]=Short({3,3,3});}),DecodeError::unsupported_content,"IEEE float samples accepted");
        Expect(variant([](tf::Spec& s){s.extra[339]=Short({2});}),DecodeError::unsupported_content,"Signed samples accepted");
        Expect(variant([](tf::Spec& s){s.photometric=8;}),DecodeError::unsupported_content,"CIELab accepted");
        Expect(variant([](tf::Spec& s){s.photometric=4;}),DecodeError::unsupported_content,"Transparency mask accepted");
        Expect(variant([](tf::Spec& s){s.extra[274]=Short({9});}),DecodeError::invalid_layout,"Orientation 9 accepted");
        Expect(variant([](tf::Spec& s){s.extra[266]=Short({3});}),DecodeError::invalid_layout,"FillOrder 3 accepted");
        Expect(variant([](tf::Spec& s){s.bits=12;s.samples=tf::Pattern(6,4,3,12);}),DecodeError::unsupported_content,"12-bit samples accepted");
        Expect(variant([](tf::Spec& s){s.bits=4;s.samples=tf::Pattern(6,4,3,4);}),DecodeError::unsupported_content,"4-bit RGB accepted");
        Expect(variant([](tf::Spec& s){s.photometric=3;s.spp=1;s.bits=16;s.samples=tf::Pattern(6,4,1,16);}),DecodeError::unsupported_content,"16-bit palette accepted");
        Expect(variant([](tf::Spec& s){s.tileW=20;s.tileH=16;}),DecodeError::invalid_layout,"Tile width not a multiple of 16 accepted");
        image::DecodeOptions small;small.maximumPixels=200;
        Expect(variant([](tf::Spec& s){s.tileW=16;s.tileH=16;}),DecodeError::resource_limit,"Tile larger than pixel budget accepted",small);
        Expect(variant([](tf::Spec& s){s.predictor=2;s.photometric=1;s.spp=1;s.bits=4;s.samples=tf::Pattern(6,4,1,4);}),DecodeError::unsupported_content,"Sub-byte predictor accepted");
        Expect(variant([](tf::Spec& s){s.extra[338]=Short({2});}),DecodeError::invalid_layout,"ExtraSamples without an extra sample accepted");
        Expect(variant([](tf::Spec& s){s.spp=9;s.samples=tf::Pattern(6,4,9,8);}),DecodeError::unsupported_content,"Nine samples per pixel accepted");
        auto both=tf::MakePage(base);both.tags[322]=Short({16});both.tags[323]=Short({16});both.tags[324]={4,{8},{}};both.tags[325]={4,{1},{}};
        Expect(tf::Build({both}),DecodeError::invalid_layout,"Strip and tile layout together accepted");
        auto extra=tf::MakePage(base);extra.chunks.push_back(extra.chunks.back());Expect(tf::Build({extra}),DecodeError::invalid_layout,"Strip count mismatch accepted");
        auto b=tf::Encode(base);image::DecodeOptions o;o.directionIndex=1;Expect(b,DecodeError::selection_out_of_range,"TIFF direction selection accepted",o);
        o={};o.mipIndex=1;Expect(b,DecodeError::selection_out_of_range,"TIFF mip selection accepted",o);
        auto big=tf::Encode(base,true);tf::Put(big,4,4,2);Expect(big,DecodeError::unsupported_content,"BigTIFF offset size 4 accepted");
        auto version=b;tf::Put(version,2,44,2);Expect(version,DecodeError::unsupported_content,"TIFF version 44 accepted");
        auto loop=tf::Build({tf::MakePage(base),tf::MakePage(base)});
        const auto first=tf::Get(loop,4);const auto entries=tf::Get(loop,first,2);
        const auto second=tf::Get(loop,first+2+entries*12);const auto entries2=tf::Get(loop,second,2);
        tf::Put(loop,second+2+entries2*12,first,4);Expect(loop,DecodeError::invalid_layout,"TIFF IFD loop accepted");
    }
    // Aggregate work limit. 250 ms per decode: the fixed decoder does linear work
    // on a <5 MiB source (a few ms here), the unfixed one ~2.1e9 range checks
    // (many seconds), so the bound leaves >10x headroom for slow or instrumented
    // builds while staying orders of magnitude below the vulnerable path.
    {
        constexpr std::size_t pages=4096;constexpr std::uint32_t strips=1u<<19;constexpr double limit=0.25*time_scale;
        double worst=0;image::DecodeResult d;
        const auto timed=[&](const tf::Bytes& b,std::uint32_t frame){image::DecodeOptions o;o.frameIndex=frame;
            worst=std::max(worst,Seconds([&]{d=Decode(b,o);}));return d;};
        const auto shared=SharedStripArrays(pages,strips,false);
        Require(shared.size()<5*1024*1024,"Shared-array fixture exceeds 5 MiB");
        Same(timed(shared,0),1,1,{200,200,200,255},"Shared-array TIFF first page mismatch");
        Require(d.image.frameCount==pages,"Shared-array TIFF page count wrong");
        timed(shared,pages-1);Require(!d&&d.issue.code==DecodeError::invalid_layout,"Shared-array TIFF last page accepted");
        const auto loop=SharedStripArrays(pages,strips,true);
        for(std::uint32_t frame:{0u,std::uint32_t(pages-1)}){timed(loop,frame);
            Require(!d&&d.issue.code==DecodeError::invalid_layout,"Shared-array TIFF IFD loop accepted");}
        const auto overlapping=OverlappingDirectories(pages);
        for(std::uint32_t frame:{0u,std::uint32_t(pages-1)}){timed(overlapping,frame);
            if(d||d.issue.code!=DecodeError::resource_limit){std::cerr<<"overlapping walk: got "<<int(d.issue.code)<<'\n';
                throw std::runtime_error("TIFF work budget not enforced");}}
        // A short overlapping walk stays within the budget and rejects on content.
        Expect(OverlappingDirectories(8),DecodeError::invalid_dimensions,"Small overlapping TIFF walk misreported");
        std::cout<<"TIFF work limit: worst adversarial decode "<<int(worst*1000)<<" ms ("<<shared.size()<<"-byte shared-array fixture)\n";
        Require(worst<limit,"Adversarial TIFF decode exceeded its time bound");
    }
    const auto f=tf::Make();
    auto w=image::EncodeImage(image::Format::tiff,7,3,f.rgba);
    Require(bool(w)&&!w.alphaFlattened&&w.bytes.size()==218+f.rgba.size(),"TIFF write layout wrong");
    Require(image::EncodeImage(image::Format::tiff,7,3,f.rgba).bytes==w.bytes,"TIFF encoding nondeterministic");
    auto d=image::DecodeImage(image::Format::tiff,w.bytes);Require(bool(d)&&d.image.rgba8==f.rgba,"TIFF writer lost RGBA");
    image::EncodeOptions out;out.maximumOutputBytes=w.bytes.size()-1;
    Require(image::EncodeImage(image::Format::tiff,7,3,f.rgba,out).error==image::EncodeError::output_limit,"TIFF header escaped output budget");
    out.maximumOutputBytes=w.bytes.size();Require(bool(image::EncodeImage(image::Format::tiff,7,3,f.rgba,out)),"Exact TIFF budget rejected");
    out.resourceProfile=image::RasterProfile::largeRaster;Require(!image::EncodeImage(image::Format::tiff,7,3,f.rgba,out),"TIFF broadened large profile");
    // Deflate + predictor output: lossless, deterministic, multi-strip, budgeted.
    for(auto size:{std::pair{7u,3u},{300u,200u},{1u,1u}}){
        auto rgba=size.first==7?f.rgba:Gradient(size.first,size.second,5);
        if(size.first==300)for(std::size_t i=3;i<rgba.size();i+=4)rgba[i]=std::uint8_t(i/7);
        image::EncodeOptions deflate;deflate.tiffDeflate=true;
        const auto z=image::EncodeImage(image::Format::tiff,size.first,size.second,rgba,deflate);
        Require(bool(z)&&image::EncodeImage(image::Format::tiff,size.first,size.second,rgba,deflate).bytes==z.bytes,"Deflate TIFF nondeterministic");
        Same(Decode(z.bytes),size.first,size.second,rgba,"Deflate TIFF round trip mismatch");
        if(size.first==300){
            Require(z.bytes.size()*4<rgba.size(),"Deflate TIFF did not compress a gradient");
            Require(tf::Get(z.bytes,tf::Field(z.bytes,273)+4)>1,"Deflate TIFF wrote one oversized strip");
            seeds.push_back(z.bytes);
        }
        Require(tf::Get(z.bytes,tf::Field(z.bytes,259)+8,2)==8&&tf::Get(z.bytes,tf::Field(z.bytes,317)+8,2)==2,"Deflate TIFF tags wrong");
        deflate.maximumOutputBytes=z.bytes.size()-1;
        Require(image::EncodeImage(image::Format::tiff,size.first,size.second,rgba,deflate).error==image::EncodeError::output_limit,"Deflate TIFF escaped output budget");
        deflate.maximumOutputBytes=z.bytes.size();Require(bool(image::EncodeImage(image::Format::tiff,size.first,size.second,rgba,deflate)),"Exact Deflate TIFF budget rejected");
        ++checked;
    }
    image::DecodeOptions in;in.maximumPixels=20;Require(!image::DecodeImage(image::Format::tiff,f.bytes,in),"TIFF pixel limit ignored");
    in={};in.maximumSourceBytes=f.bytes.size()-1;Require(!image::DecodeImage(image::Format::tiff,f.bytes,in),"TIFF byte limit ignored");
    in={};in.frameIndex=1;Expect(f.bytes,DecodeError::selection_out_of_range,"TIFF frame selection ignored",in);
    in={};in.resourceProfile=image::RasterProfile::largeRaster;Require(!image::DecodeImage(image::Format::tiff,f.bytes,in),"TIFF decode broadened large profile");
    for(auto [tag,value]:{std::pair{256u,9000u},{284u,3u},{259u,2u},{278u,0u},{262u,8u},{338u,4u}}){
        auto b=f.bytes;tf::Scalar(b,tag,value);Reject(b);
    }
    for(std::size_t size=0;size<f.bytes.size();++size)Reject(tf::Bytes(f.bytes.begin(),f.bytes.begin()+size));
    auto b=f.bytes;tf::Put(b,22,256,2);Reject(b); // Duplicate directory tag.
    b=f.bytes;tf::Put(b,8+2+tf::Get(b,8,2)*12,8,4);Reject(b); // Next IFD loops to itself.
    b=f.bytes;tf::Put(b,2,43,2);Reject(b); // Classic directory labelled BigTIFF.
    b=f.bytes;tf::Put(b,tf::Get(b,tf::Field(b,258)+8),16,2);Reject(b);
    b=f.bytes;tf::Put(b,tf::Get(b,tf::Field(b,273)+8),0,4);Reject(b); // Header overlap.
    b=f.bytes;const auto offsets=tf::Get(b,tf::Field(b,273)+8);tf::Put(b,offsets+4,tf::Get(b,offsets),4);Reject(b);
    b=f.bytes;tf::Put(b,tf::Field(b,273)+4,8193,4);Reject(b);
    auto pack=tf::Make(4,2,true,32773);b=pack.bytes;
    const auto first=tf::Get(b,tf::Get(b,tf::Field(b,273)+8));b[first+1]=std::byte{127};Reject(b); // Row overflow.
    auto compressed=tf::Make(4,2,true,8,2);b=compressed.bytes;b.back()^=std::byte{1};Reject(b);
    // A replicate packet for every grayscale row, with explicit no-ops.
    auto repeat=tf::Make(1,1,true,32773,1,1);b=repeat.bytes;
    const auto positions=tf::Get(b,tf::Field(b,273)+8),sizes=tf::Get(b,tf::Field(b,279)+8);
    for(unsigned row=0;row<3;++row){const auto p=tf::Get(b,positions+row*4);b[p]=std::byte{250};b[p+1]=std::byte(30+row);tf::Put(b,sizes+row*4,2,4);}
    d=image::DecodeImage(image::Format::tiff,b);Require(bool(d),"PackBits replicate failed");
    for(unsigned row=0;row<3;++row)for(unsigned x=0;x<7;++x)Require(d.image.rgba8[(row*7+x)*4]==30+row,"PackBits repeat pixels differ");
    auto truncated_repeat=b;tf::Put(truncated_repeat,sizes,1,4);Reject(truncated_repeat);
    auto leftover=pack.bytes;tf::Put(leftover,tf::Field(leftover,278)+8,3,4);Reject(leftover);
    image::DecodeOptions bounded;bounded.maximumPixels=1024;bounded.maximumDimension=64;
    const tf::Bytes* legacy[]{&f.bytes,&pack.bytes,&compressed.bytes};
    for(const auto* seed:legacy)for(std::size_t p=0;p<seed->size();++p)
        for(unsigned bit:{1u,128u}){auto mutated=*seed;mutated[p]^=std::byte(bit);
            const auto result=image::DecodeImage(image::Format::tiff,mutated,bounded);
            if(result)Require(result.image.rgba8.size()==std::size_t(result.image.width)*result.image.height*4,"Mutated TIFF result extent differs");}
    // Truncation and corruption sweeps across the broadened feature set.
    for(const auto& seed:seeds)Sweep(seed,"TIFF seed");
    std::cout<<"TIFF native profile passed: "<<checked<<" pixel variants, "<<seeds.size()<<" swept seeds, writer, malformed input and resource checks\n";
}
int main(int argc,char** argv){
    for(int i=1;i<argc;++i)if(std::string_view(argv[i])=="--version"){std::cout<<"arken-tiff-codec-tests-r6354\n";return 0;}
    try{
        if(argc==3&&std::string_view(argv[1])=="--browser-fixtures"){
            const fs::path root=argv[2];Require(root.is_absolute()&&!fs::exists(root),"Use a new absolute fixture directory");
            fs::create_directories(root.parent_path());Require(fs::create_directory(root),"Fixture destination already exists");
            constexpr unsigned width=320,height=192;std::vector<std::uint8_t> rgba(width*height*4);
            for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x){const auto p=(y*width+x)*4;
                rgba[p]=std::uint8_t(x*3);rgba[p+1]=std::uint8_t(y*5);rgba[p+2]=std::uint8_t(x+y);
                rgba[p+3]=std::uint8_t((x/32+y/32)%3==0?0:(x/32+y/32)%3==1?127:255);}
            const auto png=image::EncodeImage(image::Format::png,width,height,rgba);
            const auto tiff=image::EncodeImage(image::Format::tiff,width,height,rgba);
            Require(bool(png)&&bool(tiff),"Browser reference encoding failed");
            Write(root/"color-grid.png",png.bytes);Write(root/"color-grid.tiff",tiff.bytes);Write(root/"reference.rgba",rgba);
            std::cout<<"TIFF browser references emitted\n";return 0;
        }
        if(argc==3&&std::string_view(argv[1])=="--emit"){
            const fs::path root=argv[2];Require(root.is_absolute()&&!fs::exists(root),"Use a new absolute fixture directory");
            fs::create_directories(root.parent_path());Require(fs::create_directory(root),"Fixture destination already exists");
            const auto f=tf::Make();const auto rgba=image::EncodeImage(image::Format::tiff,7,3,f.rgba);
            Require(bool(rgba),"Reference encoding failed");Write(root/"native-rgba.tiff",rgba.bytes);Write(root/"reference.rgba",f.rgba);
            for(auto [name,little,compression]:{std::tuple{"rgb-be.tiff",false,1u},std::tuple{"rgba-packbits.tiff",true,32773u},std::tuple{"rgba-deflate.tiff",true,8u}}){
                const auto fixture=tf::Make(name==std::string_view("rgb-be.tiff")?3:4,2,little,compression,compression==8?2:1);
                Write(root/name,fixture.bytes);Write(root/(std::string(name)+".rgba"),fixture.rgba);
            }
            std::cout<<"TIFF references emitted\n";return 0;
        }
        if(argc==4&&std::string_view(argv[1])=="--check"){
            const auto d=image::DecodeImage(image::Format::tiff,Read(argv[2]));Require(bool(d),image::ErrorMessage(d.issue.code).data());
            const auto raw=Read(argv[3]);Require(raw.size()==d.image.rgba8.size()&&std::equal(raw.begin(),raw.end(),d.image.rgba8.begin(),[](auto a,auto b){return std::to_integer<unsigned>(a)==b;}),"Independent TIFF sample mismatch");
            std::cout<<"Independent TIFF exact samples passed: "<<d.image.width<<"x"<<d.image.height<<"\n";return 0;
        }
        Require(argc==1,"Unknown TIFF test argument");Tests();return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
