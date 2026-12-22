#include "detail.hpp"
#include <algorithm>
#include <array>

namespace arken::fmt::eml::detail {
namespace {
using View_ = std::string_view;
struct Line { View_ text; std::size_t next = 0; bool ended = false; }; // text without its line end
Line NextLine(View_ s, std::size_t at) noexcept {
    Line line;
    const auto end = s.find('\n', at);
    if (end == View_::npos) { line.text = s.substr(at); line.next = s.size(); return line; }
    line.text = s.substr(at, end - at);
    if (!line.text.empty() && line.text.back() == '\r') line.text.remove_suffix(1);
    line.next = end + 1;
    line.ended = true;
    return line;
}
// Position of the colon of a header field line, npos when the line is not one.
std::size_t FieldColon(View_ line) noexcept {
    std::size_t at = 0;
    while (at < line.size() && line[at] > ' ' && line[at] < 0x7f && line[at] != ':') ++at;
    if (at == 0) return View_::npos;
    const auto colon = std::min(line.find_first_not_of(" \t", at), line.size());
    return colon < line.size() && line[colon] == ':' ? colon : View_::npos;
}
View_ FieldName(View_ line, std::size_t colon) noexcept { return Trim(line.substr(0, colon)); }
constexpr std::array<View_, 34> known = {"from", "to", "cc", "bcc", "subject", "date", "sender", "reply-to", "message-id", "in-reply-to",
    "references", "received", "return-path", "delivered-to", "mime-version", "content-type", "content-transfer-encoding",
    "content-disposition", "content-language", "x-mailer", "user-agent", "dkim-signature", "list-id", "list-unsubscribe",
    "authentication-results", "resent-from", "resent-to", "resent-date", "envelope-to", "x-originating-ip", "arc-seal",
    "newsgroups", "x-received", "importance"};

// Removes "(comments)", which may nest, outside quoted strings.
std::string WithoutComments(View_ s) {
    std::string out;
    std::size_t depth = 0;
    bool quoted = false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '\\' && (quoted || depth) && i + 1 < s.size()) {
            if (!depth) { out.push_back(c); out.push_back(s[i + 1]); }
            ++i;
            continue;
        }
        if (c == '"' && !depth) quoted = !quoted;
        if (!quoted && c == '(') { ++depth; continue; }
        if (!quoted && depth && c == ')') { --depth; continue; }
        if (!depth) out.push_back(c);
    }
    return out;
}
std::string PercentDecode(View_ s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && Hex(s[i + 1]) >= 0 && Hex(s[i + 2]) >= 0) {
            out.push_back(static_cast<char>(Hex(s[i + 1]) * 16 + Hex(s[i + 2])));
            i += 2;
        } else out.push_back(s[i]);
    }
    return out;
}
struct Piece { std::string value; bool encoded = false; };
struct Extended { std::map<unsigned, Piece> pieces; };

std::string JoinExtended(Context& context, const Extended& extended) {
    std::string bytes, charset;
    unsigned expected = 0;
    for (const auto& [index, piece] : extended.pieces) {
        if (index != expected++) { context.count("parameter_continuations_out_of_sequence"); break; }
        if (!piece.encoded) { bytes += piece.value; continue; }
        View_ value = piece.value;
        if (index == 0) { // charset'language'text
            const auto first = value.find('\'');
            const auto second = first == View_::npos ? first : value.find('\'', first + 1);
            if (second != View_::npos) {
                charset = std::string(value.substr(0, first));
                value.remove_prefix(second + 1);
            }
        }
        bytes += PercentDecode(value);
    }
    auto text = DecodeCharset(bytes, charset, context.options.lossy);
    if (text.status != TextStatus::ok)
        context.defect("parameters_undecodable", text.status == TextStatus::unsupported ? "unsupported_charset" : "corrupt_text",
            "A MIME parameter uses the charset '" + CharsetName(charset) + "', which is not supported or does not match its text (option lossy=true replaces it).");
    return text.text;
}
}

