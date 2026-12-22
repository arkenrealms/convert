#include "support.hpp"

namespace {
using namespace test;
using avro::Error;
namespace registry = arken::file_conversion::v1::registry;

// Decodes one value of `schema` from `body` and returns its dump, or "!code: detail".
std::string One(std::string_view schema, const Buffer& body) {
    const auto r = avro::Decode(File(schema, 1, body));
    if (!r) {
        Check(Fails(r, r.error), "a failure carries content");
        return "!" + std::string(avro::ErrorCode(r.error));
    }
    Check(r.info.blocks == 1 && r.info.records == 1 && r.value.array.size() == 1, "one value expected");
    return Dump(r.value.array[0]);
}
void Expect(std::string_view schema, const Buffer& body, std::string_view expected) {
    const auto got = One(schema, body);
    Check(got == expected, std::string(schema) + ": got " + got + ", expected " + std::string(expected));
}
std::string TextOf(std::string_view schema, const Buffer& body) { // the exact text of a text or timestamp value
    const auto r = avro::Decode(File(schema, 1, body));
    Check(bool(r), std::string(schema) + " failed: " + std::string(avro::ErrorCode(r.error)));
    return r.value.array[0].text;
}

void Primitives() {
    Expect(R"("null")", {}, "n;");
    Expect(R"("boolean")", Raw({1}), "b1;");
    Expect(R"("boolean")", Raw({0}), "b0;");
    Expect(R"("boolean")", Raw({2}), "!invalid_value");
    for (const std::int64_t v : {std::int64_t(0), std::int64_t(-1), std::int64_t(63), std::int64_t(64), std::int64_t(-64), std::int64_t(-65),
             std::int64_t(INT32_MAX), std::int64_t(INT32_MIN)}) Expect(R"("int")", Long(v), "i" + std::to_string(v) + ";");
    Expect(R"("int")", Long(std::int64_t(INT32_MAX) + 1), "!invalid_value");
    Expect(R"("int")", Long(std::int64_t(INT32_MIN) - 1), "!invalid_value");
    Expect(R"("long")", Long(INT64_MAX), "i9223372036854775807;");
    Expect(R"("long")", Long(INT64_MIN), "i-9223372036854775808;");
    Expect(R"("long")", Raw({255, 255, 255, 255, 255, 255, 255, 255, 255, 2}), "!invalid_value");
    Expect(R"("long")", Raw({255, 255, 255, 255, 255, 255, 255, 255, 255, 129, 0}), "!invalid_value");
    Expect(R"("long")", Raw({128}), "!invalid_block");
    Expect(R"("float")", Raw({0, 0, 0xc0, 0x3f}), "r3ff8000000000000;");
    Expect(R"("float")", Raw({0, 0, 0xc0, 0x7f}), "rnan;");
    Expect(R"("double")", Raw({0, 0, 0, 0, 0, 0, 0xf0, 0xff}), "rfff0000000000000;");
    Expect(R"("double")", Raw({0, 0, 0}), "!invalid_block");
    Expect(R"("bytes")", Sized(Raw({0, 255})), "x00ff;");
    Expect(R"("string")", Text("h\xc3\xa9"), "s3:h\xc3\xa9");
    for (const char* bad : {"\xff", "\xc0\x80", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xe2\x82"}) Expect(R"("string")", Text(bad), "!invalid_utf8");
    Expect(R"("string")", Long(-1), "!invalid_value");
    Expect(R"("string")", Long(5) + Chars("abc"), "!invalid_block");
    Expect(R"("string")", Long(INT64_MAX), "!invalid_block");
    Expect(R"({"type":"string","avro.java.string":"String"})", Text("a"), "s1:a");
    Expect(R"({"type":{"type":"long"}})", Long(3), "i3;");
}
void Complex() {
    Expect(R"({"type":"enum","name":"E","symbols":["A","B"]})", Long(1), "s1:B");
    Expect(R"({"type":"enum","name":"E","symbols":["A","B"]})", Long(2), "!invalid_value");
    Expect(R"({"type":"enum","name":"E","symbols":["A","B"]})", Long(-1), "!invalid_value");
    Expect(R"({"type":"fixed","name":"F","size":3})", Raw({1, 2, 3}), "x010203;");
    Expect(R"({"type":"fixed","name":"F","size":0})", {}, "x;");
    Expect(R"({"type":"fixed","name":"F","size":2147483647})", Raw({1}), "!invalid_block");
    const std::string longs = R"({"type":"array","items":"long"})", map = R"({"type":"map","values":"int"})";
    Expect(longs, Long(0), "[]");
    Expect(longs, Long(2) + Long(1) + Long(2) + Long(1) + Long(3) + Long(0), "[i1;i2;i3;]");
    Expect(longs, Long(-2) + Long(2) + Long(1) + Long(2) + Long(0), "[i1;i2;]");
    Expect(longs, Long(-2) + Long(1) + Long(1) + Long(2) + Long(0), "!invalid_value"); // size too small
    Expect(longs, Long(-2) + Long(3) + Long(1) + Long(2) + Long(0), "!invalid_value"); // size too large
    Expect(longs, Long(-2) + Long(99) + Long(1) + Long(2) + Long(0), "!invalid_value");
    Expect(longs, Long(-2) + Long(-1) + Long(1) + Long(2) + Long(0), "!invalid_value");
    Expect(longs, Long(INT64_MIN) + Long(0) + Long(0), "!invalid_block");
    Expect(longs, Long(INT64_MAX) + Long(0), "!invalid_block");
    Expect(R"({"type":"array","items":"null"})", Long(INT64_MAX) + Long(0), "!item_limit");
    Expect(R"({"type":"array","items":"null"})", Long(3) + Long(0), "[n;n;n;]");
    Expect(map, Long(2) + Text("b") + Long(1) + Text("a") + Long(2) + Long(0), "{1:bi1;1:ai2;}");
    Expect(map, Long(1) + Text("b") + Long(1) + Long(-1) + Long(3) + Text("a") + Long(2) + Long(0), "{1:bi1;1:ai2;}");
    Expect(map, Long(1) + Text("b") + Long(1) + Long(1) + Text("b") + Long(2) + Long(0), "!duplicate_key");
    Expect(R"(["null","string"])", Long(0), "n;");
    Expect(R"(["null","string"])", Long(1) + Text("x"), "s1:x");
    Expect(R"(["null","string"])", Long(2), "!invalid_value");
    Expect(R"(["null","string"])", Long(-1), "!invalid_value");
    Expect("[]", Long(0), "!invalid_value");
    // Namespaces: explicit, inherited, dotted, reset, and the null namespace fallback.
    Expect(R"({"type":"record","name":"R","namespace":"a.b","fields":[{"name":"x","type":{"type":"fixed","name":"F","size":1}},)"
           R"({"name":"y","type":"F"},{"name":"z","type":"a.b.F"},{"name":"w","type":{"type":"enum","name":"c.E","symbols":["S"]}},)"
           R"({"name":"v","type":{"type":"c.E"}},{"name":"u","type":{"type":"record","name":"In","namespace":"","fields":[{"name":"q","type":"a.b.F"}]}},{"name":"t","type":"In"}]})",
        Raw({1, 2, 3, 0, 0, 4, 5}), "{1:xx01;1:yx02;1:zx03;1:ws1:S1:vs1:S1:u{1:qx04;}1:t{1:qx05;}}");
    // Recursive types.
    const std::string list = R"({"type":"record","name":"L","fields":[{"name":"v","type":"int"},{"name":"next","type":["null","L"]}]})";
    Expect(list, Long(1) + Long(1) + Long(2) + Long(0), "{1:vi1;4:next{1:vi2;4:nextn;}}");
    const auto chain = [&](int n) {
        Buffer body;
        for (int i = 0; i < n; ++i) body = body + Long(i) + Long(i + 1 < n ? 1 : 0);
        return One(list, body);
    };
    Check(chain(254)[0] == '{', "recursion below the depth limit rejected"); // list, 254 records and the last scalar
    Check(chain(255)[0] == '{' ? chain(256) == "!depth_limit" : chain(255) == "!depth_limit", "depth limit not applied");
    Expect(R"({"type":"record","name":"A","fields":[{"name":"a","type":"A"}]})", {}, "!depth_limit");
    // Two self references per level: depth first, so the depth bound stops it before any fan-out.
    Expect(R"({"type":"record","name":"A","fields":[{"name":"a","type":"A"},{"name":"b","type":"A"}]})", {}, "!depth_limit");
    // A wide acyclic schema that expands 2^24 empty records from no data at all.
    std::string bomb = R"({"type":"record","name":"A0","fields":[]})";
    for (int i = 1; i <= 24; ++i)
        bomb = R"({"type":"record","name":"A)" + std::to_string(i) + R"(","fields":[{"name":"x","type":)" + bomb + R"(},{"name":"y","type":"A)" + std::to_string(i - 1) + R"("}]})";
    Expect(bomb, {}, "!item_limit");
}
void LogicalTypes() {
    const auto logical = [](std::string_view base, std::string_view name) {
        return R"({"type":")" + std::string(base) + R"(","logicalType":")" + std::string(name) + R"("})";
    };
    const auto date = logical("int", "date");
    Check(TextOf(date, Long(0)) == "1970-01-01" && TextOf(date, Long(-1)) == "1969-12-31" && TextOf(date, Long(19'782)) == "2024-02-29"
        && TextOf(date, Long(-719'162)) == "0001-01-01" && TextOf(date, Long(2'932'896)) == "9999-12-31", "date text");
    Expect(date, Long(-719'163), "i-719163;");
    Expect(date, Long(2'932'897), "i2932897;");
    const auto millis = logical("int", "time-millis"), micros = logical("long", "time-micros");
    Check(TextOf(millis, Long(0)) == "00:00:00" && TextOf(millis, Long(86'399'999)) == "23:59:59.999" && TextOf(millis, Long(1'020)) == "00:00:01.020", "time-millis text");
    Check(TextOf(micros, Long(3'600'000'001)) == "01:00:00.000001", "time-micros text");
    Expect(millis, Long(86'400'000), "i86400000;");
    Expect(millis, Long(-1), "i-1;");
    Check(TextOf(logical("long", "timestamp-millis"), Long(1'700'000'000'123)) == "2023-11-14T22:13:20.123Z", "timestamp-millis text");
    Check(TextOf(logical("long", "timestamp-millis"), Long(-1)) == "1969-12-31T23:59:59.999Z", "negative timestamp text");
    Check(TextOf(logical("long", "timestamp-micros"), Long(1'700'000'000'000'000)) == "2023-11-14T22:13:20Z", "timestamp-micros text");
    Check(TextOf(logical("long", "timestamp-nanos"), Long(INT64_MIN)) == "1677-09-21T00:12:43.145224192Z", "timestamp-nanos text");
    Check(TextOf(logical("long", "local-timestamp-millis"), Long(86'400'000)) == "1970-01-02T00:00:00", "local-timestamp-millis text");
    Check(TextOf(logical("long", "local-timestamp-micros"), Long(10)) == "1970-01-01T00:00:00.000010", "local-timestamp-micros text");
    Check(TextOf(logical("long", "local-timestamp-nanos"), Long(1)) == "1970-01-01T00:00:00.000000001", "local-timestamp-nanos text");
    Expect(logical("long", "timestamp-millis"), Long(253'402'300'800'000), "i253402300800000;");
    Expect(logical("long", "timestamp-millis"), Long(253'402'300'799'999), "t9999-12-31T23:59:59.999Z;");
    Expect(logical("long", "timestamp-micros"), Long(INT64_MIN), "i-9223372036854775808;");
    Expect(logical("string", "uuid"), Text("not checked"), "s11:not checked");
    Expect(R"({"type":"fixed","name":"U","size":16,"logicalType":"uuid"})", Raw({0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 255}),
        "s36:00010203-0405-0607-0809-0a0b0c0d0eff");
    const std::string duration = R"({"type":"fixed","name":"D","size":12,"logicalType":"duration"})";
    Expect(duration, Raw({1, 0, 0, 0, 2, 0, 0, 0, 0xec, 0x0b, 0, 0}), "s12:P1M2DT3.052S");
    Expect(duration, Raw({0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}), "s4:PT0S");
    Expect(duration, Raw({255, 255, 255, 255, 0, 0, 0, 0, 0, 0, 0, 0}), "s12:P4294967295M");
    // Decimals.
    const std::string decimal = R"({"type":"bytes","logicalType":"decimal","precision":40,"scale":2})";
    const std::pair<Buffer, const char*> cases[] = {{Raw({0}), "0.00"}, {Raw({1}), "0.01"}, {Raw({0xff}), "-0.01"}, {Raw({0x80}), "-1.28"},
        {Raw({0, 0x80}), "1.28"}, {Raw({0xff, 0}), "-2.56"}, {Raw({0xff, 0xff, 0xff, 0xff, 0xff}), "-0.01"}, {Raw({0x30, 0x39}), "123.45"},
        {Raw({0x80, 0, 0, 0}), "-21474836.48"}, {Raw({0x80, 0, 0, 0, 0, 0, 0, 0}), "-92233720368547758.08"},
        {Raw({0, 0xde, 0x0b, 0x6b, 0x3a, 0x76, 0x40, 0, 0}), "160000000000000000.00"}, {Raw({0xff, 0, 0, 0, 0}), "-42949672.96"}};
    for (const auto& [bytes, text] : cases) Check(TextOf(decimal, Sized(bytes)) == text, std::string("decimal ") + text + " got " + TextOf(decimal, Sized(bytes)));
    Expect(decimal, Long(0), "!invalid_value");
    Expect(decimal, Sized(Buffer(avro::maximumDecimalBytes + 1, std::byte{1})), "!value_limit");
    Check(TextOf(decimal, Sized(Buffer(avro::maximumDecimalBytes, std::byte{0x7f}))).size() > 1000, "largest decimal rejected");
    Check(TextOf(decimal, Sized(Buffer(100'000, std::byte{0xff}))) == "-0.01", "sign-extended decimal rejected");
    Expect(R"({"type":"fixed","name":"D","size":2,"logicalType":"decimal","precision":4,"scale":4})", Raw({0xff, 0xfe}), "s7:-0.0002");
    Expect(R"({"type":"fixed","name":"D","size":2,"logicalType":"decimal","precision":4})", Raw({0, 42}), "s2:42");
    Check(avro::Decode(File(R"({"type":"bytes","logicalType":"decimal","precision":2})", 1, Sized(Raw({0x30, 0x39})))).info.decimalsOverPrecision == 1, "over-precision decimal not counted");
    const auto big = logical("bytes", "big-decimal");
    Expect(big, Sized(Sized(Raw({0x30, 0x39})) + Long(3)), "s6:12.345");
    Expect(big, Sized(Sized(Raw({0x30, 0x39})) + Long(-2)), "s7:1234500");
    Expect(big, Sized(Sized(Raw({0})) + Long(-2)), "s1:0");
    Expect(big, Sized(Sized(Raw({1})) + Long(5000)), "!value_limit");
    Expect(big, Sized(Sized(Raw({1})) + Long(1) + Raw({0})), "!invalid_value");
    // Unknown or invalid annotations fall back to the underlying type and are counted.
    for (const auto& [schema, body] : {std::pair{logical("string", "colour"), Text("a")}, std::pair{logical("long", "date"), Long(1)},
             std::pair{std::string(R"({"type":"bytes","logicalType":"decimal","precision":2,"scale":3})"), Text("a")},
             std::pair{std::string(R"({"type":"bytes","logicalType":"decimal"})"), Text("a")},
             std::pair{std::string(R"({"type":"fixed","name":"D","size":1,"logicalType":"decimal","precision":3})"), Raw({1})},
             std::pair{std::string(R"({"type":"fixed","name":"D","size":1,"logicalType":"duration"})"), Raw({1})}}) {
        const auto r = avro::Decode(File(schema, 1, body));
        Check(r && r.info.logicalTypesIgnored == 1 && r.value.array[0].kind != models::ValueKind::timestamp, "invalid logical type not ignored: " + schema);
    }
}
void Schemas() {
    const auto error = [](std::string_view schema) { return avro::Decode(Header(schema)).error; };
    for (const char* bad : {"", "{", "nope", "\"nope\"", "1", "null", "{}", R"({"type":1})", R"({"type":"record","fields":[]})", R"({"type":"record","name":"R"})",
             R"({"type":"record","name":"R","fields":[{"name":"a"}]})", R"({"type":"record","name":"R","fields":[{"type":"int"}]})",
             R"({"type":"record","name":"R","fields":[1]})", R"({"type":"record","name":"","fields":[]})", R"({"type":"record","name":"int","fields":[]})",
             R"({"type":"record","name":"R","fields":[{"name":"a","type":"int"},{"name":"a","type":"int"}]})",
             R"({"type":"record","name":"R","fields":[{"name":"a","type":{"type":"record","name":"R","fields":[]}}]})",
             R"({"type":"enum","name":"E"})", R"({"type":"enum","name":"E","symbols":[1]})", R"({"type":"fixed","name":"F"})",
             R"({"type":"fixed","name":"F","size":-1})", R"({"type":"fixed","name":"F","size":2147483648})", R"({"type":"array"})", R"({"type":"map"})",
             R"(["int",["null","int"]])", R"(["int")", R"("int" x)", R"("int)", R"("\x")", R"("\ud800")", R"("\udc00")", R"("\u12g4")", "\"\x01\"", "\"\xff\"", R"([1e])", R"([01])",
             R"({"type":"int",})", R"({"type" "int"})"})
        Check(error(bad) == Error::invalid_schema, std::string("schema accepted or misreported: ") + bad);
    Check(avro::Decode(Header(R"({"type":"record","name":"R","fields":[{"name":"a","type":"Missing"}]})")).detail == "undefined type 'Missing'", "detail");
    // Attributes that do not matter, escapes, non-standard literals and names.
    for (const char* good : {R"( {"type" : "record" , "name":"R","doc":"\u00e9\ud83d\ude00\n\"\\\/\b\f\r\t","aliases":["Q"],"x":[1,-2.5e+3,true,false,null,{}],"fields":[{"name":"a","type":"double","default":NaN,"order":"ignore"},{"name":"b","type":"double","default":-Infinity}]} )",
             R"({"type":"error","name":"R","fields":[]})", "\"int\"", "[]", R"({"type":"record","name":"R","fields":[{"name":"a","type":{"type":"fixed","name":"F","size":2}},{"name":"b","type":{"type":"fixed","name":"F","size":2}}]})"})
        Check(error(good) == Error::none, std::string("schema rejected: ") + good);
    Check(avro::Decode(Header(R"({"type":"record","name":"my-record","fields":[{"name":"a b","type":"int"},{"name":"1","type":"int"},{"name":"ok_1","type":"int"}]})")).info.nonstandardNames == 3, "nonstandard names");
    std::string deep = "\"int\"";
    for (int i = 0; i < 255; ++i) deep = R"({"type":"array","items":)" + deep + "}";
    Check(error(deep) == Error::none, "schema at the depth limit rejected");
    Check(error(R"({"type":"array","items":)" + deep + "}") == Error::depth_limit, "schema depth limit not applied");
    Check(error(std::string(100'000, '[')) == Error::depth_limit, "bracket run");
    // A repeated definition with another logical type or scale is a conflict, not a repetition.
    const auto repeated = [&](std::string_view scale) {
        const std::string fixed = R"({"type":"fixed","name":"D","size":2,"logicalType":"decimal","precision":4,"scale":)";
        return error(R"({"type":"record","name":"R","fields":[{"name":"a","type":)" + fixed + R"(2}},{"name":"b","type":)" + fixed + std::string(scale) + "}}]}");
    };
    Check(repeated("2") == Error::none && repeated("1") == Error::invalid_schema, "decimal redefinition");
    // Inherited namespaces multiply: full names are bounded before they are built.
    const auto named = [&](std::size_t space) {
        return error(R"({"type":"record","name":"R","namespace":")" + std::string(space, 'n') + R"(","fields":[{"name":"a","type":{"type":"fixed","name":"F","size":1}},{"name":"b","type":"F"}]})");
    };
    Check(named(avro::maximumNameBytes - 2) == Error::none && named(avro::maximumNameBytes - 1) == Error::schema_limit, "type name limit");
    Check(error(R"({"type":"fixed","size":1,"name":"a.)" + std::string(avro::maximumNameBytes, 'n') + "\"}") == Error::schema_limit, "dotted type name limit");
    avro::Limits limits;
    const std::string schema = R"({"type":"array","items":"int"})"; // three JSON values
    limits.maximumSchemaNodes = 3;
    Check(avro::Decode(Header(schema), limits).error == Error::none, "schema at the node limit rejected");
    limits.maximumSchemaNodes = 2;
    Check(avro::Decode(Header(schema), limits).error == Error::schema_limit, "schema node limit ignored");
    limits = {};
    limits.maximumSchemaBytes = schema.size();
    Check(avro::Decode(Header(schema), limits).error == Error::none, "schema at the size limit rejected");
    limits.maximumSchemaBytes = schema.size() - 1;
    Check(avro::Decode(Header(schema), limits).error == Error::schema_limit, "schema size limit ignored");
}

std::uint32_t Crc(const Buffer& bytes) {
    std::uint32_t c = 0xffffffffu;
    for (const auto b : bytes) {
        c ^= std::to_integer<std::uint32_t>(b);
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ ((c & 1u) ? 0xedb88320u : 0u);
    }
    return ~c;
}
Buffer Trailer(const Buffer& plain) {
    const auto c = Crc(plain);
    return Raw({c >> 24, (c >> 16) & 255, (c >> 8) & 255, c & 255});
}
const std::string strings = "\"string\"";
void Container() {
    Check(Fails(avro::Decode({}), Error::truncated), "empty input");
    Check(Fails(avro::Decode(Chars("PAR1....")), Error::wrong_magic), "wrong magic");
    Check(Fails(avro::Decode(Raw({'O', 'b', 'j', 0, 0})), Error::unsupported_version), "old container version");
    Check(Fails(avro::Decode(Raw({'O', 'b', 'j', 1, 0}) + Sync()), Error::missing_schema), "missing schema");
    const auto noCodec = Raw({'O', 'b', 'j', 1}) + Long(-2) + Long(static_cast<std::int64_t>((Text("avro.schema") + Text("\"int\"") + Text("user") + Text("x")).size()))
        + Text("avro.schema") + Text("\"int\"") + Text("user") + Text("x") + Long(0) + Sync();
    auto r = avro::Decode(noCodec + Block(1, Long(5)) + Block(0, {}) + Block(2, Long(6) + Long(7)));
    Check(r && Dump(r.value) == "[i5;i6;i7;]" && r.info.codec == "null" && r.info.metadataDropped == 1 && r.info.blocks == 3 && r.info.records == 3
        && r.info.schemaName == "int", "sized metadata, default codec, several blocks");
    for (std::size_t cut = 0; cut < noCodec.size(); ++cut)
        Check(Fails(avro::Decode(std::span(noCodec).first(cut)), Error::truncated), "prefix of sized metadata");
    r = avro::Decode(noCodec);
    Check(r && r.value.kind == models::ValueKind::array && r.value.array.empty() && r.info.blocks == 0, "file without blocks");
    const auto twice = Raw({'O', 'b', 'j', 1}) + Long(2) + Text("avro.schema") + Text("\"int\"") + Text("avro.schema") + Text("\"int\"") + Long(0) + Sync();
    Check(Fails(avro::Decode(twice), Error::invalid_metadata), "schema given twice");
    for (const char* codec : {"bzip2", "xz", "zstandard", "lz4"}) {
        r = avro::Decode(Header("\"int\"", codec));
        Check(Fails(r, Error::unsupported_codec) && r.detail == "codec '" + std::string(codec) + "'", "codec not named");
    }
    auto bad = File("\"int\"", 1, Long(5));
    bad.back() ^= std::byte{1};
    Check(Fails(avro::Decode(bad), Error::sync_mismatch), "sync mismatch");
    Check(Fails(avro::Decode(File("\"int\"", 2, Long(5))), Error::invalid_block), "count larger than data");
    Check(Fails(avro::Decode(File("\"int\"", 1, Long(5) + Long(5))), Error::invalid_block), "data larger than count");
    Check(Fails(avro::Decode(File("\"int\"", -1, Long(5))), Error::invalid_block), "negative count");
    Check(Fails(avro::Decode(Header("\"int\"") + Long(1) + Long(-1) + Sync()), Error::invalid_block), "negative size");
    Check(Fails(avro::Decode(Header("\"int\"") + Long(1) + Long(INT64_MAX) + Sync()), Error::truncated), "size beyond the file");
    Check(Fails(avro::Decode(File("\"null\"", INT64_MAX, {})), Error::item_limit), "null records without data");
    // Raw deflate: a stored block, then its damage.
    const auto deflate = Raw({1, 4, 0, 0xfb, 0xff}) + Text("abc");
    r = avro::Decode(Header(strings, "deflate") + Block(1, deflate));
    Check(r && Dump(r.value) == "[s3:abc]" && r.info.codec == "deflate", "stored deflate block");
    Check(avro::Decode(Header(strings, "deflate") + Block(1, deflate + Raw({0}))).error == Error::corrupt_data, "deflate trailing byte");
    Check(avro::Decode(Header(strings, "deflate") + Block(1, Buffer(deflate.begin(), deflate.end() - 1))).error == Error::corrupt_data, "short deflate");
    // The Adler-32 of "\x06abc" is 0x0266012d: three or four of its bytes may follow (see src/codec.cpp).
    Check(bool(avro::Decode(Header(strings, "deflate") + Block(1, deflate + Raw({0x02, 0x66, 0x01})))) && bool(avro::Decode(Header(strings, "deflate") + Block(1, deflate + Raw({0x02, 0x66, 0x01, 0x2d})))), "Adler trailer rejected");
    for (const auto& tail : {Raw({0x02, 0x66}), Raw({0x02, 0x66, 0x00}), Raw({0x02, 0x66, 0x01, 0x2c}), Raw({0x02, 0x66, 0x01, 0x2d, 0})})
        Check(avro::Decode(Header(strings, "deflate") + Block(1, deflate + tail)).error == Error::corrupt_data, "wrong Adler trailer accepted");
    Check(avro::Decode(Header(strings, "deflate") + Block(1, {})).error == Error::corrupt_data, "empty deflate");
    // Snappy: every element form (literal, long literal, copies with 1, 2 and 4 byte offsets).
    const auto snappy = [](const Buffer& elements, const Buffer& plain, std::uint64_t length) {
        Buffer size;
        for (; length >= 0x80; length >>= 7) size.push_back(static_cast<std::byte>((length & 0x7f) | 0x80));
        size.push_back(static_cast<std::byte>(length));
        return avro::Decode(Header(strings, "snappy") + Block(1, size + elements + Trailer(plain)));
    };
    const auto plain = Text("abcdabcdabcdabcdabcdabcd"); // 25 bytes
    const auto head = Raw({4u << 2}) + Buffer(plain.begin(), plain.begin() + 5);
    const std::pair<const char*, Buffer> forms[] = {{"copy1", head + Raw({(7u << 2) | 1, 4, (5u << 2) | 1, 4})}, {"copy2", head + Raw({(19u << 2) | 2, 4, 0})},
        {"copy4", head + Raw({(19u << 2) | 3, 4, 0, 0, 0})}, {"literal", Raw({24u << 2}) + plain}, {"long literal", Raw({61u << 2, 24, 0}) + plain}};
    for (const auto& [name, elements] : forms) {
        r = snappy(elements, plain, 25);
        Check(r && Dump(r.value) == "[s24:abcdabcdabcdabcdabcdabcd]" && r.info.codec == "snappy", std::string("snappy ") + name);
        Check(snappy(elements, plain, 24).error == Error::corrupt_data && snappy(elements, plain, 26).error == Error::corrupt_data, "snappy length");
        Check(snappy(elements, Text("other"), 25).error == Error::checksum_mismatch, "snappy checksum");
    }
    for (const auto& elements : {head + Raw({(19u << 2) | 2, 0, 0}), head + Raw({(19u << 2) | 2, 6, 0}), head + Raw({(19u << 2) | 2, 4}), Raw({24u << 2}) + Text("abc"), Raw({63u << 2, 255, 255, 255, 255})})
        Check(snappy(elements, plain, 25).error == Error::corrupt_data, "corrupt snappy accepted");
    Check(snappy(head, plain, 0xffffffff).error == Error::corrupt_data, "absurd snappy length");
    Check(avro::Decode(Header(strings, "snappy") + Block(1, Raw({0, 0, 0}))).error == Error::corrupt_data, "tiny snappy block");
}
void LimitBoundaries() {
    const auto file = File(R"({"type":"array","items":"int"})", 2, Long(2) + Long(1) + Long(2) + Long(0) + Long(0)); // four nodes
    const auto with = [&](auto change) { avro::Limits l; change(l); return avro::Decode(file, l).error; };
    Check(with([&](auto& l) { l.maximumSourceBytes = file.size(); }) == Error::none, "source limit boundary");
    Check(with([&](auto& l) { l.maximumSourceBytes = file.size() - 1; }) == Error::source_limit, "source limit");
    Check(with([](auto& l) { l.maximumItems = 4; }) == Error::none, "item limit boundary");
    Check(with([](auto& l) { l.maximumItems = 3; }) == Error::item_limit, "item limit");
    Check(with([](auto& l) { l.maximumModelBytes = 4 * sizeof(models::Value); }) == Error::none, "model limit boundary");
    Check(with([](auto& l) { l.maximumModelBytes = 4 * sizeof(models::Value) - 1; }) == Error::model_limit, "model limit");
    Check(with([](auto& l) { l.maximumBlockBytes = 5; }) == Error::none, "block limit boundary");
    Check(with([](auto& l) { l.maximumBlockBytes = 4; }) == Error::expansion_limit, "block limit");
    Check(with([](auto& l) { l.maximumMetadataEntries = 1; }) == Error::invalid_metadata, "metadata limit");
    // Declared sizes are checked before decompression output is allocated.
    avro::Limits limits;
    limits.maximumBlockBytes = 64;
    const auto big = Text(std::string(64, 'a'));
    Check(avro::Decode(Header(strings, "deflate") + Block(1, Raw({1, 66, 0, 0xbd, 0xff}) + big), limits).error == Error::expansion_limit, "deflate limit");
    limits.maximumBlockBytes = 66;
    Check(big.size() == 66 && bool(avro::Decode(Header(strings, "deflate") + Block(1, Raw({1, 66, 0, 0xbd, 0xff}) + big), limits)), "deflate limit boundary");
    limits.maximumBlockBytes = 64;
    Check(avro::Decode(Header(strings, "snappy") + Block(1, Raw({66, 60u << 2, 65}) + big + Trailer(big)), limits).error == Error::expansion_limit, "snappy limit");
    limits.maximumBlockBytes = 66;
    Check(bool(avro::Decode(Header(strings, "snappy") + Block(1, Raw({66, 60u << 2, 65}) + big + Trailer(big)), limits)), "snappy limit boundary");
}

std::string Cells(const tabular::Table& table) {
    std::string out;
    for (const auto& row : table.rows) {
        Check(row.size() == table.columns, "table is not rectangular");
        for (const auto& cell : row) out += "?tnbde"[static_cast<int>(cell.kind)] + cell.value + "|";
        out += "\n";
    }
    return out;
}
void Tables() {
    const std::string schema = R"({"type":"record","name":"T","fields":[{"name":"s","type":["string","null"]},{"name":"i","type":"long"},{"name":"f","type":"float"},{"name":"d","type":["null","double"]},)"
        R"({"name":"b","type":"boolean"},{"name":"x","type":"bytes"},{"name":"m","type":{"type":"bytes","logicalType":"decimal","precision":9,"scale":2}},{"name":"day","type":{"type":"int","logicalType":"date"}},)"
        R"({"name":"at","type":{"type":"long","logicalType":"timestamp-millis"}},{"name":"local","type":{"type":"long","logicalType":"local-timestamp-millis"}},{"name":"u","type":["null","int","string"]},{"name":"n","type":"null"},{"name":"e","type":{"type":"enum","name":"E","symbols":["Q"]}}]})";
    const auto body = Long(0) + Text("") + Long(-5) + Raw({0xcd, 0xcc, 0xcc, 0x3d}) + Long(1) + Raw({0, 0, 0, 0, 0, 0, 0xf0, 0x7f}) + Raw({1}) + Sized(Raw({1, 2, 3, 4})) + Sized(Raw({0x30, 0x39}))
        + Long(1) + Long(1) + Long(0) + Long(2) + Text("z") + Long(0)
        + Long(1) + Long(0) + Raw({0, 0, 0x80, 0x7f}) + Long(0) + Raw({0}) + Long(0) + Sized(Raw({0})) + Long(INT32_MAX) + Long(0) + Long(0) + Long(0) + Long(0);
    const auto file = File(schema, 2, body);
    const auto r = avro::DecodeTable(file);
    Check(bool(r), "table failed: " + std::string(avro::ErrorCode(r.error)) + " " + r.detail);
    const std::string expected = "ts|ti|tf|td|tb|tx|tm|tday|tat|tlocal|tu|tn|te|\n"
        "t|n-5|n0.1|tInfinity|btrue|tAQIDBA==|n123.45|d1970-01-02|t1970-01-01T00:00:00.001Z|d1970-01-01T00:00:00|tz|?|tQ|\n"
        "?|n0|tInfinity|?|bfalse|t|n0.00|n2147483647|t1970-01-01T00:00:00Z|d1970-01-01T00:00:00|?|?|tQ|\n";
    Check(Cells(r.table) == expected, "table cells: " + Cells(r.table));
    Check(r.info.columns == 13 && r.info.records == 2 && r.info.binaryCells == 2 && r.info.datesOutOfRange == 1 && r.info.unionBranchesDropped == 1, "table info");
    avro::Limits limits;
    limits.maximumItems = 39; // header and two rows of 13
    Check(bool(avro::DecodeTable(file, {}, limits)), "cell limit boundary");
    limits.maximumItems = 38;
    Check(Fails(avro::DecodeTable(file, {}, limits), Error::item_limit), "cell limit");
    limits = {};
    limits.maximumColumns = 12;
    Check(Fails(avro::DecodeTable(file, {}, limits), Error::column_limit), "column limit");
    // Nested schemas.
    const std::string nested = R"({"type":"record","name":"T","fields":[{"name":"a","type":"int"},{"name":"p","type":["null",{"type":"record","name":"P","fields":[{"name":"x","type":"int"},{"name":"y","type":["null","string"]}]}]},{"name":"q","type":"P"}]})";
    const auto nestedFile = File(nested, 2, Long(1) + Long(0) + Long(9) + Long(0) + Long(2) + Long(1) + Long(3) + Long(1) + Text("k") + Long(4) + Long(0));
    auto t = avro::DecodeTable(nestedFile);
    Check(Fails(t, Error::nested_schema) && t.detail.find("'p'") != std::string::npos, "nested record accepted without flatten");
    t = avro::DecodeTable(nestedFile, {true});
    Check(t && Cells(t.table) == "ta|tp.x|tp.y|tq.x|tq.y|\nn1|?|?|n9|?|\nn2|n3|tk|n4|?|\n" && t.info.flattenedFields == 2, "flattened table: " + Cells(t.table));
    // Flattened records without fields give no cells and need no data, yet cost work in every row.
    const auto hollow = File(R"({"type":"record","name":"T","fields":[{"name":"n","type":"null"},{"name":"a","type":{"type":"record","name":"E","fields":[]}},{"name":"b","type":"E"}]})", 5, {});
    limits = {};
    limits.maximumItems = 16; // header cell, then five rows of one cell and two empty records
    t = avro::DecodeTable(hollow, {true}, limits);
    Check(t && t.table.rows.size() == 6 && t.table.columns == 1, "empty records in a table");
    limits.maximumItems = 15;
    Check(Fails(avro::DecodeTable(hollow, {true}, limits), Error::item_limit), "empty records escape the item limit");
    const auto refuse = [](const std::string& fields, Error error, std::string_view field, bool flatten = true) {
        const auto x = avro::DecodeTable(Header(R"({"type":"record","name":"T","fields":[)" + fields + "]}"), {flatten});
        Check(Fails(x, error) && x.detail.find(field) != std::string::npos, "table refusal of " + fields + ": " + std::string(avro::ErrorCode(x.error)) + " " + x.detail);
    };
    refuse(R"({"name":"l","type":{"type":"array","items":"int"}})", Error::nested_schema, "'l' holds an array");
    refuse(R"({"name":"l","type":["null",{"type":"map","values":"int"}]})", Error::nested_schema, "'l' holds a map");
    refuse(R"({"name":"r","type":{"type":"record","name":"A","fields":[{"name":"l","type":{"type":"array","items":"int"}}]}})", Error::nested_schema, "'r.l' holds an array");
    refuse(R"({"name":"r","type":{"type":"record","name":"A","fields":[{"name":"s","type":{"type":"record","name":"B","fields":[]}}]}})", Error::nested_schema, "'r.s' holds a record");
    refuse(R"({"name":"r","type":["int",{"type":"record","name":"A","fields":[]}]})", Error::nested_schema, "'r' holds a record in a union");
    refuse(R"({"name":"r","type":["null","T"]})", Error::nested_schema, "'r.r'");
    refuse("", Error::nested_schema, "no columns");
    refuse(R"({"name":"a.b","type":"int"},{"name":"a","type":{"type":"record","name":"A","fields":[{"name":"b","type":"int"}]}})", Error::duplicate_column, "a.b");
    Check(Fails(avro::DecodeTable(Header("\"int\"")), Error::not_records), "scalar root as a table");
    Check(avro::DecodeTable(Header(schema)).table.rows.size() == 1, "table without records keeps its header");
}

// Schema and data that touch every reader path, in two blocks.
Buffer Everything(std::string_view codec, std::vector<std::size_t>& boundaries) {
    const std::string schema = R"({"type":"record","name":"All","namespace":"t","fields":[{"name":"i","type":"int"},{"name":"s","type":["null","string"]},{"name":"a","type":{"type":"array","items":{"type":"record","name":"In","fields":[{"name":"d","type":"double"},{"name":"next","type":["null","All"]}]}}},)"
        R"({"name":"m","type":{"type":"map","values":["long","boolean"]}},{"name":"dec","type":{"type":"fixed","name":"D","size":5,"logicalType":"decimal","precision":10,"scale":3}},{"name":"at","type":{"type":"long","logicalType":"timestamp-micros"}},{"name":"e","type":{"type":"enum","name":"E","symbols":["A","B"]}}]})";
    const auto tail = Raw({0xff, 0x01, 0x02, 0x03, 0x04}) + Long(1'700'000'000'123'456) + Long(1);
    const auto leaf = Long(7) + Long(0) + Long(0) + Long(0) + tail;
    const auto record = Long(-9) + Long(1) + Text("text") + Long(1) + Raw({1, 2, 3, 4, 5, 6, 7, 0x40}) + Long(1) + leaf + Long(0)
        + Long(-2) + Long(8) + Text("k") + Long(0) + Long(5) + Text("l") + Long(1) + Raw({1}) + Long(0) + tail;
    const auto pack = [&](const Buffer& plain) {
        const auto n = static_cast<unsigned>(plain.size());
        if (codec == "deflate") return Raw({1, n & 255, n >> 8, ~n & 255, (~n >> 8) & 255}) + plain;
        if (codec == "snappy") return Raw({(n & 127) | 128, n >> 7, 61u << 2, (n - 1) & 255, (n - 1) >> 8}) + plain + Trailer(plain);
        return plain;
    };
    auto file = Header(schema, codec);
    boundaries.push_back(file.size());
    file = file + Block(2, pack(record + leaf));
    boundaries.push_back(file.size());
    return file + Block(1, pack(record));
}
void Sweeps() {
    for (const char* codec : {"null", "deflate", "snappy"}) {
        std::vector<std::size_t> boundaries;
        const auto file = Everything(codec, boundaries);
        const auto whole = avro::Decode(file);
        Check(whole && whole.info.records == 3 && whole.info.schemaName == "t.All", std::string("sweep source: ") + std::string(avro::ErrorCode(whole.error)));
        Check(Dump(avro::Decode(file).value) == Dump(whole.value), "decoding is not deterministic");
        for (std::size_t cut = 0; cut < file.size(); ++cut) {
            const Buffer part(file.begin(), file.begin() + static_cast<std::ptrdiff_t>(cut)); // exact allocation, for AddressSanitizer
            const auto r = avro::Decode(part);
            // The format has no end marker: a file cut exactly between blocks is a valid shorter file.
            const bool boundary = std::find(boundaries.begin(), boundaries.end(), cut) != boundaries.end();
            Check(boundary ? r && r.info.records < 3 : Fails(r, Error::truncated), "prefix of " + std::to_string(cut) + " bytes: " + std::string(avro::ErrorCode(r.error)));
        }
        std::uint32_t seed = 20'240'229;
        const auto next = [&] { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
        std::size_t accepted = 0;
        avro::Limits limits;
        limits.maximumItems = 20'000;
        limits.maximumModelBytes = 8 * 1024 * 1024;
        for (int round = 0; round < 20'000; ++round) {
            auto bad = file;
            for (unsigned n = 1 + next() % 3; n; --n) {
                const auto at = next() % bad.size();
                switch (next() % 4) {
                    case 0: bad[at] ^= static_cast<std::byte>(1u << (next() % 8)); break;
                    case 1: bad[at] = static_cast<std::byte>(next()); break;
                    case 2: bad.erase(bad.begin() + static_cast<std::ptrdiff_t>(at)); break;
                    default: bad.insert(bad.begin() + static_cast<std::ptrdiff_t>(at), static_cast<std::byte>(next())); break;
                }
            }
            const auto r = avro::Decode(bad, limits);
            if (r) { ++accepted; (void)Dump(r.value); }
            else Check(Fails(r, r.error) && avro::ErrorCode(r.error) != "unknown" && !avro::ErrorMessage(r.error).empty(), "untyped failure");
            const auto t = avro::DecodeTable(bad, {true}, limits);
            Check(bool(t) || Fails(t, t.error), "untyped table failure");
        }
        Check(accepted < 20'000, "every mutation accepted");
    }
}
void Registry() {
    registry::Registry formats;
    arken_fmt_avro_register(formats);
    Check(formats.format("avro") && formats.formatForFileName("Events.AVRO") == formats.format("avro"), "format lookup");
    // Stand-in encoders for both models, so that every sample runs the whole registry route.
    for (const char* id : {"dump", "cells"}) {
        registry::FormatInfo info;
        info.id = info.name = id; info.family = "data"; info.extensions = {id}; info.mediaType = "text/plain";
        formats.addFormat(info);
        registry::Encoder encoder;
        encoder.format = id;
        const bool data = std::string_view(id) == "dump";
        encoder.model = std::string(data ? registry::kind::data : registry::kind::table);
        encoder.run = [data](const registry::Model& model, const registry::Options&, const registry::Limits&) {
            registry::Encoded out;
            out.bytes = Chars(data ? Dump(registry::ModelAs<models::Value>(model)) : Cells(registry::ModelAs<tabular::Table>(model)));
            return out;
        };
        formats.addEncoder(encoder);
    }
    const auto text = [](const registry::Registry::Conversion& c) {
        std::string s;
        for (const auto b : c.bytes) s.push_back(static_cast<char>(b));
        return s;
    };
    const auto& flat = formats.samples().at(0).bytes;
    const auto& nested = formats.samples().at(1).bytes;
    for (const auto& sample : formats.samples()) Check(formats.format("avro")->sniff(sample.bytes), "sniff");
    auto c = formats.convert("avro", "dump", flat);
    Check(c && c.route == "decode:data:encode" && text(c) == "[{4:names3:Ada3:agei36;6:joinedt1970-01-01;6:activeb1;}{4:names5:Grace3:agen;6:joinedt2024-01-01;6:activeb0;}]", "flat sample as data: " + text(c));
    Check(c.report == registry::Report{{"schema_name", "org.example.Person"}, {"codec", "null"}, {"blocks", "1"}, {"records", "2"}}, "report");
    c = formats.convert("avro", "cells", flat);
    Check(c && text(c) == "tname|tage|tjoined|tactive|\ntAda|n36|d1970-01-01|btrue|\ntGrace|?|d2024-01-01|bfalse|\n", "flat sample as a table");
    c = formats.convert("avro", "dump", nested);
    Check(c && text(c) == "[{2:idi7;4:city{4:names4:Oslo4:sizes5:LARGE}}]", "nested sample as data");
    c = formats.convert("avro", "cells", nested);
    Check(!c && c.failure->code == "nested_schema" && c.failure->message == "The Avro schema does not fit a table: field 'city' is a record (option flatten expands one level).", "nested sample as a table");
    registry::Options options;
    options.set("flatten", "true");
    c = formats.convert("avro", "cells", nested, options);
    Check(c && text(c) == "tid|tcity.name|tcity.size|\nn7|tOslo|tLARGE|\n", "flattened sample");
    options.set("flatten", "yes");
    Check(formats.convert("avro", "cells", nested, options).failure->code == "invalid_options", "bad option value");
    options = {};
    options.set("other", "1");
    Check(formats.convert("avro", "cells", nested, options).failure->code == "invalid_options", "unknown option");
    registry::Limits limits;
    limits.maximumItems = 9;
    Check(formats.convert("avro", "dump", flat, {}, limits).failure->code == "item_limit", "registry item limit");
    limits = {};
    limits.maximumModelBytes = 100;
    Check(formats.convert("avro", "dump", flat, {}, limits).failure->code == "model_limit", "registry model limit");
}
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("%s\n", std::string(avro::revision).c_str()); return 0; }
    try { Primitives(); Complex(); LogicalTypes(); Schemas(); Container(); LimitBoundaries(); Tables(); Sweeps(); Registry(); }
    catch (const std::exception& error) { std::fprintf(stderr, "FAILED: %s\n", error.what()); return 1; }
    std::printf("Avro format checks passed: %u\n", checks);
    return 0;
}
