#include "detail.hpp"
#include <algorithm>
#include <new>
#include <optional>
#include <unordered_map>

namespace arken::fmt::hwp {
namespace {
using namespace detail;
using Event = Xml::Event;

// Calls `visit` for each child element (it must consume the element) and `text` for character
// data, through the end of the current element. hp:switch is resolved here: its hp:default
// content, or the first hp:case when there is no default.
template <class Visit, class Text> void Children(Xml& xml, Visit& visit, Text& text) {
    for (;;) {
        const auto event = xml.next();
        if (event == Event::end) return;
        if (event == Event::text) {
            text(xml.text());
            continue;
        }
        if (event != Event::start) Fail(Error::xml_malformed);
        if (xml.name() != "switch") {
            visit();
            continue;
        }
        std::optional<Xml> alternative;
        bool taken = false;
        for (;;) {
            const auto inner = xml.next();
            if (inner == Event::end) break;
            if (inner == Event::text) continue;
            if (inner != Event::start) Fail(Error::xml_malformed);
            if (xml.name() == "default" && !taken) {
                taken = true;
                Children(xml, visit, text);
                continue;
            }
            if (xml.name() == "case" && !alternative) alternative = xml;
            xml.skip();
        }
        if (!taken && alternative) {
            xml.chargeReplay(*alternative);
            const Xml after = xml;
            xml = *alternative;
            Children(xml, visit, text);
            xml = after;
        }
    }
}
template <class Visit> void Elements(Xml& xml, Visit visit) {
    auto ignore = [](const std::string&) {};
    Children(xml, visit, ignore);
}
void Root(Xml& xml, std::string_view name) {
    if (xml.next() != Event::start || xml.name() != name) Fail(Error::xml_malformed, "An XML part has an unexpected root element.");
}

struct Header {
    std::unordered_map<std::uint64_t, std::uint8_t> characters; // bit 0 italic, bit 1 bold
    std::unordered_map<std::uint64_t, ParagraphKind> paragraphs;
    std::unordered_map<std::uint64_t, std::uint32_t> outlineStyles;
};
constexpr std::uint64_t noReference = ~std::uint64_t(0);

Header ReadHeader(const std::string& part, std::uint64_t& nodes) {
    Header header;
    Xml xml(part, nodes);
    Root(xml, "head");
    for (;;) { // the definitions sit at a fixed place (refList), but only their names matter
        const auto event = xml.next();
        if (event == Event::eof) break;
        if (event != Event::start) continue;
        if (xml.name() == "charPr") {
            const auto id = xml.number("id", noReference);
            std::uint8_t bits = 0;
            Elements(xml, [&] {
                if (xml.name() == "italic") bits |= 1;
                if (xml.name() == "bold") bits |= 2;
                xml.skip();
            });
            header.characters[id] = bits;
        } else if (xml.name() == "paraPr") {
            const auto id = xml.number("id", noReference);
            ParagraphKind kind;
            Elements(xml, [&] {
                if (xml.name() == "heading") {
                    const auto type = xml.attribute("type");
                    kind.head = type == "OUTLINE" ? Head::outline : type == "NUMBER" ? Head::number : type == "BULLET" ? Head::bullet : Head::none;
                    kind.level = static_cast<std::uint32_t>(std::min<std::uint64_t>(xml.number("level", 0), 9));
                }
                xml.skip();
            });
            header.paragraphs[id] = kind;
        } else if (xml.name() == "style") {
            auto level = OutlineStyleLevel(xml.attribute("name"));
            if (!level) level = OutlineStyleLevel(xml.attribute("engName"));
            if (level) header.outlineStyles[xml.number("id", noReference)] = level;
        }
    }
    return header;
}

class SectionReader {
public:
    SectionReader(Xml& xml, const Header& header, Context& context) : xml_(xml), header_(header), context_(context) {}
    void run(Blocks& sink) {
        Root(xml_, "sec");
        bool any = false;
        Elements(xml_, [&] {
            if (xml_.name() == "p") {
                paragraph(sink);
                any = true;
            } else {
                xml_.skip();
            }
        });
        if (!any) Fail(Error::xml_malformed, "A section holds no paragraph.");
        if (xml_.next() != Event::eof) Fail(Error::xml_malformed);
    }

private:
    struct Format {
        bool bold = false, italic = false;
        Link link;
    };
    struct State {
        Paragraph out;
        Format format;
        std::vector<Link> fields;
        bool deleting = false;
    };

