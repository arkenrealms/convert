#pragma once
#include "resource_profile.hpp"
namespace arken::image::v1::detail {
inline DecodeError AdmitDecode(Format format,Bytes bytes,DecodeOptions const& options){
    if(bytes.empty())return DecodeError::truncated;
    if(bytes.size()>options.maximumSourceBytes)return DecodeError::input_too_large;
    const bool tiledPng=options.resourceProfile==RasterProfile::tiledPngImport&&format==Format::png;
    if((!tiledPng&&!ValidProfile(options.resourceProfile,format))
        ||!options.maximumPixels||options.maximumPixels>DecodePixelCeiling(options.resourceProfile,format)
        ||!options.maximumDimension||options.maximumDimension>DimensionCeiling(options.resourceProfile))return DecodeError::resource_limit;
    return DecodeError::none;
}
}
