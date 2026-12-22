#include "arken_image_codecs_v1/encode.hpp"
#include "tiff.hpp"
#include "webp.hpp"
#include "resource_profile.hpp"
#if defined(ARKEN_IMAGE_HEIF_DECODER)
#include "avif.hpp"
#endif
#include <algorithm>
#include <new>
#include <array>
#include <cstdlib>
#include <memory>
// JPEG's floating-point DCT must round the same way on native CPUs and
// WebAssembly. Fusing multiply-adds changes coefficients near quantization ties.
#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif
#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace arken::image::v1 {
namespace {
EncodeResult failure(EncodeError error){return {error,false,{}};}
struct Output {std::vector<std::byte> bytes;std::uint64_t limit;EncodeError error=EncodeError::none;};
void append(void* context,void* data,int count) noexcept {
    auto& output=*static_cast<Output*>(context);
    if(output.error!=EncodeError::none)return;
    if(count<0||std::uint64_t(count)>output.limit-output.bytes.size()){output.error=EncodeError::output_limit;return;}
    if(!count)return;
    try{const auto* first=static_cast<const std::byte*>(data);output.bytes.insert(output.bytes.end(),first,first+count);}
    catch(const std::bad_alloc&){output.error=EncodeError::allocation_failed;}
    catch(...){output.error=EncodeError::encoding_failed;}
}
EncodeResult encodeIcon(std::uint32_t width,std::uint32_t height,
    std::span<const std::uint8_t> rgba,const EncodeOptions& options) {
    constexpr std::uint32_t directoryBytes=22;
    if(options.maximumOutputBytes<=directoryBytes)return failure(EncodeError::output_limit);
    auto pngOptions=options;pngOptions.maximumOutputBytes-=directoryBytes;
    auto png=EncodeImage(Format::png,width,height,rgba,pngOptions);
    if(!png)return png;
    if(png.bytes.size()>UINT32_MAX)return failure(EncodeError::output_limit);
    std::vector<std::byte> bytes(directoryBytes+png.bytes.size());
    const auto put=[&](std::size_t offset,std::uint32_t value,unsigned count){
        for(unsigned i=0;i<count;++i)bytes[offset+i]=std::byte((value>>(8*i))&255u);
    };
    put(2,1,2);put(4,1,2); // ICONDIR: one icon, not a cursor.
    bytes[6]=std::byte(width==maximumIconDimension?0:width);
    bytes[7]=std::byte(height==maximumIconDimension?0:height);
    put(10,1,2);put(12,32,2);
    put(14,static_cast<std::uint32_t>(png.bytes.size()),4);put(18,directoryBytes,4);
    std::copy(png.bytes.begin(),png.bytes.end(),bytes.begin()+directoryBytes);
    return {EncodeError::none,false,std::move(bytes)};
}
}
EncodeResult EncodeImage(Format format,std::uint32_t width,std::uint32_t height,
    std::span<const std::uint8_t> rgba,const EncodeOptions& options) noexcept {
#if defined(ARKEN_IMAGE_HEIF_DECODER)
    constexpr bool avifEncoder=true;
#else
    constexpr bool avifEncoder=false; // AVIF needs the compiled-in libheif/libaom instance.
#endif
    if(format!=Format::png&&format!=Format::bmp&&format!=Format::jpeg&&format!=Format::tga&&format!=Format::ico&&format!=Format::tiff&&format!=Format::webp
        &&!(avifEncoder&&format==Format::avif))return failure(EncodeError::unsupported_format);
    if(!detail::ValidProfile(options.resourceProfile,format)
        ||!options.maximumOutputBytes||options.maximumOutputBytes>detail::EncodeByteCeiling(options.resourceProfile)
        ||!options.maximumPixels||options.maximumPixels>detail::EncodePixelCeiling(options.resourceProfile,format)
        ||!options.maximumDimension||options.maximumDimension>detail::DimensionCeiling(options.resourceProfile)
        ||options.jpegQuality<1||options.jpegQuality>100
        ||options.avifQuality<1||options.avifQuality>100
        ||(options.alphaPolicy!=AlphaPolicy::preserve&&options.alphaPolicy!=AlphaPolicy::flatten_white)
        ||(format!=Format::jpeg&&options.alphaPolicy!=AlphaPolicy::preserve))return failure(EncodeError::invalid_options);
    const auto pixels=std::uint64_t(width)*height;
    if(!width||!height||width>options.maximumDimension||height>options.maximumDimension||pixels>options.maximumPixels)return failure(EncodeError::invalid_dimensions);
    if(format==Format::ico&&(width>maximumIconDimension||height>maximumIconDimension))return failure(EncodeError::invalid_dimensions);
    if(format==Format::webp&&(width>maximumWebpDimension||height>maximumWebpDimension))return failure(EncodeError::invalid_dimensions);
    if(format==Format::avif&&(width>maximumAvifDimension||height>maximumAvifDimension))return failure(EncodeError::invalid_dimensions);
    if(rgba.size()!=pixels*4)return failure(EncodeError::invalid_extent);
    bool alpha=false;for(std::size_t i=3;i<rgba.size();i+=4)if(rgba[i]!=255){alpha=true;break;}
    if(format==Format::jpeg&&alpha&&options.alphaPolicy!=AlphaPolicy::flatten_white)return failure(EncodeError::alpha_requires_matte);
    try{
        if(format==Format::ico)return encodeIcon(width,height,rgba,options);
        if(format==Format::tiff)return detail::EncodeTiff(width,height,rgba,options.maximumOutputBytes,options.tiffDeflate);
        if(format==Format::webp)return detail::EncodeWebp(width,height,rgba,options);
#if defined(ARKEN_IMAGE_HEIF_DECODER)
        if(format==Format::avif)return detail::EncodeAvif(width,height,rgba,options.avifLossless,options.avifQuality,options.maximumOutputBytes);
#endif
        Output output{{},options.maximumOutputBytes};const auto w=int(width),h=int(height);int accepted=0;
        if(format==Format::png)accepted=stbi_write_png_to_func(append,&output,w,h,4,rgba.data(),w*4);
        else if(format==Format::bmp)accepted=stbi_write_bmp_to_func(append,&output,w,h,4,rgba.data());
        else if(format==Format::tga)accepted=stbi_write_tga_to_func(append,&output,w,h,4,rgba.data());
        else {
            std::vector<std::uint8_t> rgb(static_cast<std::size_t>(pixels)*3);
            for(std::size_t i=0;i<pixels;++i)for(unsigned channel=0;channel<3;++channel){
                const auto a=rgba[i*4+3];rgb[i*3+channel]=std::uint8_t((unsigned(rgba[i*4+channel])*a+255u*(255u-a)+127u)/255u);
            }
            accepted=stbi_write_jpg_to_func(append,&output,w,h,3,rgb.data(),int(options.jpegQuality));
        }
        if(output.error!=EncodeError::none)return failure(output.error);
        if(!accepted||output.bytes.empty())return failure(EncodeError::encoding_failed);
        return {EncodeError::none,format==Format::jpeg&&alpha,std::move(output.bytes)};
    }catch(const std::bad_alloc&){return failure(EncodeError::allocation_failed);}
    catch(...){return failure(EncodeError::encoding_failed);}
}
EncodeResult EncodeScalarPng16(std::uint32_t width,std::uint32_t height,
    std::span<const std::uint16_t> samples,const EncodeOptions& options) noexcept {
    const auto pixels=std::uint64_t(width)*height;
    if(!detail::ValidProfile(options.resourceProfile,Format::png)||!options.maximumPixels
        ||options.maximumPixels>detail::EncodePixelCeiling(options.resourceProfile,Format::png)
        ||!options.maximumDimension||options.maximumDimension>8192||!options.maximumOutputBytes
        ||options.maximumOutputBytes>detail::EncodeByteCeiling(options.resourceProfile)
        ||options.alphaPolicy!=AlphaPolicy::preserve)return failure(EncodeError::invalid_options);
    if(!width||!height||width>options.maximumDimension||height>options.maximumDimension
        ||pixels>options.maximumPixels)return failure(EncodeError::invalid_dimensions);
    if(samples.size()!=pixels)return failure(EncodeError::invalid_extent);
    try {
        const std::size_t stride=std::size_t(width)*2+1;
        std::vector<unsigned char> filtered(stride*height);
        for(std::uint32_t y=0;y<height;++y){
            auto* row=filtered.data()+std::size_t(y)*stride;row[0]=1; // PNG Sub filter, two bytes per scalar.
            unsigned previous_hi=0,previous_lo=0;
            for(std::uint32_t x=0;x<width;++x){const auto v=samples[std::size_t(y)*width+x];
                const unsigned hi=v>>8,lo=v&255u;
                row[1+2*x]=static_cast<unsigned char>(hi-previous_hi);
                row[2+2*x]=static_cast<unsigned char>(lo-previous_lo);previous_hi=hi;previous_lo=lo;}
        }
        int compressed_size=0;
        std::unique_ptr<unsigned char,decltype(&std::free)> compressed(
            stbi_zlib_compress(filtered.data(),static_cast<int>(filtered.size()),&compressed_size,8),&std::free);
        if(!compressed||compressed_size<=0)return failure(EncodeError::encoding_failed);
        if(std::uint64_t(compressed_size)+57>options.maximumOutputBytes)return failure(EncodeError::output_limit);
        static constexpr auto crc_table=[](){std::array<std::uint32_t,256> table{};
            for(std::uint32_t i=0;i<256;++i){auto v=i;for(unsigned bit=0;bit<8;++bit)v=(v>>1)^((v&1)?0xedb88320u:0u);table[i]=v;}return table;}();
        std::vector<std::byte> bytes;bytes.reserve(std::size_t(compressed_size)+57);
        const auto put=[&](std::uint32_t value){for(int shift=24;shift>=0;shift-=8)bytes.push_back(std::byte((value>>shift)&255));};
        const auto chunk=[&](const char* type,std::span<const unsigned char> data){
            put(static_cast<std::uint32_t>(data.size()));std::uint32_t crc=0xffffffffu;
            const auto append_crc=[&](unsigned char v){bytes.push_back(std::byte(v));crc=(crc>>8)^crc_table[(crc^v)&255u];};
            for(unsigned i=0;i<4;++i)append_crc(static_cast<unsigned char>(type[i]));
            for(const auto v:data)append_crc(v);
            put(crc^0xffffffffu);
        };
        for(const auto v:std::array<unsigned char,8>{137,80,78,71,13,10,26,10})bytes.push_back(std::byte(v));
        std::array<unsigned char,13> header{};
        for(unsigned i=0;i<4;++i){header[i]=static_cast<unsigned char>(width>>(24-8*i));header[4+i]=static_cast<unsigned char>(height>>(24-8*i));}
        header[8]=16;header[9]=0;
        chunk("IHDR",header);chunk("IDAT",{compressed.get(),static_cast<std::size_t>(compressed_size)});chunk("IEND",{});
        return {EncodeError::none,false,std::move(bytes)};
    }catch(const std::bad_alloc&){return failure(EncodeError::allocation_failed);}
    catch(...){return failure(EncodeError::encoding_failed);}
}
std::string_view EncodeErrorMessage(EncodeError error) noexcept {
    switch(error){
    case EncodeError::none:return "Image encoded";
    case EncodeError::unsupported_format:return "This output format is not supported";
    case EncodeError::invalid_dimensions:return "Image dimensions exceed the supported limits";
    case EncodeError::invalid_extent:return "RGBA bytes do not match the image dimensions";
    case EncodeError::invalid_options:return "Image export options are invalid";
    case EncodeError::alpha_requires_matte:return "JPEG transparency requires an explicit white matte";
    case EncodeError::output_limit:return "Encoded image exceeds the output byte limit";
    case EncodeError::allocation_failed:return "Image encoding could not allocate memory";
    default:return "Image encoding failed";
    }
}
PngEncodeResult EncodePng(std::uint32_t width,std::uint32_t height,std::span<const std::uint8_t> rgba) noexcept {
    auto result=EncodeImage(Format::png,width,height,rgba);
    return {std::move(result.bytes),result?std::string_view{}:EncodeErrorMessage(result.error)};
}
}