    void paragraph(Blocks& sink) {
        ParagraphKind kind;
        const auto shape = header_.paragraphs.find(xml_.number("paraPrIDRef", noReference));
        if (shape != header_.paragraphs.end()) kind = shape->second;
        else ++context_.stats.unresolvedStyles;
        if (kind.head == Head::none) {
            const auto style = header_.outlineStyles.find(xml_.number("styleIDRef", noReference));
            if (style != header_.outlineStyles.end()) kind = {Head::outline, style->second - 1};
        }
        State state{Paragraph(context_, sink, kind), {}, {}, false};
        Elements(xml_, [&] {
            if (xml_.name() == "run") run(state);
            else xml_.skip(); // layout cache (linesegarray), metadata
        });
        state.out.end();
    }
    void put(State& state, std::string_view text) {
        if (state.deleting) return;
        state.out.text(text, state.format.bold, state.format.italic, state.format.link);
    }

    void run(State& state) {
        const auto character = header_.characters.find(xml_.number("charPrIDRef", noReference));
        std::uint8_t bits = 0;
        if (character != header_.characters.end()) bits = character->second;
        else ++context_.stats.unresolvedStyles;
        state.format.italic = bits & 1;
        state.format.bold = bits & 2;
        auto& stats = context_.stats;
        Elements(xml_, [&] {
            const auto name = xml_.name();
            if (name == "t") {
                text(state);
            } else if (name == "tbl") {
                table(state.out);
            } else if (name == "ctrl") {
                Elements(xml_, [&] { control(state); });
            } else if (name == "secPr") {
                ++stats.layoutControlsDropped;
                Elements(xml_, [&] {
                    if (xml_.name() == "masterPage") ++stats.masterPagesDropped;
                    xml_.skip();
                });
            } else if (name == "compose") {
                put(state, xml_.attribute("composeText"));
                xml_.skip();
            } else if (name == "dutmal") {
                std::string base, note;
                Elements(xml_, [&] {
                    if (xml_.name() == "mainText") base += content();
                    else if (xml_.name() == "subText") note += content();
                    else xml_.skip();
                });
                put(state, note.empty() ? base : base + "(" + note + ")");
            } else if (name == "equation") {
                ++stats.equationsAsScript;
                Elements(xml_, [&] {
                    if (xml_.name() == "script") put(state, content());
                    else if (xml_.name() == "caption") shape("caption", state.out);
                    else xml_.skip();
                });
            } else if (name == "btn" || name == "checkBtn" || name == "radioBtn" || name == "comboBox" || name == "listBox" ||
                       name == "edit" || name == "scrollBar") {
                ++stats.formControlsDropped;
                xml_.skip();
            } else {
                shape(name, state.out);
            }
        });
    }
    // Character data of a leaf element.
    std::string content() {
        std::string out;
        auto visit = [&] { xml_.skip(); };
        auto text = [&](const std::string& value) { out += value; };
        Children(xml_, visit, text);
        return out;
    }

    void text(State& state) {
        auto visit = [&] {
            const auto name = xml_.name();
            if (name == "lineBreak") {
                put(state, "\n");
            } else if (name == "tab") {
                put(state, "\t");
            } else if (name == "nbSpace") {
                put(state, "\xc2\xa0");
            } else if (name == "fwSpace") {
                put(state, " ");
            } else if (name == "hyphen") {
                put(state, "-");
            } else if (name == "deleteBegin") {
                if (!state.deleting) ++context_.stats.trackedDeletionsDropped;
                state.deleting = true;
            } else if (name == "deleteEnd") {
                state.deleting = false;
            } else if (name != "insertBegin" && name != "insertEnd" && name != "markpenBegin" && name != "markpenEnd" && name != "titleMark") {
                ++context_.stats.unknownObjects;
            }
            xml_.skip();
        };
        auto characters = [&](const std::string& value) { put(state, value); };
        Children(xml_, visit, characters);
    }

