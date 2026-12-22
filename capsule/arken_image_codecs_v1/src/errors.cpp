#include "arken_image_codecs_v1/api.hpp"
namespace arken::image::v1 {
std::string_view ErrorMessage(DecodeError e) noexcept {
    switch(e){
        case DecodeError::none:return "Decoded locally.";
        case DecodeError::palette_required:return "This indexed image needs its external 768-byte palette (.pal for CEL; BGR .dat for DC6).";
        case DecodeError::invalid_palette:return "The image palette is invalid or incomplete.";
        case DecodeError::width_required:return "Diablo CEL does not store image width. Enter its frame width to import it.";
        case DecodeError::selection_out_of_range:return "The selected frame, direction or mip level does not exist.";
        case DecodeError::invalid_dimensions:return "Image dimensions are invalid or exceed the local pixel limit.";
        case DecodeError::input_too_large:case DecodeError::resource_limit:return "Image exceeds the bounded local decoder limit.";
        case DecodeError::truncated:return "The image data is truncated.";
        case DecodeError::invalid_run:return "The image contains an invalid pixel run.";
        case DecodeError::wrong_magic:return "The image header does not match its format.";
        case DecodeError::unsupported_content:case DecodeError::unsupported_compression:case DecodeError::unsupported_alpha_depth:return "This image encoding variant is not supported.";
        case DecodeError::allocation_failed:return "There is not enough memory to decode this image.";
        case DecodeError::embedded_jpeg:return "The embedded JPEG requires the browser image codec.";
        default:return "The image contains an invalid layout or size.";
    }
}
}
