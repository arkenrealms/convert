#include "reader.hpp"
#include "decode_admission.hpp"
#include "tiff.hpp"
#include "webp.hpp"
#if defined(ARKEN_IMAGE_HEIF_DECODER)
#include "heif.hpp"
#include "avif.hpp"
#endif
#include <new>

namespace arken::image::v1 {
DecodeResult DecodeImage(Format format,std::span<const std::byte> bytes,const DecodeOptions& options) noexcept {
    const auto admitted=detail::AdmitDecode(format,bytes,options);if(admitted!=DecodeError::none)return detail::Failure(admitted);
    try{
        switch(format){
            case Format::pcx:return detail::DecodePcx(bytes,options);
            case Format::cel:return detail::DecodeCel(bytes,options);
            case Format::dc6:return detail::DecodeDc6(bytes,options);
            case Format::blp:return detail::DecodeBlp(bytes,options);
            case Format::dds:return detail::DecodeDds(bytes,options);
            case Format::tga:return detail::DecodeTga(bytes,options);
            case Format::ico:return detail::DecodeIco(bytes,options);
            case Format::tiff:return detail::DecodeTiff(bytes,options);
            case Format::webp:return detail::DecodeWebp(bytes,options);
#if defined(ARKEN_IMAGE_HEIF_DECODER)
            case Format::heif:return detail::DecodeHeif(bytes,options);
            case Format::avif:return detail::DecodeAvif(bytes,options);
#else
            case Format::heif:case Format::avif:return detail::Failure(DecodeError::unsupported_content);
#endif
            case Format::png:case Format::bmp:case Format::jpeg:case Format::gif:return detail::DecodeRaster(format,bytes,options);
        }
        return detail::Failure(DecodeError::unsupported_content);
    }catch(const std::bad_alloc&){return detail::Failure(DecodeError::allocation_failed);}
    catch(...){return detail::Failure(DecodeError::invalid_layout);}
}
}