    void control(State& state) {
        auto& stats = context_.stats;
        const auto name = xml_.name();
        if (name == "fieldBegin") {
            const auto type = xml_.attribute("type");
            if (type == "MEMO") ++stats.memosDropped;
            std::string command, path;
            Elements(xml_, [&] {
                if (xml_.name() != "parameters") {
                    xml_.skip();
                    return;
                }
                Elements(xml_, [&] {
                    const auto parameter = xml_.name() == "stringParam" ? xml_.attribute("name") : std::string();
                    if (parameter == "Command") command = content();
                    else if (parameter == "Path") path = content();
                    else xml_.skip();
                });
            });
            Link link = state.format.link;
            if (type == "HYPERLINK") {
                link = MakeLink(path.empty() ? LinkTarget(command) : path);
                if (link) ++stats.links;
            }
            state.fields.push_back(link);
            state.format.link = std::move(link);
            return;
        }
        if (name == "fieldEnd") {
            if (!state.fields.empty()) state.fields.pop_back();
            state.format.link = state.fields.empty() ? Link() : state.fields.back();
        } else if (name == "footNote") {
            ++stats.footnotesDropped;
        } else if (name == "endNote") {
            ++stats.endnotesDropped;
        } else if (name == "header") {
            ++stats.headersDropped;
        } else if (name == "footer") {
            ++stats.footersDropped;
        } else if (name == "hiddenComment") {
            ++stats.hiddenCommentsDropped;
        } else if (name == "autoNum") {
            number(state);
            return;
        } else if (name == "colPr" || name == "newNum" || name == "pageNum" || name == "pageNumCtrl" || name == "pageHiding" ||
                   name == "bookmark" || name == "indexmark") {
            ++stats.layoutControlsDropped;
        } else {
            ++stats.unknownObjects;
        }
        xml_.skip();
    }
    void number(State& state) {
        const bool page = xml_.attribute("numType") == "PAGE" || xml_.attribute("numType") == "TOTAL_PAGE";
        const auto value = xml_.number("num", 0);
        std::string prefix, suffix, type = "DIGIT";
        Elements(xml_, [&] {
            if (xml_.name() == "autoNumFormat") {
                type = xml_.attribute("type");
                prefix = xml_.attribute("prefixChar");
                suffix = xml_.attribute("suffixChar");
            }
            xml_.skip();
        });
        if (page) {
            ++context_.stats.pageNumbersDropped;
        } else if (!state.deleting) {
            AddAutomaticNumber(state.out, context_.stats, static_cast<std::uint32_t>(std::min<std::uint64_t>(value, 0xffffffffu)), prefix, suffix,
                               type == "DIGIT", state.format.bold, state.format.italic, state.format.link);
        }
    }

    // A drawing object: every paragraph inside it (text boxes, groups, captions) follows the
    // anchoring paragraph; the graphics are counted.
    void shape(std::string_view first, Paragraph& out) {
        const Nesting nesting(context_);
        auto& stats = context_.stats;
        const auto count = [&](std::string_view name, bool outermost) {
            if (name == "pic") ++stats.picturesDropped;
            else if (name == "ole") ++stats.oleObjectsDropped;
            else if (name == "video") ++stats.videosDropped;
            else if (name == "chart") ++stats.chartsDropped;
            else if (name == "rect" || name == "ellipse" || name == "arc" || name == "polygon" || name == "curve" || name == "line" ||
                     name == "connectLine" || name == "textart") ++stats.drawingsDropped;
            else if (name == "drawText") ++stats.textBoxes;
            else if (name == "caption") ++stats.captions;
            else if (outermost && name != "container") ++stats.unknownObjects;
            if (name != "textart") return;
            // Line breaks are stored as the visible symbols U+240D U+240A.
            const auto stored = xml_.attribute("text");
            constexpr std::string_view carriage = "\xe2\x90\x8d", feed = "\xe2\x90\x8a";
            std::string text;
            for (std::size_t at = 0; at < stored.size();) {
                const auto rest = std::string_view(stored).substr(at);
                const bool line = rest.starts_with(feed);
                if (line || rest.starts_with(carriage)) at += feed.size();
                else ++at;
                if (line) text.push_back('\n');
                else if (!rest.starts_with(carriage)) text.push_back(rest[0]);
            }
            Paragraph art(context_, out.following(), {});
            art.text(text, false, false, {});
            art.end();
        };
        count(first, true);
        for (std::size_t depth = 1; depth;) {
            const auto event = xml_.next();
            if (event == Event::eof) Fail(Error::xml_malformed);
            if (event == Event::end) --depth;
            if (event != Event::start) continue;
            if (xml_.name() == "p") {
                paragraph(out.following());
                continue;
            }
            count(xml_.name(), false);
            ++depth;
        }
    }

