#include "arken_fmt_binser_v1/binser.hpp"

namespace {
namespace registry = arken::file_conversion::v1::registry;
namespace binser = arken::fmt::binser;
using arken::file_conversion::v1::models::Value;
using Spec = registry::OptionSpec;

binser::Limits Bounded(const registry::Limits& limits) {
    binser::Limits bounded;
    bounded.maximumSourceBytes = limits.maximumSourceBytes;
    bounded.maximumOutputBytes = limits.maximumOutputBytes;
    bounded.maximumModelBytes = limits.maximumModelBytes;
    bounded.maximumItems = limits.maximumItems;
    return bounded;
}
// Only the options a step declares can arrive for that step alone, but one call may carry options
// of both steps, so each parser reads the names it knows and the registry rejects the rest.
bool ReadOptionsFrom(const registry::Options& options, binser::Sequence sequence, binser::ReadOptions& out) {
    std::string order = sequence == binser::Sequence::automatic ? "auto" : "reject";
    std::string duplicates = "reject", keys = "stringify", text = "reject", tags = "keep", bignums = "text", decimals = "text";
    if (!options.choice("sequence", {"reject", "auto", "array"}, order) || !options.choice("duplicate_keys", {"reject", "first", "last"}, duplicates)
        || !options.choice("non_text_keys", {"stringify", "reject"}, keys) || !options.choice("invalid_text", {"reject", "bytes"}, text)
        || !options.choice("unknown_tags", {"keep", "drop", "reject"}, tags) || !options.choice("bignums", {"text", "tag"}, bignums)
        || !options.choice("decimal128", {"text", "object"}, decimals)) return false;
    out.sequence = order == "reject" ? binser::Sequence::reject : order == "auto" ? binser::Sequence::automatic : binser::Sequence::array;
    out.duplicates = duplicates == "reject" ? binser::Duplicates::reject : duplicates == "first" ? binser::Duplicates::first : binser::Duplicates::last;
    out.rejectNonTextKeys = keys == "reject";
    out.invalidTextAsBytes = text == "bytes";
    out.tags = tags == "keep" ? binser::Tags::keep : tags == "drop" ? binser::Tags::drop : binser::Tags::reject;
    out.bignumsAsTags = bignums == "tag";
    out.decimalsAsObjects = decimals == "object";
    return true;
}
bool WriteOptionsFrom(const registry::Options& options, binser::WriteOptions& out) {
    std::string floats = "double", timestamps = "text", order = "deterministic", top = "reject", integers = "smallest", large = "reject";
    if (!options.boolean("extended_types", out.extendedTypes) || !options.choice("floats", {"double", "smallest"}, floats)
        || !options.choice("timestamps", {"text", "epoch"}, timestamps) || !options.choice("key_order", {"deterministic", "source"}, order)
        || !options.choice("top_level", {"reject", "wrap", "sequence"}, top) || !options.choice("integers", {"smallest", "int64"}, integers)
        || !options.choice("large_integers", {"reject", "decimal128"}, large)) return false;
    out.smallestFloats = floats == "smallest";
    out.epochTimestamps = timestamps == "epoch";
    out.sourceKeyOrder = order == "source";
    out.root = top == "reject" ? binser::Root::reject : top == "wrap" ? binser::Root::wrap : binser::Root::sequence;
    out.int64Only = integers == "int64";
    out.unsignedAsDecimal = large == "decimal128";
    return true;
}
// Counters that mean lost content also set the flag the callers look at.
void MarkLoss(registry::Report& report) {
    for (const auto& [entry, count] : report) {
        (void)count;
        if (entry == "timestamps_rounded" || entry == "timestamps_as_text" || entry == "duplicate_keys_dropped" || entry == "tags_dropped") {
            report.push_back({"lossy_output", "true"});
            return;
        }
    }
}
constexpr const char* badOption = "An option has a value that this format does not accept.";

using ReadFunction = binser::ReadResult (*)(binser::Bytes, const binser::ReadOptions&, const binser::Limits&);
using WriteFunction = binser::WriteResult (*)(const Value&, const binser::WriteOptions&, const binser::Limits&);

void Add(registry::Registry& target, const char* id, const char* name, std::vector<std::string> extensions, const char* mediaType,
         bool (*sniff)(binser::Bytes), ReadFunction read, binser::Sequence sequence, std::vector<Spec> readOptions, const char* readNotes,
         WriteFunction write, std::vector<Spec> writeOptions, const char* writeNotes) {
    registry::FormatInfo info;
    info.id = id; info.name = name; info.family = "data";
    info.extensions = std::move(extensions); info.mediaType = mediaType; info.sniff = sniff;
    target.addFormat(std::move(info));

    registry::Decoder decoder;
    decoder.format = id; decoder.model = std::string(registry::kind::data);
    decoder.options = {
        {"sequence", "choice:reject|auto|array", sequence == binser::Sequence::automatic ? "auto" : "reject",
            "Several top-level values in one file: reject, auto (an array only when there is more than one) or array."},
        {"duplicate_keys", "choice:reject|first|last", "reject", "A repeated name in one map: reject the file, or keep the first or last value."}};
    decoder.options.insert(decoder.options.end(), readOptions.begin(), readOptions.end());
    decoder.notes = readNotes;
    decoder.run = [read, sequence](registry::Bytes source, const registry::Options& options, const registry::Limits& limits) {
        binser::ReadOptions chosen;
        if (!ReadOptionsFrom(options, sequence, chosen)) return registry::DecodeFailure("invalid_options", badOption);
        auto decoded = read(source, chosen, Bounded(limits));
        if (!decoded) return registry::DecodeFailure(decoded.failure->code, decoded.failure->message);
        registry::Decoded result;
        result.report = std::move(decoded.report);
        MarkLoss(result.report);
        result.model = registry::MakeModel(registry::kind::data, std::move(decoded.value));
        return result;
    };
    target.addDecoder(std::move(decoder));

    registry::Encoder encoder;
    encoder.format = id; encoder.model = std::string(registry::kind::data);
    encoder.options = {{"extended_types", "boolean", "true", "Turn carrier objects such as {$ext, data}, {$tag, value} or {$oid} back into the format's own types."}};
    encoder.options.insert(encoder.options.end(), writeOptions.begin(), writeOptions.end());
    encoder.notes = writeNotes;
    encoder.run = [write](const registry::Model& model, const registry::Options& options, const registry::Limits& limits) {
        binser::WriteOptions chosen;
        if (!WriteOptionsFrom(options, chosen)) return registry::EncodeFailure("invalid_options", badOption);
        auto written = write(registry::ModelAs<Value>(model), chosen, Bounded(limits));
        if (!written) return registry::EncodeFailure(written.failure->code, written.failure->message);
        registry::Encoded result;
        result.bytes = std::move(written.bytes);
        result.report = std::move(written.report);
        MarkLoss(result.report);
        return result;
    };
    target.addEncoder(std::move(encoder));
}
template <std::size_t N> void AddSample(registry::Registry& target, const char* format, const char* name, const char (&text)[N]) {
    registry::Sample sample;
    sample.format = format; sample.name = name;
    for (std::size_t i = 0; i + 1 < N; ++i) sample.bytes.push_back(static_cast<std::byte>(static_cast<unsigned char>(text[i])));
    target.addSample(std::move(sample));
}
}