bool IsFieldLine(std::string_view line) noexcept { return FieldColon(line) != std::string_view::npos; }
bool KnownHeader(std::string_view name) noexcept {
    return std::any_of(known.begin(), known.end(), [&](View_ k) { return EqualsNoCase(k, name); });
}

Parameters ParseParameters(Context& context, std::string_view source) {
    Parameters result;
    const auto s = WithoutComments(source);
    const auto first = std::min(s.find(';'), s.size());
    result.value = Lowered(Trim(View_(s).substr(0, first)));
    std::map<std::string, Extended> extended;
    std::uint32_t count = 0;
    for (std::size_t at = first; at < s.size();) {
        ++at; // ';'
        const auto stop = std::min(s.find_first_of("=;", at), s.size());
        auto name = Lowered(Trim(View_(s).substr(at, stop - at)));
        if (stop == s.size() || s[stop] == ';') { at = stop; continue; }
        if (++count > context.limits.maximumParameters) Fail("parameter_limit", "A MIME header has too many parameters.");
        at = std::min(s.find_first_not_of(" \t\r\n", stop + 1), s.size());
        std::string value;
        if (at < s.size() && s[at] == '"') {
            for (++at; at < s.size() && s[at] != '"'; ++at) {
                if (s[at] == '\\' && at + 1 < s.size() && (s[at + 1] == '"' || s[at + 1] == '\\')) ++at;
                value.push_back(s[at]);
            }
            at = std::min(s.find(';', at), s.size());
        } else {
            const auto end = std::min(s.find(';', at), s.size());
            value = std::string(Trim(View_(s).substr(at, end - at)));
            at = end;
        }
        const auto star = name.find('*');
        if (star == std::string::npos) { result.raw.emplace(std::move(name), std::move(value)); continue; }
        // RFC 2231: name*=, name*0=, name*0*=
        View_ rest = View_(name).substr(star + 1);
        Piece piece{std::move(value), rest.empty() || rest.back() == '*'};
        if (!rest.empty() && rest.back() == '*') rest.remove_suffix(1);
        unsigned index = 0;
        bool number = rest.size() <= 4;
        for (const char c : rest) {
            if (c < '0' || c > '9') { number = false; break; }
            if (rest.size() <= 4) index = index * 10 + static_cast<unsigned>(c - '0');
        }
        if (!number) { context.count("malformed_parameters"); continue; }
        extended[name.substr(0, star)].pieces.emplace(index, std::move(piece));
    }
    for (const auto& [name, value] : extended) result.text.emplace(name, JoinExtended(context, value));
    return result;
}

namespace {
class Parser {
public:
    Parser(Context& context, Message& message) : context_(context), message_(message) {}

    // Parses the header block at the start of `s`; returns where the body begins.
    std::size_t Headers(View_ s, std::vector<Header>& headers, bool root) {
        std::size_t at = 0;
        std::uint32_t fields = 0;
        bool keep = false;
        while (at < s.size()) {
            const auto line = NextLine(s, at);
            if (line.next > context_.limits.maximumHeaderBytes) Fail("header_limit", "A message header block is larger than this conversion admits.");
            if (line.text.empty()) {
                if (!line.ended) break;
                return line.next;
            }
            if (line.text[0] == ' ' || line.text[0] == '\t') {
                if (keep) headers.back().value.append(line.text);
                else if (!fields) { context_.count("missing_header_separator"); return at; }
                if (!line.ended && root) CutHeader();
                at = line.next;
                continue;
            }
            const auto colon = FieldColon(line.text);
            if (colon == View_::npos) {
                if (line.text.starts_with("From ") || line.text.starts_with(">From ")) { // misplaced mbox separator
                    context_.count("mbox_from_lines_skipped");
                    keep = false;
                    ++fields;
                    at = line.next;
                    continue;
                }
                if (!line.ended && root) CutHeader();
                context_.count("missing_header_separator"); // the body starts without a blank line
                return at;
            }
            if (++fields > context_.limits.maximumHeaders) Fail("header_limit", "A message part has too many header fields.");
            const auto name = FieldName(line.text, colon);
            keep = root || Lowered(name.substr(0, 8)) == "content-";
            if (keep) {
                context_.charge(sizeof(Header) + line.text.size());
                headers.push_back({std::string(name), std::string(line.text.substr(colon + 1))});
            }
            if (!line.ended && root) CutHeader();
            at = line.next;
        }
        return s.size();
    }

