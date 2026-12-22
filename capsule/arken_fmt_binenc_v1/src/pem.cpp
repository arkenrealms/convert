// PEM: RFC 7468 textual encodings, RFC 1421 headers recognised; and the BER/DER framing check.
#include "common.hpp"

namespace arken::fmt::binenc {
using namespace detail;
namespace {
constexpr std::string_view Begin = "-----BEGIN ", End = "-----END ", Dashes = "-----";

struct Block {
    std::string_view label;
    std::size_t begin = 0;     // offset of the BEGIN line
    std::size_t bodyBegin = 0; // after the headers
    std::size_t bodyEnd = 0;   // offset of the END line
    std::uint32_t headers = 0;
    bool procType = false, encrypted = false, armor = false;
};
// The label of a complete boundary line, or nullopt when the line only begins like one.
std::optional<std::string_view> Label(std::string_view line, std::string_view prefix) {
    line.remove_prefix(prefix.size());
    line = TrimRight(line); // after the prefix, which itself ends with a space
    if (!line.ends_with(Dashes)) return std::nullopt;
    line.remove_suffix(Dashes.size());
    if (line.empty() || line.size() > maximumPemLabel || line.front() == ' ' || line.back() == ' ') return std::nullopt;
    if (!std::all_of(line.begin(), line.end(), [](char c) { return c >= ' ' && c <= '~'; })) return std::nullopt;
    return line;
}
bool LabelWritable(std::string_view label) { // RFC 7468 section 3, bounded to one 80-column line
    if (label.empty() || label.size() > 64) return false;
    char previous = ' ';
    for (const char c : label) {
        const bool separator = c == ' ' || c == '-';
        if (c < ' ' || c > '~' || (separator && (previous == ' ' || previous == '-'))) return false;
        previous = c;
    }
    return previous != ' ' && previous != '-';
}
bool HeaderIs(std::string_view line, std::string_view lowered) {
    if (line.size() <= lowered.size() || line[lowered.size()] != ':') return false;
    for (std::size_t i = 0; i < lowered.size(); ++i) {
        const char c = line[i];
        if ((c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c) != lowered[i]) return false;
    }
    return true;
}
// Reads the block whose BEGIN line is `line`; `at` becomes the start of the line after END.
std::optional<Result> ReadBlock(Bytes source, const Line& line, Block& block, std::size_t& at) {
    const auto label = Label(View(source, line.begin, line.end), Begin);
    if (!label) return FailAt("malformed_boundary", "The PEM BEGIN line is malformed", line.begin);
    block.label = *label;
    block.begin = line.begin;
    block.armor = label->starts_with("PGP ");
    at = line.next;
    bool inHeaders = true;
    block.bodyBegin = at;
    while (at < source.size()) {
        const auto current = ReadLine(source, at);
        const auto text = View(source, current.begin, current.end);
        if (text.starts_with(End)) {
            const auto end = Label(text, End);
            if (!end) return FailAt("malformed_boundary", "The PEM END line is malformed", current.begin);
            if (*end != block.label) return FailAt("mismatched_end", "The PEM END line names another label than its BEGIN line", current.begin);
            if (inHeaders && block.headers) return FailAt("malformed_header", "The PEM headers are not followed by a blank line", current.begin);
            block.bodyEnd = current.begin;
            at = current.next;
            return std::nullopt;
        }
        if (text.starts_with(Dashes)) return FailAt("missing_end_line", "Another PEM boundary appears before the END line", current.begin);
        at = current.next;
        if (!inHeaders) continue;
        const bool continuation = block.headers && !text.empty() && (text.front() == ' ' || text.front() == '\t') && !TrimRight(text).empty();
        if (continuation || text.find(':') != std::string_view::npos) {
            if (++block.headers > maximumPemHeaders) return FailAt("header_limit", "The PEM block has too many header lines", current.begin);
            const bool procType = HeaderIs(text, "proc-type");
            block.procType = block.procType || procType;
            block.encrypted = block.encrypted || HeaderIs(text, "dek-info") || (procType && text.find("ENCRYPTED") != std::string_view::npos);
            block.bodyBegin = at;
        } else if (block.headers && !TrimRight(text).empty()) {
            return FailAt("malformed_header", "The PEM headers are not followed by a blank line", current.begin);
        } else {
            inHeaders = !block.headers && TrimRight(text).empty(); // blank lines may precede headers
        }
    }
    return FailAt("truncated", "The PEM block has no END line before the end", source.size());
}

struct Header { // one BER identifier and length
    std::uint8_t identifier = 0;
    std::size_t content = 0; // offset of the first content byte
    std::uint64_t length = 0;
    bool indefinite = false, minimal = true;
};
struct Problem {
    std::string_view code, message;
    std::size_t offset = 0;
};
std::optional<Problem> ReadHeader(Bytes source, std::size_t at, Header& header) {
    const Problem truncated{"truncated_der", "The BER/DER value ends early", source.size()};
    const auto start = at;
    header = {};
    header.identifier = At(source, at++);
    if ((header.identifier & 0x1f) == 0x1f) {
        std::size_t count = 0;
        std::uint8_t c = 0;
        do {
            if (at >= source.size()) return truncated;
            if (++count > 5) return Problem{"invalid_der", "The BER/DER tag number is too large", start};
            c = At(source, at++);
        } while (c & 0x80);
    }
    if (at >= source.size()) return truncated;
    const auto lengthAt = at;
    const auto first = At(source, at++);
    if (first < 0x80) header.length = first;
    else if (first == 0x80) {
        if (!(header.identifier & 0x20)) return Problem{"invalid_der", "A primitive BER value has an indefinite length", lengthAt};
        header.indefinite = true;
        header.minimal = false;
    } else {
        const std::size_t count = first & 0x7f;
        if (count > 8) return Problem{"invalid_der", "The BER/DER length field is too long", lengthAt};
        if (source.size() - at < count) return truncated;
        header.minimal = At(source, at) != 0;
        for (std::size_t i = 0; i < count; ++i) header.length = (header.length << 8) | At(source, at++);
        header.minimal = header.minimal && header.length >= 0x80;
    }
    header.content = at;
    if (!header.indefinite && header.length > source.size() - at) return truncated;
    return std::nullopt;
}
struct Structure {
    std::uint64_t values = 0;
    bool indefinite = false, minimal = true;
};
// One or more complete values that span the source exactly. Contents of definite-length
// values are not examined; indefinite ones are walked to their end marker.
std::optional<Problem> CheckValues(Bytes source, Structure& structure) {
    std::size_t at = 0;
    std::uint32_t depth = 0;
    while (at < source.size()) {
        Header header;
        const auto start = at;
        if (const auto problem = ReadHeader(source, at, header)) return problem;
        if (header.identifier == 0) {
            if (!depth || header.length || header.content != start + 2)
                return Problem{"invalid_der", depth ? "The BER end-of-contents marker is malformed" : "The data is not a BER/DER value", start};
            --depth;
            at = header.content;
            continue;
        }
        if (!depth) {
            ++structure.values;
            structure.minimal = structure.minimal && (header.minimal || header.indefinite);
        }
        at = header.content;
        if (header.indefinite) {
            structure.indefinite = true;
            if (++depth > maximumBerDepth) return Problem{"nesting_limit", "The BER indefinite-length values are nested too deeply", start};
        } else at += static_cast<std::size_t>(header.length);
    }
    if (depth) return Problem{"truncated_der", "The BER/DER value ends early", source.size()};
    return std::nullopt;
}
std::string LengthForm(const Structure& structure) {
    return structure.indefinite ? "indefinite" : structure.minimal ? "definite" : "definite_non_minimal";
}
} // namespace

Result DecodePem(Bytes source, std::uint32_t index, bool requireDer, const Limits& limits) {
    if (source.size() > limits.maximumSourceBytes) return SourceLimit();
    if (index >= maximumPemBlocks) return Fail("invalid_options", "index must be below 4096.");
    std::vector<std::string_view> labels;
    std::optional<Block> selected;
    std::uint64_t text = 0;
    for (std::size_t at = 0; at < source.size();) {
        const auto line = ReadLine(source, at);
        const auto content = View(source, line.begin, line.end);
        if (content.starts_with(End)) return FailAt("malformed_boundary", "A PEM END line has no BEGIN line", line.begin);
        if (!content.starts_with(Begin)) {
            if (!TrimRight(content).empty()) text += content.size();
            at = line.next;
            continue;
        }
        if (labels.size() >= maximumPemBlocks) return FailAt("block_limit", "The PEM file has more than 4096 blocks; the next begins", line.begin);
        Block block;
        if (auto failure = ReadBlock(source, line, block, at)) return std::move(*failure);
        if (labels.size() == index) selected = block;
        labels.push_back(block.label);
    }
    if (labels.empty()) return Fail("no_pem_block", "The file has no PEM BEGIN line.");
    if (!selected)
        return Fail("index_out_of_range", "The PEM file has " + std::to_string(labels.size()) + " block(s); index counts from 0.");
    if (selected->encrypted)
        return FailAt("encrypted_pem", "The selected PEM block is encrypted (Proc-Type/DEK-Info headers) and begins", selected->begin);
    if (selected->procType)
        return FailAt("unsupported_variant", "The selected PEM block is an RFC 1421 privacy-enhanced message (Proc-Type header) and begins", selected->begin);
    if (selected->armor)
        return FailAt("unsupported_variant", "The selected block is OpenPGP ASCII armor, not PEM, and begins", selected->begin);
    Result result;
    DecodeBase64Range(result, source, selected->bodyBegin, selected->bodyEnd, {false, true}, limits);
    if (!result) return result;
    result.report.clear();
    Structure structure;
    if (requireDer) {
        if (const auto problem = CheckValues(result.bytes, structure))
            return FailAt("not_der", "The PEM block does not hold BER/DER data (converting to bin gives it unchecked): "
                + std::string(problem->message) + ", in the decoded block", problem->offset);
    }
    Note(result.report, "block_count", labels.size());
    Note(result.report, "selected_index", index);
    Note(result.report, "selected_label", std::string(selected->label));
    for (const auto label : labels) Note(result.report, "label", std::string(label));
    if (requireDer) {
        Note(result.report, "der_values", structure.values);
        Note(result.report, "der_length_form", LengthForm(structure));
    }
    Note(result.report, "headers_dropped", selected->headers);
    Note(result.report, "text_bytes_dropped", text);
    Note(result.report, "blocks_dropped", labels.size() - 1);
    if (selected->headers || text || labels.size() > 1) Note(result.report, "lossy_output", "true");
    return result;
}

Result EncodePem(Bytes der, std::string_view label, const Limits& limits) {
    if (der.empty()) return EmptySource();
    if (der.size() > limits.maximumSourceBytes) return SourceLimit();
    if (!LabelWritable(label) || label.starts_with("PGP "))
        return Fail("invalid_options", "label must be 1 to 64 printable characters with single inner spaces or hyphens, and not an OpenPGP label.");
    Structure structure;
    if (const auto problem = CheckValues(der, structure)) return FailAt(std::string(problem->code), std::string(problem->message), problem->offset);
    const auto characters = Base64Size(der.size());
    const std::uint64_t boundary = Begin.size() + End.size() + 2 * (label.size() + Dashes.size() + 1);
    const auto size = characters + LineBreaks(characters, 64) + boundary;
    if (size > limits.maximumOutputBytes) return OutputLimit();
    Result result;
    result.bytes.reserve(static_cast<std::size_t>(size));
    const auto put = [&](std::string_view text) {
        for (const char c : text) result.bytes.push_back(static_cast<std::byte>(c));
    };
    put(Begin);
    put(label);
    put("-----\n");
    LineWriter writer(result.bytes, 64);
    AppendBase64(writer, der, false, true);
    writer.finish();
    put(End);
    put(label);
    put("-----\n");
    Note(result.report, "label", std::string(label));
    Note(result.report, "encoded_bytes", der.size());
    Note(result.report, "der_values", structure.values);
    Note(result.report, "der_length_form", LengthForm(structure));
    return result;
}

bool SniffPem(Bytes source) noexcept {
    // The first BEGIN line, after at most 64 KiB of explanatory text.
    const auto head = source.first(std::min<std::size_t>(source.size(), 65536));
    for (std::size_t at = 0; at < head.size();) {
        const auto line = ReadLine(head, at);
        const auto text = View(head, line.begin, line.end);
        if (text.starts_with(Begin)) {
            const auto label = Label(text, Begin);
            return label && !label->starts_with("PGP ") && line.next < source.size();
        }
        at = line.next;
    }
    return false;
}
bool SniffDer(Bytes source) noexcept {
    // A minimally encoded SEQUENCE that spans the file and whose members span the SEQUENCE.
    if (source.size() < 8 || At(source, 0) != 0x30) return false;
    Header outer;
    if (ReadHeader(source, 0, outer) || !outer.minimal || outer.length != source.size() - outer.content) return false;
    for (std::size_t at = outer.content; at < source.size();) {
        Header member;
        if (ReadHeader(source, at, member) || !member.minimal || member.identifier == 0) return false;
        at = member.content + static_cast<std::size_t>(member.length);
    }
    return true;
}
} // namespace arken::fmt::binenc
