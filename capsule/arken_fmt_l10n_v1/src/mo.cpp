#include "internal.hpp"

namespace arken::fmt::l10n {
using namespace detail;
bool LooksLikeMo(Bytes bytes) {
    const auto s = Chars(bytes.first(std::min<std::size_t>(bytes.size(), 4)));
    return s == "\xDE\x12\x04\x95" || s == "\x95\x04\x12\xDE";
}
Decoded ReadMo(Bytes source, const Limits& limits) noexcept {
    return GuardRead(source, limits, [&](Reading& reading) {
        const auto s = Chars(source);
        if (s.size() >= 4 && !LooksLikeMo(source)) Fail("wrong_magic", "The file is not a compiled gettext catalogue.");
        if (s.size() < 28) Fail("truncated", "The compiled catalogue is truncated.");
        const bool little = static_cast<std::uint8_t>(s[0]) == 0xDE;
        const auto word = [&](std::uint64_t at) {
            std::uint32_t value = 0;
            for (std::size_t i = 0; i < 4; ++i)
                value = (value << 8) | static_cast<std::uint8_t>(s[static_cast<std::size_t>(at) + (little ? 3 - i : i)]);
            return value;
        };
        const auto revision = word(4);
        if ((revision >> 16) > 1 || (revision & 0xFFFF) > 1) Fail("unsupported_variant", "The compiled catalogue uses an unknown revision.");
        const std::uint64_t count = word(8), originals = word(12), translations = word(16);
        const auto table = [&](std::uint64_t at, std::uint64_t entries) {
            if (at > s.size() || entries > (s.size() - at) / 8) Fail("truncated", "A string table of the compiled catalogue lies outside the file.");
        };
        table(originals, count);
        table(translations, count);
        if (count > limits.maximumItems) Fail("item_limit", "The file holds more entries than this conversion admits.");
        if (revision & 0xFFFF) {
            if (s.size() < 48) Fail("truncated", "The compiled catalogue is truncated.");
            reading.counts.add("system_dependent_strings_dropped", word(36));
        }
        const auto string = [&](std::uint64_t at) {
            const std::uint64_t length = word(at), offset = word(at + 4);
            if (offset >= s.size() || length >= s.size() - offset) Fail("truncated", "A string of the compiled catalogue lies outside the file.");
            if (s[static_cast<std::size_t>(offset + length)]) Fail("mo_malformed", "A string of the compiled catalogue is not terminated.");
            return s.substr(static_cast<std::size_t>(offset), static_cast<std::size_t>(length));
        };
        auto charset = Charset::utf8;
        for (std::uint64_t i = 0; i < count; ++i)
            if (string(originals + i * 8).empty()) {
                const std::string header(string(translations + i * 8));
                charset = HeaderCharset(header);
                reading.report.emplace_back("header", "true");
                if (const auto language = LanguageTag(HeaderField(header, "Language")); !language.empty()) reading.report.emplace_back("language", language);
                break;
            }
        reading.report.emplace_back("byte_order", little ? "little" : "big");
        // Table entries may share text, so the budget is charged before each copy.
        Budget copies(limits);
        const auto text = [&](std::string_view raw) {
            copies.text(raw.size());
            return ToUtf8(raw, charset);
        };
        reading.counts.add("messages", count);
        for (std::uint64_t i = 0; i < count; ++i) {
            auto original = string(originals + i * 8), translation = string(translations + i * 8);
            Unit base;
            if (const auto eot = original.find('\4'); eot != std::string_view::npos) {
                base.context = text(original.substr(0, eot));
                original.remove_prefix(eot + 1);
            }
            const auto nul = original.find('\0');
            const auto key = original.substr(0, nul);
            base.key = text(key);
            if (nul == std::string_view::npos) {
                if (translation.find('\0') != std::string_view::npos) Fail("mo_malformed", "A message without a plural has several translations.");
                base.source = base.key;
                base.target = text(translation);
                reading.units.add(std::move(base));
                continue;
            }
            const auto plural = original.substr(nul + 1);
            if (plural.find('\0') != std::string_view::npos || base.context.find('\0') != std::string::npos)
                Fail("mo_malformed", "A message of the compiled catalogue has too many parts.");
            base.source = text(plural);
            reading.counts.add("plural_messages");
            std::size_t form = 0;
            for (std::size_t at = 0; at <= translation.size(); ++form) {
                if (form >= maximumPluralForms) Fail("plural_limit", "A message has more than 64 plural forms.");
                const auto end = std::min(translation.find('\0', at), translation.size());
                copies.text(base.key.size() + base.source.size() + base.context.size());
                auto row = base;
                row.plural = std::to_string(form);
                row.target = text(translation.substr(at, end - at));
                reading.units.add(std::move(row));
                at = end + 1;
            }
        }
    });
}
} // namespace arken::fmt::l10n