    // Adds the part held by `s`. atEnd: the part runs to the end of the file, so an
    // incomplete encoding means the file was cut.
    std::size_t Add(View_ s, std::size_t parent, std::size_t position, View_ defaultType, std::uint32_t depth, bool atEnd) {
        const auto index = message_.parts.size();
        if (index >= context_.limits.maximumParts) Fail("part_limit", "The message has more parts than this conversion admits.");
        context_.charge(sizeof(Part));
        message_.parts.emplace_back();
        Part part;
        part.parent = parent;
        part.position = position;
        auto body = s.substr(Headers(s, part.headers, index == 0));
        for (auto& header : part.headers) header.value = std::string(Trim(header.value));
        if (index == 0) RequireMessage(part.headers);
        Describe(part, defaultType);
        if (part.container) {
            const auto found = part.contentType.raw.find("boundary");
            const auto extended = part.contentType.text.find("boundary");
            std::string boundary = found != part.contentType.raw.end() ? found->second : extended != part.contentType.text.end() ? extended->second : "";
            while (!boundary.empty() && (boundary.back() == ' ' || boundary.back() == '\t')) boundary.pop_back();
            if (depth >= context_.limits.maximumDepth) Fail("nesting_limit", "The message nests its parts too deeply.");
            if (boundary.empty()) {
                context_.defect("multiparts_without_boundary", "missing_boundary", "A multipart section does not declare its boundary (option lossy=true reads it as text).");
            } else {
                const bool digest = part.type == "multipart/digest";
                message_.parts[index] = std::move(part);
                if (Split(body, index, boundary, digest ? "message/rfc822" : "text/plain", depth, atEnd)) return index;
                part = std::move(message_.parts[index]);
            }
            part.container = false;
            part.type = "text/plain";
        }
        Decode(part, body, atEnd);
        message_.parts[index] = std::move(part);
        return index;
    }

private:
    void CutHeader() { context_.defect("cut_headers", "truncated", "The message is truncated."); }
    [[noreturn]] void Truncated() { Fail("truncated", "The message is truncated."); }

    static const std::string* Find(const std::vector<Header>& headers, View_ name) {
        for (const auto& header : headers)
            if (EqualsNoCase(header.name, name)) return &header.value;
        return nullptr;
    }
    static void RequireMessage(const std::vector<Header>& headers) {
        for (const auto& header : headers)
            if (KnownHeader(header.name)) return;
        Fail("not_a_message", "The file does not start with Internet message headers.");
    }

    void Describe(Part& part, View_ defaultType) {
        part.type = std::string(defaultType);
        if (const auto* value = Find(part.headers, "content-type")) {
            part.contentType = ParseParameters(context_, *value);
            const auto& type = part.contentType.value;
            const auto slash = type.find('/');
            const bool valid = slash != std::string::npos && slash > 0 && slash + 1 < type.size() && type.size() <= 128
                && std::all_of(type.begin(), type.end(), [](char c) { return c > ' ' && c < 0x7f && c != '|' && c != '<'; });
            if (valid) part.type = type;
            else {
                part.type = "text/plain"; // RFC 2045 section 5.2
                context_.count("invalid_content_types");
            }
        }
        part.container = part.type.starts_with("multipart/");
        Parameters disposition;
        if (const auto* value = Find(part.headers, "content-disposition")) disposition = ParseParameters(context_, *value);
        part.attachment = disposition.value.starts_with("attachment");
        if (part.container) return;
        const auto pick = [&](const Parameters& from, const char* name) {
            if (!part.name.empty()) return;
            if (const auto it = from.text.find(name); it != from.text.end()) part.name = CleanName(it->second);
            else if (const auto plain = from.raw.find(name); plain != from.raw.end()) part.name = DecodeHeader(context_, plain->second, false);
        };
        pick(disposition, "filename");
        pick(part.contentType, "name");
        context_.charge(part.name.size());
    }
    std::string CleanName(View_ s) {
        auto text = CleanText(context_, s);
        for (auto& c : text)
            if (c == '\n' || c == '\t') c = ' ';
        return std::string(Trim(text));
    }

