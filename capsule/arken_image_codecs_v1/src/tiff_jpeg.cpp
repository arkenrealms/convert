#include "reader.hpp"
#include "tiff.hpp"
#include <cstdlib>
#include <memory>
#include <string_view>

// A private, JPEG-only stb_image instantiation for TIFF compressions 6 and 7. stb's
// symbols are static per translation unit (STB_IMAGE_STATIC), so this mirrors
// blp_jpeg.cpp rather than reaching into raster.cpp's instance.
namespace {
constexpr std::size_t maximum_tiff_jpeg_allocation=256u*1024u*1024u+8192u; // The frame size is checked against the admitted chunk before loading.
void* tiff_jpeg_allocate(std::size_t size){return size<=maximum_tiff_jpeg_allocation?std::malloc(size):nullptr;}
[[maybe_unused]] void* tiff_jpeg_reallocate(void* pointer,std::size_t size){return size<=maximum_tiff_jpeg_allocation?std::realloc(pointer,size):nullptr;}
}
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_SIMD
#define STBI_NO_LINEAR
#define STBI_NO_THREAD_LOCALS
#define STBI_NO_FAILURE_STRINGS
#define STBI_MAX_DIMENSIONS 16384
#define STBI_MALLOC(size) tiff_jpeg_allocate(size)
#define STBI_REALLOC(pointer,size) tiff_jpeg_reallocate(pointer,size)
#define STBI_FREE(pointer) std::free(pointer)
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#if defined(__GNUC__) && !defined(__clang__)
// GCC reports a false maybe-uninitialized read of stbi__context fields when it inlines
// stbi__refill_buffer into memory-only loads; the context is fully assigned by stbi__start_mem.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#include <stb_image.h>
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace arken::image::v1::detail {
namespace {
// A baseline image has at most four scans and usual progressive scripts about
// ten. Every scan costs a pass over the whole frame whatever its size, so the
// count is bounded instead of letting tiny scans multiply the pixel work.
constexpr unsigned maximum_scans=100;
bool names(Bytes payload,std::string_view text,std::size_t minimum){
    if(payload.size()<minimum||payload.size()<text.size())return false;
    for(std::size_t i=0;i<text.size();++i)if(U8(payload,i)!=std::uint8_t(text[i]))return false;
    return true;
}
constexpr std::string_view jfif_name{"JFIF\0",5},adobe_name{"Adobe",5};
void segment(std::vector<std::byte>& output,unsigned marker,Bytes payload){
    const auto length=payload.size()+2;
    for(unsigned v:{255u,marker,unsigned(length>>8),unsigned(length&255u)})output.push_back(std::byte(v));
    output.insert(output.end(),payload.begin(),payload.end());
}
}
// The colour rule mirrors stb's: no YCbCr->RGB conversion when the frame's
// component ids are 'R','G','B', or when an Adobe APP14 marker says transform 0
// and no JFIF marker is present. Damage before the first scan is an error;
// after it, the walk stops with end=0 and the entropy decoder has the last word.
DecodeError ScanTiffJpeg(Bytes jpeg,TiffJpegInfo& info){
    info={};
    if(jpeg.size()<4||U8(jpeg,0)!=255||U8(jpeg,1)!=216)return DecodeError::invalid_layout;
    bool jfif=false,adobe_rgb=false,rgb_ids=false;
    const auto finish=[&]{info.rgb=info.components==3&&(rgb_ids||(adobe_rgb&&!jfif));return DecodeError::none;};
    const auto damaged=[&]{return info.scans?finish():DecodeError::invalid_layout;};
    for(std::size_t at=2;;){
        if(!Range(jpeg,at,2)||U8(jpeg,at)!=255)return damaged();
        const auto marker=U8(jpeg,at+1);
        if(marker==255){++at;continue;}
        if(marker==0xd9){info.end=at+2;return finish();}
        if(!Range(jpeg,at,4))return damaged();
        const std::size_t length=(std::size_t(U8(jpeg,at+2))<<8)|U8(jpeg,at+3);
        if(length<2||!Range(jpeg,at+2,length))return damaged();
        const auto payload=jpeg.subspan(at+4,length-2);
        if(!info.scans){
            if(marker==0xe0&&names(payload,jfif_name,5))jfif=true;
            if(marker==0xee&&names(payload,adobe_name,12))adobe_rgb=U8(payload,11)==0;
        }
        if(marker>=0xc0&&marker<=0xcf&&marker!=0xc4&&marker!=0xc8&&marker!=0xcc){
            if(marker>0xc2)return DecodeError::unsupported_compression; // lossless, hierarchical, arithmetic
            if(info.components||payload.size()<6)return damaged();
            if(U8(payload,0)!=8)return DecodeError::unsupported_content; // 12-bit samples
            info.height=(std::uint32_t(U8(payload,1))<<8)|U8(payload,2);
            info.width=(std::uint32_t(U8(payload,3))<<8)|U8(payload,4);
            info.components=U8(payload,5);
            if(!info.components||payload.size()!=6+std::size_t(info.components)*3)return damaged();
            if(info.components==3)rgb_ids=U8(payload,6)=='R'&&U8(payload,9)=='G'&&U8(payload,12)=='B';
        }
        at+=2+length;
        if(marker!=0xda)continue;
        if(!info.components)return DecodeError::invalid_layout;
        if(++info.scans>maximum_scans)return DecodeError::resource_limit;
        // Entropy-coded data runs to the next marker that is not stuffing, fill or RSTn.
        while(at+1<jpeg.size()&&!(U8(jpeg,at)==255&&U8(jpeg,at+1)!=0&&U8(jpeg,at+1)!=255&&(U8(jpeg,at+1)<0xd0||U8(jpeg,at+1)>0xd7)))++at;
    }
}
DecodeError CompactTiffJpegTables(Bytes tables,std::vector<std::byte>& prefix){
    if(tables.size()<4||U8(tables,0)!=255||U8(tables,1)!=216
        ||U8(tables,tables.size()-2)!=255||U8(tables,tables.size()-1)!=217)return DecodeError::invalid_layout;
    Bytes quantization[4],huffman[2][4],restart,jfif,adobe;
    const std::size_t end=tables.size()-2;
    for(std::size_t at=2;at<end;){
        if(U8(tables,at)!=255)return DecodeError::invalid_layout;
        if(at+1<end&&U8(tables,at+1)==255){++at;continue;}
        if(at+4>end)return DecodeError::invalid_layout;
        const auto marker=U8(tables,at+1);
        const std::size_t length=(std::size_t(U8(tables,at+2))<<8)|U8(tables,at+3);
        if(length<2||length>end-at-2)return DecodeError::invalid_layout;
        auto payload=tables.subspan(at+4,length-2);
        at+=2+length;
        if(marker==0xdb)while(!payload.empty()){
            const auto id=U8(payload,0);const std::size_t size=id>>4?129:65;
            if(id>>4>1||(id&15)>3||payload.size()<size)return DecodeError::invalid_layout;
            quantization[id&15]=payload.first(size);payload=payload.subspan(size);
        }else if(marker==0xc4)while(!payload.empty()){
            const auto id=U8(payload,0);
            if(id>>4>1||(id&15)>3||payload.size()<17)return DecodeError::invalid_layout;
            std::size_t size=17;for(unsigned i=1;i<=16;++i)size+=U8(payload,i);
            if(size>17+256||payload.size()<size)return DecodeError::invalid_layout;
            huffman[id>>4][id&15]=payload.first(size);payload=payload.subspan(size);
        }else if(marker==0xdd){if(payload.size()!=2)return DecodeError::invalid_layout;restart=payload;}
        else if(marker==0xe0){if(names(payload,jfif_name,5))jfif=payload.first(5);}
        else if(marker==0xee){if(names(payload,adobe_name,12))adobe=payload.first(12);}
        else if(!(marker>0xe0&&marker<=0xef)&&marker!=0xfe)return DecodeError::invalid_layout; // no frame or scan here
    }
    prefix.assign({std::byte{255},std::byte{216}});
    if(!jfif.empty())segment(prefix,0xe0,jfif);
    if(!adobe.empty())segment(prefix,0xee,adobe);
    for(const auto& table:quantization)if(!table.empty())segment(prefix,0xdb,table);
    for(const auto& kind:huffman)for(const auto& table:kind)if(!table.empty())segment(prefix,0xc4,table);
    if(!restart.empty())segment(prefix,0xdd,restart);
    return DecodeError::none;
}
DecodeError DecodeTiffJpeg(Bytes jpeg,std::uint32_t width,std::uint32_t height,
    unsigned components,bool rgb,std::vector<std::uint8_t>& samples){
    if(components!=1&&components!=3)return DecodeError::unsupported_content;
    if(jpeg.size()>std::size_t(std::numeric_limits<int>::max()))return DecodeError::invalid_layout;
    TiffJpegInfo info;
    if(const auto error=ScanTiffJpeg(jpeg,info);error!=DecodeError::none)return error;
    // Photometric must agree with the stream: RGB (2) needs an untransformed
    // RGB stream, YCbCr (6) a stream the decoder converts from YCbCr.
    if(components==3&&info.components==3&&info.rgb!=rgb)return DecodeError::unsupported_content;
    const auto* data=reinterpret_cast<const unsigned char*>(jpeg.data());
    int w=0,h=0,n=0;
    if(!stbi_info_from_memory(data,int(jpeg.size()),&w,&h,&n))return DecodeError::invalid_layout;
    if(w<=0||h<=0||std::uint32_t(w)!=width||std::uint32_t(h)!=height)return DecodeError::invalid_dimensions;
    if(unsigned(n)!=components)return DecodeError::unsupported_content;
    // stb fills whatever a cut stream does not cover, so the end marker must be there.
    if(!info.end)return DecodeError::truncated;
    int ow=0,oh=0,on=0;
    std::unique_ptr<unsigned char,decltype(&stbi_image_free)> pixels(
        stbi_load_from_memory(data,int(jpeg.size()),&ow,&oh,&on,int(components)),stbi_image_free);
    if(!pixels||ow!=w||oh!=h)return DecodeError::invalid_layout;
    samples.assign(pixels.get(),pixels.get()+std::size_t(w)*h*components);
    return DecodeError::none;
}
}