    void subList(Blocks& sink) {
        Elements(xml_, [&] {
            if (xml_.name() == "p") paragraph(sink);
            else xml_.skip();
        });
    }
    void table(Paragraph& out) {
        const Nesting nesting(context_);
        const auto rows = xml_.number("rowCnt", 0), columns = xml_.number("colCnt", 0);
        bool captionFirst = false;
        Blocks caption;
        std::vector<CellContent> cells;
        std::uint64_t row = 0;
        Elements(xml_, [&] {
            if (xml_.name() == "caption") {
                const auto side = xml_.attribute("side");
                captionFirst = side == "TOP" || side == "LEFT";
                Elements(xml_, [&] {
                    if (xml_.name() == "subList") subList(caption);
                    else xml_.skip();
                });
                return;
            }
            if (xml_.name() != "tr") {
                xml_.skip();
                return;
            }
            std::uint64_t column = 0;
            Elements(xml_, [&] {
                if (xml_.name() != "tc") {
                    xml_.skip();
                    return;
                }
                context_.budget.item(1);
                context_.budget.memory(sizeof(CellContent));
                CellContent cell;
                cell.row = row;
                cell.column = column++;
                Elements(xml_, [&] {
                    if (xml_.name() == "subList") {
                        subList(cell.blocks);
                        return;
                    }
                    if (xml_.name() == "cellAddr") {
                        cell.row = xml_.number("rowAddr", noReference);
                        cell.column = xml_.number("colAddr", noReference);
                    } else if (xml_.name() == "cellSpan") {
                        cell.rowSpan = xml_.number("rowSpan", 1);
                        cell.columnSpan = xml_.number("colSpan", 1);
                    }
                    xml_.skip();
                });
                cells.push_back(std::move(cell));
            });
            ++row;
        });
        out.table(rows, columns, std::move(cells), std::move(caption), captionFirst);
    }