    void Decode(Part& part, View_ body, bool atEnd) {
        std::string encoding;
        if (const auto* value = Find(part.headers, "content-transfer-encoding")) encoding = ParseParameters(context_, *value).value;
        if (encoding.size() >= 2 && encoding.front() == '"' && encoding.back() == '"') encoding = encoding.substr(1, encoding.size() - 2);
        const bool base64 = encoding == "base64" || encoding == "base-64" || encoding == "b64";
        context_.charge(base64 ? body.size() / 4 * 3 + 3 : body.size()); // no transfer encoding expands
        if (base64) {
            auto decoded = DecodeBase64(body);
            if (atEnd && (decoded.missingPadding || decoded.dangling) && !context_.options.lossy) Truncated();
            if (decoded.dangling) context_.defect("damaged_base64_parts", "corrupt_encoding", "A base64 part is damaged (option lossy=true keeps what can be decoded).");
            if (decoded.missingPadding) context_.count("base64_padding_missing");
            context_.count("base64_characters_ignored", decoded.ignored);
            context_.count("base64_pieces_joined", decoded.joined);
            part.data = std::move(decoded.bytes);
        } else if (encoding == "quoted-printable" || encoding == "quoted printable" || encoding == "quoted_printable" || encoding == "quotedprintable") {
            auto decoded = DecodeQuotedPrintable(body);
            if (decoded.cut) {
                if (atEnd) context_.defect("cut_quoted_printable_parts", "truncated", "The message is truncated.");
                else context_.count("cut_quoted_printable_parts");
            }
            context_.count("invalid_quoted_printable_escapes", decoded.invalidEscapes);
            part.data = std::move(decoded.bytes);
        } else if (encoding == "x-uuencode" || encoding == "uuencode" || encoding == "x-uue" || encoding == "uue") {
            if (!DecodeUuencode(body, part.data))
                context_.defect("damaged_uuencoded_parts", atEnd ? "truncated" : "corrupt_encoding", "A uuencoded part is damaged or incomplete (option lossy=true keeps what can be decoded).");
        } else {
            static constexpr std::array<View_, 12> identity = {"", "7bit", "7-bit", "7bits", "7 bit", "8bit", "8-bit", "8bits", "8 bit", "binary", "none", "identity"};
            if (std::find(identity.begin(), identity.end(), encoding) == identity.end())
                context_.defect("unknown_transfer_encodings", "unsupported_transfer_encoding", "A part uses an unknown Content-Transfer-Encoding (option lossy=true keeps its bytes as they are).");
            part.data = std::string(body);
        }
        part.blank = part.data.find_first_not_of(View_(" \t\r\n\0", 5)) == std::string::npos;
    }

