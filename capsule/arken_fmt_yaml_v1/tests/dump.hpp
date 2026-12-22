#pragma once
#include "arken_fmt_yaml_v1/yaml.hpp"
#include "arken_file_conversion_v1/number_text.hpp"
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

// Test-only typed JSON view of a value tree, used by the oracle script (tests/oracle.py):
// real, bytes and timestamp values are {"$real": ...}, {"$bytes": hex}, {"$timestamp": ...}.
namespace yaml_test {
namespace yaml = arken::fmt::yaml;
using Kind = arken::file_conversion::v1::models::ValueKind;
inline void DumpText(const std::string& text, std::string& out) {
    out += '"';
    for (const char c : text) {
        const auto u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') { out += '\\'; out += c; }
        else if (u < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", static_cast<unsigned>(u)); out += b; }
        else out += c;
    }
    out += '"';
}
inline void Dump(const yaml::Value& v, std::string& out) {
    switch (v.kind) {
        case Kind::null: out += "null"; break;
        case Kind::boolean: out += v.boolean ? "true" : "false"; break;
        case Kind::integer: out += std::to_string(v.integer); break;
        case Kind::unsignedInteger: out += std::to_string(v.unsignedInteger); break;
        case Kind::real: {
            char b[64];
            const auto r = arken::number_text::ToChars(b, b + sizeof b, v.real);
            out += "{\"$real\":\"" + std::string(b, r.ptr) + "\"}";
            break;
        }
        case Kind::text: DumpText(v.text, out); break;
        case Kind::timestamp: out += "{\"$timestamp\":"; DumpText(v.text, out); out += '}'; break;
        case Kind::bytes:
            out += "{\"$bytes\":\"";
            for (const auto b : v.bytes) { char h[4]; std::snprintf(h, sizeof h, "%02x", std::to_integer<unsigned>(b)); out += h; }
            out += "\"}";
            break;
        case Kind::array: {
            out += '[';
            bool first = true;
            for (const auto& item : v.array) { if (!first) out += ','; first = false; Dump(item, out); }
            out += ']';
            break;
        }
        case Kind::object: {
            out += '{';
            bool first = true;
            for (const auto& m : v.object) { if (!first) out += ','; first = false; DumpText(m.name, out); out += ':'; Dump(m.value, out); }
            out += '}';
            break;
        }
    }
}
inline std::string Dump(const yaml::Value& v) { std::string out; Dump(v, out); return out; }

// --tool MODE FLAGS: reads file names from stdin, one per line, and prints one result line for
// each. MODE json prints the typed JSON of all documents; MODE yaml writes the re-encoded
// stream next to the source as <file>.out and prints ok. FLAGS: any of b (YAML 1.1 booleans),
// t (timestamps), 4 (indent 4).
inline int Tool(int argc, char** argv) {
    const std::string mode = argc > 2 ? argv[2] : "", flags = argc > 3 ? argv[3] : "";
    yaml::DecodeOptions options;
    options.allDocuments = true;
    options.yaml11Booleans = flags.find('b') != std::string::npos;
    options.timestamps = flags.find('t') != std::string::npos;
    yaml::EncodeOptions encode;
    encode.stream = true;
    if (flags.find('4') != std::string::npos) encode.indent = 4;
    char name[4096];
    while (std::fgets(name, sizeof name, stdin)) {
        name[std::strcspn(name, "\n")] = 0;
        std::ifstream in(name, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), {});
        const auto decoded = yaml::Decode(std::as_bytes(std::span(text)), options);
        if (!decoded) {
            std::printf("!%s line %llu %s\n", std::string(yaml::ErrorCode(decoded.error)).c_str(),
                static_cast<unsigned long long>(decoded.line), std::string(decoded.detail).c_str());
            continue;
        }
        if (mode == "json") { std::printf("%s\n", Dump(decoded.value).c_str()); continue; }
        const auto encoded = yaml::Encode(decoded.value, encode);
        if (!encoded) { std::printf("!%s\n", std::string(yaml::ErrorCode(encoded.error)).c_str()); continue; }
        std::ofstream(std::string(name) + ".out", std::ios::binary).write(reinterpret_cast<const char*>(encoded.bytes.data()),
            static_cast<std::streamsize>(encoded.bytes.size()));
        std::printf("ok\n");
    }
    return 0;
}
}