    Xml& xml_;
    const Header& header_;
    Context& context_;
};

// "Contents/section12.xml" -> 12
std::optional<std::uint64_t> SectionNumber(std::string_view path) {
    if (const auto slash = path.rfind('/'); slash != std::string_view::npos) path.remove_prefix(slash + 1);
    if (!path.starts_with("section") || !path.ends_with(".xml")) return std::nullopt;
    path.remove_prefix(7);
    path.remove_suffix(4);
    if (path.empty() || path.size() > 9) return std::nullopt;
    std::uint64_t value = 0;
    for (const char c : path) {
        if (c < '0' || c > '9') return std::nullopt;
        value = value * 10 + static_cast<std::uint64_t>(c - '0');
    }
    return value;
}

struct Parts {
    std::string header = "Contents/header.xml";
    std::vector<std::string> sections;
    std::uint64_t unlisted = 0;
};
Parts Locate(Zip& zip, std::uint64_t& nodes) {
    Parts parts;
    std::vector<std::pair<std::uint64_t, std::string>> present;
    for (const auto& entry : zip.entries())
        if (const auto number = SectionNumber(entry.name)) present.emplace_back(*number, std::string(entry.name));
    std::stable_sort(present.begin(), present.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    const auto resolve = [&](const std::string& href) {
        const std::string name = href.starts_with('/') ? href.substr(1) : href;
        return zip.find(name) || !zip.find("Contents/" + name) ? name : "Contents/" + name;
    };
    if (const auto* package = zip.find("Contents/content.hpf")) {
        const auto part = zip.read(*package);
        Xml xml(part, nodes);
        std::unordered_map<std::string, std::string> manifest;
        std::vector<std::string> order;
        for (;;) {
            const auto event = xml.next();
            if (event == Event::eof) break;
            if (event != Event::start) continue;
            if (xml.name() == "item") {
                const auto href = resolve(xml.attribute("href"));
                if (href.ends_with("/header.xml") || href == "header.xml") parts.header = href;
                manifest.emplace(xml.attribute("id"), href);
            } else if (xml.name() == "itemref") {
                order.push_back(xml.attribute("idref"));
            }
        }
        for (const auto& id : order) {
            const auto item = manifest.find(id);
            if (item == manifest.end() || !SectionNumber(item->second)) continue;
            parts.sections.push_back(item->second);
        }
        auto unique = parts.sections;
        std::sort(unique.begin(), unique.end());
        if (std::adjacent_find(unique.begin(), unique.end()) != unique.end()) Fail(Error::invalid_package, "The package lists a section twice.");
        if (!unique.empty())
            for (const auto& [number, name] : present) parts.unlisted += !std::binary_search(unique.begin(), unique.end(), name);
    }
    if (parts.sections.empty())
        for (auto& [number, name] : present) parts.sections.push_back(std::move(name));
    if (parts.sections.empty()) Fail(Error::not_hwpx);
    return parts;
}
bool Encrypted(Zip& zip, std::uint64_t& nodes) {
    const auto* manifest = zip.find("META-INF/manifest.xml");
    if (!manifest) return false;
    const auto part = zip.read(*manifest);
    Xml xml(part, nodes);
    for (;;) {
        const auto event = xml.next();
        if (event == Event::eof) return false;
        if (event == Event::start && xml.name() == "encryption-data") return true;
    }
}
}

bool LooksLikeHwpx(Bytes bytes) noexcept {
    if (bytes.size() < 30 || U32(bytes, 0) != 0x04034b50) return false;
    const std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    const std::size_t name = U16(bytes, 26), extra = U16(bytes, 28);
    if (text.substr(30, name) == "mimetype" && name + extra + 30 < text.size() &&
        text.substr(30 + name + extra).starts_with("application/hwp+zip"))
        return true;
    // Other writers deflate the mimetype member or leave it out.
    const auto tail = text.substr(text.size() > 65536 ? text.size() - 65536 : 0);
    return tail.find("Contents/section0.xml") != std::string_view::npos;
}

Result DecodeHwpx(Bytes source, const Limits& limits) noexcept {
    Result result;
    const auto fail = [](Error error, std::string_view detail) {
        Result failed;
        failed.error = error;
        failed.detail = detail;
        return failed;
    };
    try {
        if (source.size() > limits.maximumSourceBytes) return fail(Error::source_limit, {});
        std::uint64_t nodes = limits.maximumRecords;
        Zip zip(source, limits.maximumExpandedBytes);
        if (Encrypted(zip, nodes)) return fail(Error::encrypted_package, {});
        const auto parts = Locate(zip, nodes);
        result.statistics.unlistedSections = parts.unlisted;
        const auto* headerPart = zip.find(parts.header);
        if (!headerPart) return fail(Error::missing_part, {});
        const auto header = ReadHeader(zip.read(*headerPart), nodes);
        Context context{limits, result.statistics, {limits.maximumItems, limits.maximumModelBytes}, 0};
        for (const auto& name : parts.sections) {
            const auto* entry = zip.find(name);
            if (!entry) return fail(Error::missing_part, {});
            const auto part = zip.read(*entry);
            Xml xml(part, nodes);
            SectionReader(xml, header, context).run(result.document.blocks);
            ++result.statistics.sections;
        }
        return result;
    } catch (const Stop& stop) {
        return fail(stop.error, stop.detail);
    } catch (const std::bad_alloc&) {
        return fail(Error::allocation_failed, {});
    } catch (...) {
        return fail(Error::allocation_failed, {});
    }
}
} // namespace arken::fmt::hwp