    // Splits a multipart body. False when no delimiter line exists and lossy admits that.
    bool Split(View_ s, std::size_t index, const std::string& boundary, View_ childType, std::uint32_t depth, bool atEnd) {
        const auto delimiter = "--" + boundary;
        std::size_t start = View_::npos, childPosition = 0, closedAt = View_::npos;
        const auto child = [&](std::size_t end, bool childAtEnd) {
            if (end == start) { // two delimiters in a row
                context_.count("empty_parts_skipped");
                return;
            }
            // The line break before a delimiter belongs to the delimiter.
            if (end > start && !childAtEnd && s[end - 1] == '\n') --end;
            if (end > start && !childAtEnd && s[end - 1] == '\r') --end;
            const auto added = Add(s.substr(start, end - start), index, childPosition++, childType, depth + 1, childAtEnd);
            message_.parts[index].children.push_back(added);
        };
        for (std::size_t at = 0; at < s.size();) {
            const auto line = NextLine(s, at);
            const auto lineStart = at;
            at = line.next;
            if (!line.text.starts_with(delimiter)) continue;
            auto rest = line.text.substr(delimiter.size());
            const bool close = rest.starts_with("--");
            if (close) rest.remove_prefix(2);
            if (!Trim(rest).empty()) continue;
            if (closedAt != View_::npos) { // broken writers reuse one boundary; keep what follows
                if (close) continue;
                if (!Trim(s.substr(closedAt, lineStart - closedAt)).empty()) context_.count("multipart_epilogues_dropped");
                context_.count("delimiters_after_closing_boundary");
                closedAt = View_::npos;
            } else if (start == View_::npos) {
                if (!Trim(s.substr(0, lineStart)).empty()) context_.count("multipart_preambles_dropped");
                if (close) context_.count("empty_multiparts");
            } else child(lineStart, false);
            start = close ? View_::npos : at;
            if (close) closedAt = at;
        }
        if (closedAt != View_::npos) {
            if (!Trim(s.substr(closedAt)).empty()) context_.count("multipart_epilogues_dropped");
            return true;
        }
        if (atEnd && !context_.options.lossy)
            Fail("truncated", "The message is truncated: a multipart section has no closing boundary (option lossy=true keeps what is there).");
        if (start == View_::npos && !atEnd && Trim(s).empty()) {
            context_.count("empty_multiparts");
            return true;
        }
        if (start == View_::npos) {
            context_.defect("multiparts_without_delimiter", "malformed_multipart", "A multipart section never uses its boundary (option lossy=true reads it as text).");
            return false;
        }
        if (atEnd) context_.repaired = true;
        context_.count("unclosed_multiparts");
        child(s.size(), atEnd);
        return true;
    }

    Context& context_;
    Message& message_;
};
}

Message ParseMessage(Context& context, std::string_view source) {
    if (source.size() > context.limits.maximumSourceBytes) Fail("source_limit", "The message is larger than this conversion admits.");
    if (source.starts_with("\xef\xbb\xbf")) source.remove_prefix(3);
    std::string converted;
    if (source.find('\n') == std::string_view::npos && source.find('\r') != std::string_view::npos) { // classic Mac line ends
        context.charge(source.size());
        converted = UnixLines(source);
        source = converted;
        context.count("cr_line_ends");
    }
    if (source.starts_with("From ")) {
        source.remove_prefix(NextLine(source, 0).next);
        context.count("mbox_from_lines_skipped");
    }
    while (source.starts_with("\n") || source.starts_with("\r\n")) source.remove_prefix(source[0] == '\n' ? 1 : 2);
    if (Trim(source).empty()) Fail("not_a_message", "The file does not start with Internet message headers.");
    Message message;
    Parser(context, message).Add(source, 0, 0, "text/plain", 0, true);
    return message;
}
} // namespace arken::fmt::eml::detail

namespace arken::fmt::eml {
bool LooksLikeMessage(Bytes bytes) noexcept {
    using namespace detail;
    auto s = View(bytes.first(std::min<std::size_t>(bytes.size(), 65536)));
    if (s.starts_with("\xef\xbb\xbf")) s.remove_prefix(3);
    unsigned found = 0, fields = 0;
    for (std::size_t at = 0; at < s.size();) {
        const auto line = NextLine(s, at);
        at = line.next;
        if (line.text.empty()) break;
        if (line.text[0] == ' ' || line.text[0] == '\t') {
            if (!fields) return false;
            continue;
        }
        const auto colon = FieldColon(line.text);
        if (colon == std::string_view::npos) return !line.ended && found >= 2;
        ++fields;
        if (KnownHeader(FieldName(line.text, colon))) ++found;
    }
    return found >= 2;
}
} // namespace arken::fmt::eml
