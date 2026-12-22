#include "reader.hpp"
#include "decode_admission.hpp"
#include <new>
namespace arken::image::v1 {
DecodeResult DecodeRasterImage(Format format,std::span<const std::byte> bytes,const DecodeOptions& options) noexcept {
    const auto admitted=detail::AdmitDecode(format,bytes,options);if(admitted!=DecodeError::none)return detail::Failure(admitted);
    if(format!=Format::png&&format!=Format::jpeg&&format!=Format::bmp&&format!=Format::gif)return detail::Failure(DecodeError::unsupported_content);
    try{return detail::DecodeRaster(format,bytes,options);}
    catch(const std::bad_alloc&){return detail::Failure(DecodeError::allocation_failed);}
    catch(...){return detail::Failure(DecodeError::invalid_layout);}
}
}
