#include "reader.hpp"
#include <array>
#include <cstring>

namespace arken::image::v1::detail {
namespace {
using Pixel=std::array<std::uint8_t,4>;
std::uint8_t Five(std::uint32_t value) {return static_cast<std::uint8_t>(((value&31)*255+15)/31);}
// One stored true-colour value: 15/16-bit A1R5G5B5, 24-bit BGR or 32-bit BGRA. The
// 16-bit attribute bit is opaque alpha only when the extension area says so.
Pixel Colour(Bytes bytes,std::size_t at,unsigned depth,bool attribute) {
    if(depth<=16) {
        const auto value=std::uint32_t(U16(bytes,at));
        return {Five(value>>10),Five(value>>5),Five(value),static_cast<std::uint8_t>(attribute&&!(value&0x8000)?0:255)};
    }
    return {U8(bytes,at+2),U8(bytes,at+1),U8(bytes,at),depth==32?U8(bytes,at+3):std::uint8_t(255)};
}
// TGA 2.0 extension area, attributes type (byte 494): 0 states that there is no
// alpha data, 1 that the attribute bits are undefined and can be ignored, 3 that
// they are useful alpha. -1: a missing or malformed footer or extension.
int AttributesType(Bytes bytes) {
    constexpr char signature[]="TRUEVISION-XFILE.";
    if(bytes.size()<18+26||std::memcmp(bytes.data()+bytes.size()-18,signature,sizeof(signature)))return -1;
    const auto extension=U32(bytes,bytes.size()-26);
    if(extension<18||!Range(bytes,extension,495)||U16(bytes,extension)<495)return -1;
    return U8(bytes,std::size_t(extension)+494);
}
}
// Adapted from Oasis oasis_aotm_decode_tga_rgba_v1, without its process-global
// error store. Header, packet and origin semantics stay in this portable codec.
// Image types 1/9 (colour-mapped, 8- or 16-bit indices, 15/16/24/32-bit map
// entries), 2/10 (true colour, 15/16/24/32 bits) and 3/11 (gray, or 16-bit
// gray+alpha), uncompressed or RLE, in every origin. A colour map beside a
// true-colour or gray image is skipped. Interleaved storage is rejected.
DecodeResult DecodeTga(Bytes bytes, const DecodeOptions& options) {
    if(bytes.size()<18) return Failure(DecodeError::truncated);
    if(options.mipIndex) return Failure(DecodeError::selection_out_of_range);
    const auto map_type=U8(bytes,1), type=U8(bytes,2), depth=U8(bytes,16), descriptor=U8(bytes,17);
    const auto kind=type&7;
    const bool rle=(type&8)!=0, mapped=kind==1, gray=kind==3;
    if((type&0xf0) || kind<1 || kind>3 || map_type>1 || (mapped && map_type!=1) || (descriptor&0xc0))
        return Failure(DecodeError::unsupported_content,1);
    if(kind==2 ? depth!=15&&depth!=16&&depth!=24&&depth!=32 : depth!=8&&depth!=16)
        return Failure(DecodeError::unsupported_content,16);
    const std::uint32_t first=U16(bytes,3), length=map_type?U16(bytes,5):0;
    const auto map_depth=U8(bytes,7);
    if(map_type && map_depth!=15 && map_depth!=16 && map_depth!=24 && map_depth!=32)
        return Failure(DecodeError::unsupported_content,7);
    const auto width=U16(bytes,12), height=U16(bytes,14);
    if(!Dimensions(width,height,options)) return Failure(DecodeError::invalid_dimensions,12);
    const unsigned bytes_per_pixel=(depth+7u)/8, bytes_per_entry=map_type?(map_depth+7u)/8:0;
    const auto pixel_count=std::uint64_t(width)*height;
    const std::uint64_t map_offset=18+U8(bytes,0);
    std::uint64_t cursor=map_offset+std::uint64_t(length)*bytes_per_entry, pixel_index=0;
    if(cursor>bytes.size()) return Failure(DecodeError::truncated,cursor);
    // Writers disagree on the meaning (and polarity) of the single attribute bit of
    // 15/16-bit pixels, and files that leave it clear everywhere are common, so
    // without the extension's statement such pixels are opaque.
    const auto attributes=AttributesType(bytes);
    const bool attribute=attributes==3, ignore_alpha=attributes==0||attributes==1;
    DecodeResult result;
    auto& image=result.image; image.width=width; image.height=height;
    image.rgba8.resize(static_cast<std::size_t>(pixel_count)*4);
    while(pixel_index<pixel_count) {
        std::uint32_t run=1; bool repeated=false;
        if(rle) {
            if(cursor==bytes.size()) return Failure(DecodeError::truncated,cursor);
            const auto packet=U8(bytes,static_cast<std::size_t>(cursor++));
            repeated=(packet&0x80)!=0; run=(packet&0x7f)+1;
        }
        if(run>pixel_count-pixel_index) return Failure(DecodeError::invalid_run,cursor);
        const auto required=std::uint64_t(repeated?1:run)*bytes_per_pixel;
        if(!Range(bytes,cursor,required)) return Failure(DecodeError::truncated,cursor);
        for(std::uint32_t i=0;i<run;++i) {
            const auto at=static_cast<std::size_t>(cursor+(repeated?0:i*bytes_per_pixel));
            Pixel pixel;
            if(mapped) {
                const std::uint32_t index=depth==8?U8(bytes,at):U16(bytes,at);
                if(index<first || index-first>=length) return Failure(DecodeError::invalid_palette,at);
                pixel=Colour(bytes,static_cast<std::size_t>(map_offset+std::uint64_t(index-first)*bytes_per_entry),map_depth,attribute);
            } else if(gray) {
                const auto value=U8(bytes,at);
                pixel={value,value,value,depth==16?U8(bytes,at+1):std::uint8_t(255)};
            } else pixel=Colour(bytes,at,depth,attribute);
            if(ignore_alpha) pixel[3]=255;
            const auto x=static_cast<std::uint32_t>(pixel_index%width), y=static_cast<std::uint32_t>(pixel_index/width);
            const auto target_x=(descriptor&0x10)?width-1-x:x, target_y=(descriptor&0x20)?y:height-1-y;
            std::memcpy(image.rgba8.data()+(std::size_t(target_y)*width+target_x)*4,pixel.data(),4);
            ++pixel_index;
        }
        cursor+=required;
    }
    return result;
}
}
