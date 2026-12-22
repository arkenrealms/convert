#include "common.hpp"
#include <map>

namespace arken::fmt::avcontainers {
namespace detail {
namespace {
struct Framing { std::size_t size = 0, first = 0; }; // packet distance and the first sync byte
struct Packet { std::size_t payload = 0, end = 0; std::uint32_t pid = 0; unsigned counter = 0; bool start = false, scrambled = false, discontinuity = false, hasPayload = false, error = false; };

// The packet size is the one whose sync bytes hold up best over the first packets.
Framing Detect(View v) {
    Framing best;
    std::uint64_t bestHits = 0, bestSeen = 1;
    const auto consider = [&](std::size_t size, std::size_t first) {
        std::uint64_t hits = 0, seen = 0;
        for (std::size_t p = first; seen < 64 && v.has(p, 188); p += size) {
            ++seen;
            hits += v[p] == 0x47;
        }
        if (seen < 3 || hits < 3 || hits * 4 < seen * 3 || v[first] != 0x47) return;
        if (!best.size || hits * bestSeen > bestHits * seen) {
            best = {size, first};
            bestHits = hits;
            bestSeen = seen;
        }
    };
    consider(188, 0);
    consider(192, 4);
    if (best.size) return best;
    for (const std::size_t size : {std::size_t(188), std::size_t(192), std::size_t(204)})
        for (std::size_t first = 0; first < size; ++first) consider(size, first);
    return best;
}
// Calls handle(packet) for every transport packet. Damage is counted on the first walk only.
template <class Handle> void Walk(Context& ctx, const Framing& framing, bool report, std::uint64_t& skipped, Handle&& handle) {
    const View v = ctx.file;
    const std::size_t prefix = framing.size == 192 ? 4 : 0;
    std::size_t p = framing.first;
    const auto damage = [&](std::string_view code, std::string_view text) { if (report) ctx.damage(code, text); };
    while (v.has(p, 188)) {
        if (v[p] != 0x47) {
            damage("corrupt_stream", "The transport stream loses packet synchronisation.");
            std::size_t next = p + 1;
            const std::size_t stop = std::size_t(std::min<std::uint64_t>(v.size, std::uint64_t(p) + ctx.limits.maximumResyncBytes));
            const auto synced = [&](std::size_t at) {
                for (int i = 0; i < 3; ++i, at += framing.size) {
                    if (!v.has(at, 188)) return i > 0;
                    if (v[at] != 0x47) return false;
                }
                return true;
            };
            while (next < stop && !synced(next)) ++next;
            if (next >= stop && stop != v.size) Fail("corrupt_stream", "The transport stream has no packet within the search limit.");
            skipped += next - p;
            p = next;
            if (next >= stop) return;
            continue;
        }
        Packet packet;
        packet.error = (v[p + 1] & 0x80u) != 0;
        packet.start = (v[p + 1] & 0x40u) != 0;
        packet.pid = v.be16(p + 1) & 0x1fffu;
        packet.scrambled = (v[p + 3] & 0xc0u) != 0;
        packet.counter = v[p + 3] & 15u;
        packet.hasPayload = (v[p + 3] & 0x10u) != 0;
        packet.payload = p + 4;
        packet.end = p + 188;
        if (v[p + 3] & 0x20u) {
            const std::size_t length = v[p + 4];
            if (length > 183) packet.error = true;
            else {
                if (length) packet.discontinuity = (v[p + 5] & 0x80u) != 0;
                packet.payload += 1 + length;
            }
        }
        if (packet.payload >= packet.end) packet.hasPayload = false;
        handle(packet);
        p += framing.size;
    }
    const std::size_t tail = p >= prefix && p - prefix < v.size ? v.size - (p - prefix) : 0;
    if (tail) damage("truncated", "The transport stream ends inside a packet.");
}

// Collects PSI sections (PAT and PMT) from the packets of one PID.
struct Sections {
    std::vector<std::uint8_t> buffer;
    bool active = false;
    int counter = -1;
    template <class Handle> void push(View v, const Packet& packet, Handle&& handle) {
        if (int(packet.counter) == counter && !packet.discontinuity) return; // repeated packet
        counter = int(packet.counter);
        std::size_t p = packet.payload;
        if (packet.start) {
            const std::size_t pointer = v[p++];
            if (pointer > packet.end - p) {
                active = false;
                return;
            }
            if (active) buffer.insert(buffer.end(), v.data + p, v.data + p + pointer);
            drain(handle);
            p += pointer;
            buffer.assign(v.data + p, v.data + packet.end);
            active = true;
        } else if (active) buffer.insert(buffer.end(), v.data + p, v.data + packet.end);
        drain(handle);
    }
    template <class Handle> void drain(Handle&& handle) {
        while (active) {
            const View b{buffer.data(), buffer.size()};
            if (b.size && b[0] == 0xff) { // stuffing to the end of the packet
                active = false;
                break;
            }
            if (b.size < 3) return;
            const std::size_t size = 3 + (b.be16(1) & 0x0fffu); // at most 4098
            if (b.size < size) return;
            handle(View{b.data, size});
            buffer.erase(buffer.begin(), buffer.begin() + std::ptrdiff_t(size));
        }
        buffer.clear();
    }
};
struct Descriptors { bool ac3 = false, eac3 = false, dts = false, aac = false, opus = false, text = false, hdmv = false; std::string registration, language; };
Descriptors ReadDescriptors(View v, std::size_t p, std::size_t end) {
    Descriptors d;
    while (end - p >= 2) {
        const unsigned tag = v[p];
        const std::size_t size = v[p + 1];
        p += 2;
        if (size > end - p) break;
        if (tag == 0x05 && size >= 4) {
            d.registration = FourCc(v, p);
            d.hdmv = d.hdmv || v.is(p, "HDMV") || v.is(p, "HDPR");
            d.opus = d.opus || v.is(p, "Opus");
            d.ac3 = d.ac3 || v.is(p, "AC-3");
            d.eac3 = d.eac3 || v.is(p, "EAC3");
            d.dts = d.dts || v.is(p, "DTS");
        }
        if (tag == 0x0a && size >= 3) {
            bool letters = true;
            for (std::size_t i = 0; i < 3; ++i) letters = letters && ((v[p + i] | 0x20) >= 'a' && (v[p + i] | 0x20) <= 'z');
            if (letters) d.language.assign(reinterpret_cast<const char*>(v.data + p), 3);
        }
        d.ac3 = d.ac3 || tag == 0x6a;
        d.eac3 = d.eac3 || tag == 0x7a;
        d.dts = d.dts || tag == 0x7b;
        d.aac = d.aac || tag == 0x7c;
        d.text = d.text || tag == 0x56 || tag == 0x59;
        p += size;
    }
    return d;
}
Stream Describe(unsigned type, std::uint32_t pid, const Descriptors& d, bool bluray) {
    Stream s;
    s.id = pid;
    s.kind = Kind::audio;
    std::string name;
    switch (type) {
        case 0x03: case 0x04: s.format.codec = Codec::mpeg; name = "MPEG audio"; break;
        case 0x0f: name = "AAC (ADTS)"; break;
        case 0x11: name = "AAC (LATM)"; break;
        case 0x1c: name = "AAC (raw)"; break;
        case 0x2d: case 0x2e: name = "MPEG-H 3D audio"; break;
        case 0x81: name = "AC-3"; break;
        case 0x82: name = bluray ? "DTS" : "DTS or SCTE subtitles"; break;
        case 0x83: name = "Dolby TrueHD"; break;
        case 0x84: case 0x87: case 0xa1: name = "E-AC-3"; break;
        case 0x85: case 0x86:
            if (bluray) name = type == 0x85 ? "DTS-HD High Resolution" : "DTS-HD Master Audio";
            else { s.kind = Kind::other; name = "SCTE-35 or private data"; }
            break;
        case 0x8a: name = "DTS"; break;
        case 0xa2: name = "DTS-HD Express"; break;
        case 0x01: s.kind = Kind::video; name = "MPEG-1 video"; break;
        case 0x02: s.kind = Kind::video; name = "MPEG-2 video"; break;
        case 0x10: s.kind = Kind::video; name = "MPEG-4 Part 2 video"; break;
        case 0x1b: case 0x1f: case 0x20: s.kind = Kind::video; name = "H.264"; break;
        case 0x21: s.kind = Kind::video; name = "JPEG 2000"; break;
        case 0x24: case 0x25: s.kind = Kind::video; name = "H.265"; break;
        case 0x33: s.kind = Kind::video; name = "H.266"; break;
        case 0x42: case 0xd2: s.kind = Kind::video; name = "AVS video"; break;
        case 0xd1: s.kind = Kind::video; name = "Dirac"; break;
        case 0xea: s.kind = Kind::video; name = "VC-1"; break;
        case 0x80:
            if (bluray) { s.format.codec = Codec::blurayLpcm; name = "Blu-ray LPCM"; }
            else { s.kind = Kind::video; name = "DigiCipher II video"; }
            break;
        case 0x06:
            name = d.eac3 ? "E-AC-3" : d.ac3 ? "AC-3" : d.dts ? "DTS" : d.aac ? "AAC" : d.opus ? "Opus" : "";
            if (name.empty()) { s.kind = Kind::other; name = d.text ? "subtitles or teletext" : "private data"; }
            break;
        default: s.kind = Kind::other; name = "data"; break;
    }
    s.label = name + " (stream type " + Hex(type, 2) + ", PID " + std::to_string(pid) + (d.language.empty() ? "" : ", " + d.language) + ")";
    s.format.name = s.label;
    return s;
}
arken::audio::v1::Audio TransportStream(Context& ctx) {
    const View v = ctx.file;
    ctx.add("container", "mpegts");
    const auto framing = Detect(v);
    if (!framing.size) Fail("wrong_magic", "The file is not an MPEG transport stream (no run of 188, 192 or 204-byte packets).");
    ctx.add("packet_bytes", std::uint64_t(framing.size));
    const std::size_t normal = framing.size == 192 ? 4 : 0;
    ctx.count("leading_bytes_skipped", framing.first >= normal ? framing.first - normal : framing.first);

    // First walk: program tables, wherever they are in the file.
    struct Program { std::uint32_t number = 0, pid = 0; std::vector<Stream> streams; std::vector<unsigned> types; };
    std::vector<Program> programs;
    Sections pat;
    std::map<std::uint32_t, Sections> maps;
    std::uint64_t packets = 0, skipped = 0, badTables = 0, transportErrors = 0;
    std::vector<std::uint32_t> changed;
    std::size_t streamCount = 0;
    const auto valid = [&](View s) {
        if (s.size >= 12 && !Crc32Mpeg(s, 0, s.size)) return (s[5] & 1u) != 0; // current, not announced
        ++badTables;
        return false;
    };
    const auto readPat = [&](View s) {
        if (s[0] != 0 || !valid(s)) return;
        for (std::size_t p = 8; p + 4 <= s.size - 4; p += 4) {
            const std::uint32_t number = s.be16(p), pid = s.be16(p + 2) & 0x1fffu;
            if (!number || !pid) continue;
            if (std::any_of(programs.begin(), programs.end(), [&](const Program& q) { return q.number == number; })) continue;
            if (programs.size() >= ctx.limits.maximumStreams) Fail("stream_limit", "The transport stream declares more programs than this conversion admits.");
            programs.push_back({number, pid, {}, {}});
            maps[pid];
        }
    };
    const auto readPmt = [&](std::uint32_t pid, View s) {
        if (s[0] != 2 || !valid(s)) return;
        const std::uint32_t number = s.be16(3);
        const auto program = std::find_if(programs.begin(), programs.end(), [&](const Program& q) { return q.pid == pid && q.number == number; });
        if (program == programs.end()) return;
        const std::size_t end = s.size - 4;
        std::size_t p = 12 + std::size_t(s.be16(10) & 0x0fffu);
        if (p > end) {
            ++badTables;
            return;
        }
        const bool bluray = framing.size == 192 || ReadDescriptors(s, 12, p).hdmv;
        while (end - p >= 5) {
            const unsigned type = s[p];
            const std::uint32_t elementary = s.be16(p + 1) & 0x1fffu;
            const std::size_t info = s.be16(p + 3) & 0x0fffu;
            p += 5;
            if (info > end - p) {
                ++badTables;
                break;
            }
            std::size_t known = 0;
            while (known < program->streams.size() && program->streams[known].id != elementary) ++known;
            if (known < program->streams.size()) {
                if (program->types[known] != type && changed.size() < ctx.limits.maximumStreams) changed.push_back(elementary);
            } else {
                if (++streamCount > ctx.limits.maximumStreams) Fail("stream_limit", "The transport stream declares more streams than this conversion admits.");
                program->streams.push_back(Describe(type, elementary, ReadDescriptors(s, p, p + info), bluray));
                program->types.push_back(type);
            }
            p += info;
        }
    };
    // Tables may precede the PAT in a cut file, so the PMT packets are read in a second pass.
    Walk(ctx, framing, true, skipped, [&](const Packet& packet) {
        ++packets;
        if (packet.error) ++transportErrors;
        else if (packet.pid == 0 && packet.hasPayload) pat.push(v, packet, readPat);
    });
    std::uint64_t ignored = 0;
    if (!programs.empty())
        Walk(ctx, framing, false, ignored, [&](const Packet& packet) {
            if (packet.error || !packet.hasPayload || packet.scrambled) return;
            const auto it = maps.find(packet.pid);
            if (it != maps.end()) it->second.push(v, packet, [&](View s) { readPmt(packet.pid, s); });
        });
    ctx.add("packets", packets);
    ctx.count("skipped_container_bytes", skipped);
    ctx.count("transport_errors", transportErrors);
    ctx.count("damaged_tables", badTables);
    std::vector<Stream> streams;
    for (const auto& program : programs)
        for (const auto& s : program.streams)
            if (std::none_of(streams.begin(), streams.end(), [&](const Stream& known) { return known.id == s.id; })) streams.push_back(s);
    if (streams.empty()) Fail("no_program_map", "The transport stream has no readable program tables (PAT and PMT).");
    ctx.add("programs", programs.size());
    // Some writers declare MPEG audio as private data without descriptors; its PES stream id tells.
    std::uint64_t undeclared = 0;
    const auto isPrivate = [](const Stream& s) { return s.kind == Kind::other && s.label.starts_with("private data (stream type 0x06"); };
    if (std::any_of(streams.begin(), streams.end(), isPrivate)) {
        std::map<std::uint32_t, unsigned> firstId;
        Walk(ctx, framing, false, ignored, [&](const Packet& packet) {
            if (packet.error || packet.scrambled || !packet.start || !packet.hasPayload || packet.end - packet.payload < 4) return;
            if (v.be24(packet.payload) == 1 && firstId.size() < 8192) firstId.try_emplace(packet.pid, v[packet.payload + 3]);
        });
        for (auto& s : streams) {
            const auto it = firstId.find(s.id);
            if (!isPrivate(s) || it == firstId.end() || it->second < 0xc0 || it->second > 0xdf) continue;
            s.kind = Kind::audio;
            s.format.codec = Codec::mpeg;
            s.label = "MPEG audio (stream type 0x06, PID " + std::to_string(s.id) + ")";
            ++undeclared;
        }
    }
    ctx.count("audio_found_in_private_data", undeclared);
    const auto& chosen = Select(ctx, streams);
    if (std::find(changed.begin(), changed.end(), chosen.id) != changed.end())
        Fail("unsupported_variant", "The audio track changes its codec inside the transport stream.");

    // Last walk: reassemble the PES packets of the chosen PID.
    Elementary track;
    std::vector<std::uint8_t> head; // a PES header split over packets
    bool inPes = false, headerDone = false, bounded = false;
    std::uint64_t remaining = 0, pes = 0, repeats = 0, before = 0, excess = 0, breaks = 0;
    int counter = -1;
    bool repeated = false;
    const auto finish = [&] {
        if (inPes && !headerDone) ctx.damage("truncated", "An audio PES packet ends inside its header.");
        else if (inPes && bounded && remaining) ctx.damage("truncated", "An audio PES packet is shorter than it declares.");
        inPes = false;
    };
    Walk(ctx, framing, false, ignored, [&](const Packet& packet) {
        if (packet.pid != chosen.id) return;
        if (packet.error) {
            ctx.damage("corrupt_stream", "An audio transport packet is marked or found damaged.");
            return;
        }
        if (packet.discontinuity) counter = -1;
        if (!packet.hasPayload) return;
        if (packet.scrambled) Fail("encrypted", "The audio track is scrambled.");
        if (counter >= 0) {
            if (int(packet.counter) == counter && !repeated && !packet.discontinuity) {
                repeated = true; // one retransmission of each packet is allowed
                ++repeats;
                return;
            }
            if (int(packet.counter) != ((counter + 1) & 15)) {
                ++breaks;
                ctx.damage("corrupt_stream", "Audio transport packets are missing (continuity counter).");
            }
        }
        repeated = false;
        counter = int(packet.counter);
        std::size_t p = packet.payload;
        if (packet.start) {
            finish();
            inPes = true;
            headerDone = false;
            head.clear();
            ++pes;
        } else if (!inPes) {
            before += packet.end - p; // the capture starts inside a PES packet
            return;
        }
        if (!headerDone) {
            const auto need = [&](std::size_t count) {
                while (head.size() < count && p < packet.end) head.push_back(v[p++]);
                return head.size() >= count;
            };
            if (!need(9)) return;
            if (head[0] || head[1] || head[2] != 1 || (head[6] & 0xc0u) != 0x80u) {
                ctx.damage("corrupt_stream", "An audio PES packet has a malformed header.");
                inPes = false;
                return;
            }
            if (head[6] & 0x30u) Fail("encrypted", "The audio track is scrambled.");
            const std::size_t header = 9 + std::size_t(head[8]);
            if (!need(header)) return;
            const std::uint64_t declared = (std::uint64_t(head[4]) << 8) | head[5];
            bounded = declared != 0;
            if (bounded && declared + 6 < header) {
                ctx.damage("corrupt_stream", "An audio PES packet has a malformed header.");
                inPes = false;
                return;
            }
            remaining = bounded ? declared + 6 - header : 0;
            headerDone = true;
            track.begin(ctx);
        }
        std::uint64_t take = packet.end - p;
        if (bounded && take > remaining) {
            excess += take - remaining;
            take = remaining;
        }
        track.extend(ctx, p, take);
        if (bounded) remaining -= take;
    });
    finish();
    ctx.add("pes_packets", pes);
    ctx.count("repeated_packets_ignored", repeats);
    ctx.count("continuity_breaks", breaks);
    ctx.count("leading_audio_bytes_ignored", before);
    ctx.count("excess_pes_bytes_ignored", excess);
    return DecodeAudio(ctx, chosen.format, track);
}
}
}
Result DecodeMpegTs(std::span<const std::byte> source, const Options& options, const Limits& limits) noexcept {
    return detail::Run(source, options, limits, detail::TransportStream);
}
} // namespace arken::fmt::avcontainers