void arken_fmt_binser_register(registry::Registry& target) {
    const Spec keys{"non_text_keys", "choice:stringify|reject", "stringify", "Map keys that are not text: turn them into text (counted) or reject the file."};
    Add(target, "msgpack", "MessagePack", {"msgpack", "mpk"}, "application/msgpack", binser::SniffMsgpack,
        binser::ReadMsgpack, binser::Sequence::reject,
        {keys, {"invalid_text", "choice:reject|bytes", "reject", "Strings that are not UTF-8 (binary data from pre-2013 writers): reject the file or read them as bytes."}},
        "Every MessagePack type. The timestamp extension becomes a timestamp, other extensions {$ext: type, data: bytes}. Up to 256 nested levels.",
        binser::WriteMsgpack,
        {{"floats", "choice:double|smallest", "double", "Write float 64 always, or float 32 when that keeps the exact value."}},
        "Shortest integer and length forms, str and bin kept apart, timestamps as extension -1. Local date-times, dates and times become text.");
    Add(target, "cbor", "CBOR", {"cbor"}, "application/cbor", binser::SniffCbor, binser::ReadCbor, binser::Sequence::reject,
        {keys, {"unknown_tags", "choice:keep|drop|reject", "keep", "Tags without a counterpart: keep as {$tag, value}, drop the tag and keep its content, or reject the file."},
            {"bignums", "choice:text|tag", "text", "Integers beyond 64 bits: decimal text, or {$tag, value: bytes} that CBOR output restores."}},
        "RFC 8949 with definite and indefinite lengths. Tags 0, 1, 100 and 1004 become timestamps and dates, 2 and 3 integers; 21-23 and 55799 are "
        "dropped and counted; undefined becomes null; other simple values become {$simple: number}. Up to 256 nested levels.",
        binser::WriteCbor,
        {{"timestamps", "choice:text|epoch", "text", "Timestamps as RFC 3339 text (tag 0) or seconds since 1970 (tag 1)."},
            {"key_order", "choice:deterministic|source", "deterministic", "Map keys in RFC 8949 deterministic order, or in source order."}},
        "Core deterministic encoding: shortest integers, lengths and floats, definite lengths, sorted keys. NaN payloads are not kept.");
    Add(target, "bson", "BSON", {"bson"}, "application/bson", binser::SniffBson, binser::ReadBson, binser::Sequence::automatic,
        {{"decimal128", "choice:text|object", "text", "Decimal128 values as text, or as {$numberDecimal: text} that BSON output restores."}},
        "Every BSON type, including deprecated ones, and mongodump files of several documents (read as an array). Datetimes become timestamps; types without a "
        "counterpart become Extended JSON style objects such as {$oid: hex}. Up to 256 nested levels.",
        binser::WriteBson,
        {{"top_level", "choice:reject|wrap|sequence", "reject", "A top level that is not an object: reject, wrap as {value: ...}, or write an array of objects as consecutive documents."},
            {"integers", "choice:smallest|int64", "smallest", "Integers as int32 when they fit, or always int64."},
            {"large_integers", "choice:reject|decimal128", "reject", "Integers above the int64 range: reject or store as decimal128."}},
        "The top level must be an object unless top_level says otherwise. Timestamps become datetimes with millisecond precision; local date-times, "
        "dates and times become text. Extended JSON v2 type objects become the BSON types they name.");

    // {"id": 1, "name": "widget", "at": 2018-01-02T03:04:05Z, "raw": bin 00 ff, "list": [1.5, -7, nil, true]}
    AddSample(target, "msgpack", "object", "\x85\xa2id\x01\xa4name\xa6widget\xa2""at\xd6\xff\x5a\x4a\xf6\xa5\xa3raw\xc4\x02\x00\xff\xa4list\x94\xcb\x3f\xf8\x00\x00\x00\x00\x00\x00\xf9\xc0\xc3");
    // {1: ext 5 (4 bytes), "big": 2^63-1}
    AddSample(target, "msgpack", "extension-integer-key", "\x82\x01\xd6\x05\x01\x02\x03\x04\xa3""big\xcf\x7f\xff\xff\xff\xff\xff\xff\xff");
    // 55799({"a": 1, "b": [_ 1.5, 0("2013-03-21T20:04:00Z")], "c": 1(1363896240.5), "d": (_ "strea", "ming"), "e": 32("http://a")})
    AddSample(target, "cbor", "object", "\xd9\xd9\xf7\xa5\x61""a\x01\x61""b\x9f\xf9\x3e\x00\xc0\x74""2013-03-21T20:04:00Z\xff\x61""c\xc1\xfb\x41\xd4\x52\xd9\xec\x20\x00\x00"
        "\x61""d\x7f\x65strea\x64ming\xff\x61""e\xd8\x20\x68http://a");
    // {"n": 2^64 (bignum), "s": simple(16), "b": h'0102', "u": undefined, -1: false}
    AddSample(target, "cbor", "bignum-simple", "\xa5\x61n\xc2\x49\x01\x00\x00\x00\x00\x00\x00\x00\x00\x61s\xf0\x61""b\x42\x01\x02\x61u\xf7\x20\xf4");
    // {_id: ObjectId, n: int32 5, at: datetime 2012-12-24T12:15:30.501Z, tags: ["a", true]}
    AddSample(target, "bson", "document", "\x41\x00\x00\x00\x07_id\x00\x56\xe1\xfc\x72\xe0\xc9\x17\xe9\xc4\x71\x41\x61\x10n\x00\x05\x00\x00\x00\x09""at\x00\xc5\xd8\xd6\xcc\x3b\x01\x00\x00"
        "\x04tags\x00\x12\x00\x00\x00\x02""0\x00\x02\x00\x00\x00""a\x00\x08""1\x00\x01\x00\x00");
    // {d: decimal128 0.1, r: /ab/i, b: binary subtype 4, m: minKey}
    AddSample(target, "bson", "special-types", "\x2f\x00\x00\x00\x13""d\x00\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x3e\x30\x0br\x00""ab\x00i\x00\x05""b\x00\x04\x00\x00\x00\x04\x01\x02\x03\x04\xffm\x00\x00");
}
