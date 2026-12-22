#include "arken_fmt_aac_v1/aac.hpp"

namespace arken::fmt::aac {
std::string_view ErrorCode(Error error) noexcept {
    switch (error) {
    case Error::none: return "none";
    case Error::source_limit: return "source_limit";
    case Error::truncated: return "truncated";
    case Error::wrong_magic: return "wrong_magic";
    case Error::unsupported_adif: return "unsupported_adif";
    case Error::unsupported_latm: return "unsupported_latm";
    case Error::invalid_header: return "invalid_header";
    case Error::lost_sync: return "lost_sync";
    case Error::format_change: return "format_change";
    case Error::corrupt_stream: return "corrupt_stream";
    case Error::container_error: return "container_error";
    case Error::unsupported_codec: return "unsupported_codec";
    case Error::unsupported_profile: return "unsupported_profile";
    case Error::missing_configuration: return "missing_configuration";
    case Error::invalid_configuration: return "invalid_configuration";
    case Error::unsupported_channel_layout: return "unsupported_channel_layout";
    case Error::unsupported_edit_list: return "unsupported_edit_list";
    case Error::no_samples: return "no_samples";
    case Error::channel_limit: return "channel_limit";
    case Error::sample_limit: return "sample_limit";
    case Error::sample_rate_unsupported: return "sample_rate_unsupported";
    case Error::invalid_audio: return "invalid_audio";
    case Error::invalid_option: return "invalid_options";
    case Error::bitrate_unavailable: return "bitrate_unavailable";
    case Error::output_limit: return "output_limit";
    case Error::allocation_failed: return "allocation_failed";
    case Error::codec_failed: return "codec_failed";
    }
    return "unknown";
}
std::string_view ErrorMessage(Error error) noexcept {
    switch (error) {
    case Error::none: return "No error.";
    case Error::source_limit: return "The AAC source is larger than this conversion admits.";
    case Error::truncated: return "The AAC stream ends in the middle of a frame. Set skip_damaged to true to decode the complete frames.";
    case Error::wrong_magic: return "The file does not start with an ADTS AAC frame.";
    case Error::unsupported_adif: return "ADIF AAC files are not supported; only ADTS streams and AAC in MP4 containers are.";
    case Error::unsupported_latm: return "LATM/LOAS AAC streams are not supported; only ADTS streams and AAC in MP4 containers are.";
    case Error::invalid_header: return "An ADTS frame header has reserved or impossible values.";
    case Error::lost_sync: return "There are bytes between AAC frames that are not audio. Set skip_damaged to true to skip them.";
    case Error::format_change: return "The sample rate, channel layout or AAC profile changes inside the stream, which one output file cannot represent.";
    case Error::corrupt_stream: return "An AAC frame is damaged. Set skip_damaged to true to conceal damaged frames.";
    case Error::container_error: return "The MP4 container could not be read.";
    case Error::unsupported_codec: return "The audio track is not AAC.";
    case Error::unsupported_profile: return "This AAC object type is not supported.";
    case Error::missing_configuration: return "The AAC track has no decoder configuration (AudioSpecificConfig).";
    case Error::invalid_configuration: return "The AAC decoder configuration is invalid or not supported.";
    case Error::unsupported_channel_layout: return "The AAC stream describes a custom channel layout (program config element) that the decoder does not support or cannot read.";
    case Error::unsupported_edit_list: return "The edit list changes the playback rate or repeats more audio than this conversion admits.";
    case Error::no_samples: return "The file contains no AAC audio to present.";
    case Error::channel_limit: return "Only 1 to 8 channels can be decoded and 1 or 2 channels can be encoded as AAC. Set the audio channels option to 1 or 2 when encoding.";
    case Error::sample_limit: return "The decoded audio is longer than this conversion admits.";
    case Error::sample_rate_unsupported: return "AAC cannot store this sample rate. Set the audio sample_rate option to 8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 64000, 88200 or 96000.";
    case Error::invalid_audio: return "The audio to encode is empty or inconsistent.";
    case Error::invalid_option: return "bitrate_kbps must be from 8 to 1152 and vbr from 1 to 5, and only one of them can be set.";
    case Error::bitrate_unavailable: return "AAC-LC cannot use this bitrate at this sample rate and channel count.";
    case Error::output_limit: return "The encoded audio is larger than this conversion admits.";
    case Error::allocation_failed: return "The conversion ran out of memory.";
    case Error::codec_failed: return "The AAC codec failed internally.";
    }
    return "Unknown error.";
}
} // namespace arken::fmt::aac
