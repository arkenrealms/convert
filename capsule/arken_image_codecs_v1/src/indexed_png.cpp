#include "arken_image_codecs_v1/indexed_png.hpp"
#include "png_chunks.hpp"
#include <array>
#include <algorithm>
namespace arken::image::v1 {
using namespace png_chunks;
PngEncodeResult RecolorIndexedPng(std::span<const std::byte> png,std::span<const std::uint8_t> rgba) noexcept {
  try {
    constexpr std::array<unsigned char,8> signature{137,80,78,71,13,10,26,10};
    if(png.size()<33||png.size()>32u*1024*1024||rgba.empty()||rgba.size()%4||rgba.size()>1024||
       !std::equal(signature.begin(),signature.end(),png.begin(),[](auto a,auto b){return a==std::to_integer<unsigned char>(b);})||
       number(png,8)!=13||number(png,12)!=0x49484452||png[25]!=std::byte{3})return {{},"Expected a static indexed PNG and RGBA palette"};
    const auto bitDepth=std::to_integer<unsigned>(png[24]);
    if((bitDepth!=1&&bitDepth!=2&&bitDepth!=4&&bitDepth!=8)||rgba.size()/4>(1u<<bitDepth))
      return {{},"Invalid indexed PNG depth"};
    std::vector<std::byte> rgb,alpha,out(png.begin(),png.begin()+8);
    for(std::size_t i=0;i<rgba.size();i+=4) {
      for(unsigned j=0;j<3;++j)rgb.push_back(std::byte(rgba[i+j]));
      alpha.push_back(std::byte(rgba[i+3]));
    }
    while(!alpha.empty()&&alpha.back()==std::byte{255})alpha.pop_back();
    bool palette=false,transparency=false,data=false;
    for(std::size_t at=8;at+12<=png.size();) {
      const auto length=number(png,at),kind=number(png,at+4);
      if(length>png.size()-at-12)return {{},"Truncated indexed PNG"};
      if(checksum(png.subspan(at+4,length+4))!=number(png,at+length+8))return {{},"Invalid indexed PNG checksum"};
      if(at!=8&&kind==0x49484452)return {{},"Repeated indexed PNG header"};
      if(kind==0x504c5445) {
        if(palette||data||length!=rgb.size())return {{},"Palette extent differs from source"};
        chunk(out,"PLTE",rgb,32u*1024*1024);if(!alpha.empty())chunk(out,"tRNS",alpha,32u*1024*1024);palette=true;
      }else if(kind==0x74524e53) {
        if(!palette||transparency||data||length>rgba.size()/4)return {{},"Invalid source transparency"};
        transparency=true;
      }else {
        if(kind==0x6163544c)return {{},"Animated indexed PNG unsupported"};
        if(kind==0x49444154){if(!palette)return {{},"Missing indexed PNG palette"};data=true;}
        if(out.size()+length+12>32u*1024*1024)return {{},"Indexed PNG output budget exceeded"};
        out.insert(out.end(),png.begin()+at,png.begin()+at+length+12);
        if(kind==0x49454e44&&length==0&&data&&at+12==png.size())return {std::move(out),{}};
      }
      at+=length+12;
    }
    return {{},"Invalid indexed PNG ending"};
  }catch(...){return {{},"Indexed palette replacement failed"};}
}
} // namespace arken::image::v1
