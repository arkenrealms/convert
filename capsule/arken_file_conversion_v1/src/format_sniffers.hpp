#pragma once
#include "arken_file_conversion_v1/registry.hpp"

// Signature checks for the built-in formats. Detection only: a match says the bytes are
// plausibly this format, never that they are valid.
namespace arken::file_conversion::v1::registry::sniff {
bool Png(Bytes), Jpeg(Bytes), Bmp(Bytes), Tga(Bytes), Gif(Bytes), Ico(Bytes), Cur(Bytes), Tiff(Bytes), Webp(Bytes), Dds(Bytes), Heic(Bytes), Avif(Bytes);
bool Wav(Bytes), Flac(Bytes), Aiff(Bytes), Mp3(Bytes), Opus(Bytes), Vorbis(Bytes);
bool Docx(Bytes), Rtf(Bytes), Pptx(Bytes), Odt(Bytes), Odp(Bytes), Epub(Bytes), Xlsx(Bytes), Ods(Bytes);
bool Html(Bytes), Srt(Bytes), Vtt(Bytes);
}
