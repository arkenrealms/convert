#include "internal.hpp"
#include <Bcj2.h>
#include <Bra.h>
#include <Delta.h>
#include <Lzma2Dec.h>
#include <LzmaDec.h>
#include <Ppmd7.h>
#include <algorithm>
#include <array>
#include <limits>
#include <utility>

// Generic folder executor on the SDK's codec primitives. SzAr_DecodeFolder accepts only the
// coder orders 7-Zip itself writes, with at most one filter; this one runs any acyclic graph
// (filter-first order, several filters, filters over stored data) and the encoded header.
namespace arken::fmt::sevenzip::detail {
namespace {
constexpr std::uint64_t maximumTableBytes = 32ull * 1024 * 1024 * 1024; // two million folders with 7-Zip's lc = 3
constexpr std::uint64_t lzmaMemory = 16ull * 1024 * 1024; // above LZMA's largest probability table (lc + lp = 12)

GraphResult Fail(Error error, std::uint64_t method = 0) {
    GraphResult result;
    result.error = error;
    result.method = method;
    return result;
}
std::uint32_t Le32(const std::uint8_t* p) noexcept {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}
struct ByteSource {
    IByteIn vt;
    const std::uint8_t* current;
    const std::uint8_t* end;
    bool overrun;
    static Byte Read(IByteInPtr base) noexcept {
        auto* self = reinterpret_cast<ByteSource*>(const_cast<IByteIn*>(base)); // vt is the first member
        if (self->current != self->end) return *self->current++;
        self->overrun = true;
        return 0;
    }
};

Error FromSdk(SRes code, const Arena& arena) noexcept {
    if (code == SZ_ERROR_MEM) return arena.refused() ? Error::method_memory_limit : Error::allocation_failed;
    return Error::corrupt_data;
}
Error RunLzma(const Coder& coder, Bytes in, std::vector<std::uint8_t>& out) {
    Arena arena(lzmaMemory);
    SizeT produced = out.size(), consumed = in.size();
    ELzmaStatus status = LZMA_STATUS_NOT_SPECIFIED;
    const auto code = LzmaDecode(out.data(), &produced, in.data(), &consumed, coder.props, coder.propsSize, LZMA_FINISH_END, &status, arena.get());
    if (code != SZ_OK) return FromSdk(code, arena);
    const bool finished = status == LZMA_STATUS_FINISHED_WITH_MARK || status == LZMA_STATUS_MAYBE_FINISHED_WITHOUT_MARK;
    return finished && produced == out.size() && consumed == in.size() ? Error::none : Error::corrupt_data;
}
Error RunLzma2(const Coder& coder, Bytes in, std::vector<std::uint8_t>& out) {
    if (coder.propsSize != 1) return Error::corrupt_data;
    Arena arena(lzmaMemory);
    SizeT produced = out.size(), consumed = in.size();
    ELzmaStatus status = LZMA_STATUS_NOT_SPECIFIED;
    const auto code = Lzma2Decode(out.data(), &produced, in.data(), &consumed, coder.props[0], LZMA_FINISH_END, &status, arena.get());
    if (code != SZ_OK) return FromSdk(code, arena);
    return status == LZMA_STATUS_FINISHED_WITH_MARK && produced == out.size() && consumed == in.size() ? Error::none : Error::corrupt_data;
}
Error RunPpmd(const Coder& coder, Bytes in, std::vector<std::uint8_t>& out, const Limits& limits) {
    Arena arena(limits.maximumMethodMemoryBytes);
    CPpmd7 model;
    Ppmd7_Construct(&model);
    if (!Ppmd7_Alloc(&model, Le32(coder.props + 1), arena.get())) return FromSdk(SZ_ERROR_MEM, arena);
    Ppmd7_Init(&model, coder.props[0]);
    ByteSource source{{&ByteSource::Read}, in.data(), in.data() + in.size(), false};
    model.rc.dec.Stream = &source.vt;
    if (!Ppmd7z_RangeDec_Init(&model.rc.dec) || source.overrun) return Error::corrupt_data;
    for (auto& value : out) {
        const int symbol = Ppmd7z_DecodeSymbol(&model);
        if (symbol < 0 || source.overrun) return Error::corrupt_data;
        value = static_cast<std::uint8_t>(symbol);
    }
    return Ppmd7z_RangeDec_IsFinishedOK(&model.rc.dec) && source.current == source.end ? Error::none : Error::corrupt_data;
}
Error RunBcj2(std::span<const Bytes> in, std::vector<std::uint8_t>& out) {
    if ((in[1].size() & 3) || (in[2].size() & 3) || in[0].size() + in[1].size() + in[2].size() != out.size()) return Error::corrupt_data;
    CBcj2Dec decoder;
    for (std::size_t i = 0; i < 4; ++i) {
        decoder.bufs[i] = in[i].data();
        decoder.lims[i] = in[i].data() + in[i].size();
    }
    decoder.dest = out.data();
    decoder.destLim = out.data() + out.size();
    Bcj2Dec_Init(&decoder);
    if (Bcj2Dec_Decode(&decoder) != SZ_OK) return Error::corrupt_data;
    for (std::size_t i = 0; i < 4; ++i)
        if (decoder.bufs[i] != decoder.lims[i]) return Error::corrupt_data;
    return decoder.dest == decoder.destLim && Bcj2Dec_IsMaybeFinished(&decoder) ? Error::none : Error::corrupt_data;
}
// In place. Properties were checked by CheckFolder.
void RunFilter(const Coder& coder, std::vector<std::uint8_t>& data) {
    auto* p = data.data();
    const auto size = data.size();
    const std::uint32_t pc = coder.propsSize == 4 ? Le32(coder.props) : 0;
    switch (coder.method) {
    case 0x03: {
        Byte state[DELTA_STATE_SIZE];
        Delta_Init(state);
        Delta_Decode(state, coder.props[0] + 1u, p, size);
        break;
    }
    case 0x04: case 0x03030103: {
        UInt32 state = Z7_BRANCH_CONV_ST_X86_STATE_INIT_VAL;
        z7_BranchConvSt_X86_Dec(p, size, pc, &state);
        break;
    }
    case 0x05: case 0x03030205: z7_BranchConv_PPC_Dec(p, size, pc); break;
    case 0x06: case 0x03030401: z7_BranchConv_IA64_Dec(p, size, pc); break;
    case 0x07: case 0x03030501: z7_BranchConv_ARM_Dec(p, size, pc); break;
    case 0x08: case 0x03030701: z7_BranchConv_ARMT_Dec(p, size, pc); break;
    case 0x09: case 0x03030805: z7_BranchConv_SPARC_Dec(p, size, pc); break;
    case 0x0a: z7_BranchConv_ARM64_Dec(p, size, pc); break;
    case 0x0b: z7_BranchConv_RISCV_Dec(p, size, pc); break;
    case 0x020302:
        for (std::size_t i = 0; i + 2 <= size; i += 2) std::swap(p[i], p[i + 1]);
        break;
    case 0x020304:
        for (std::size_t i = 0; i + 4 <= size; i += 4) { std::swap(p[i], p[i + 3]); std::swap(p[i + 1], p[i + 2]); }
        break;
    default: break;
    }
}
}

GraphResult CheckFolder(const Streams& streams, const Folder& folder, const Limits& limits, Work& work) {
    std::uint64_t total = 0; // bytes that coders other than in-place filters allocate
    for (std::uint32_t i = 0; i < folder.coders; ++i)
        if (Classify(streams.coders[folder.firstCoder + i].method) == MethodClass::encrypted) return Fail(Error::encrypted);
    for (std::uint32_t i = 0; i < folder.coders; ++i) {
        const auto& coder = streams.coders[folder.firstCoder + i];
        const auto size = streams.unpackSizes[folder.firstCoder + i];
        const auto kind = Classify(coder.method);
        if (kind == MethodClass::unknown) return Fail(Error::unsupported_method, coder.method);
        if (coder.inputs != (kind == MethodClass::bcj2 ? 4u : 1u)) return Fail(Error::unsupported_coder_graph);
        if (size > limits.maximumModelBytes) return Fail(Error::model_limit);
        if (kind != MethodClass::filter) {
            total += size;
            // BCJ2 needs its inputs and its output at once.
            if (total / 2 > limits.maximumModelBytes) return Fail(Error::model_limit);
        }
        if (kind == MethodClass::ppmd) {
            if (coder.propsSize < 5) return Fail(Error::corrupt_data); // py7zr appends two reserved bytes; 7-Zip ignores them
            const auto memory = Le32(coder.props + 1);
            if (coder.props[0] < PPMD7_MIN_ORDER || coder.props[0] > PPMD7_MAX_ORDER || memory < PPMD7_MIN_MEM_SIZE || memory > PPMD7_MAX_MEM_SIZE)
                return Fail(Error::corrupt_data);
            if (std::uint64_t(memory) + 4096 > limits.maximumMethodMemoryBytes) return Fail(Error::method_memory_limit, coder.method);
        } else if (kind == MethodClass::lzma) {
            if (coder.propsSize < 5 || coder.props[0] >= 9 * 5 * 5) return Fail(Error::corrupt_data);
            const unsigned contexts = coder.props[0] % 9u + coder.props[0] / 9u % 5u; // lc + lp
            work.tables += 2 * (1984 + (std::uint64_t(768) << contexts));
            if (work.tables > maximumTableBytes) return Fail(Error::method_memory_limit, coder.method);
        } else if (kind == MethodClass::filter) {
            const bool startOffset = coder.method >= 0x04 && coder.method <= 0x0b;
            const bool admissible = coder.method == 0x03 ? coder.propsSize == 1 : coder.propsSize == 0 || (startOffset && coder.propsSize == 4);
            if (!admissible) return Fail(Error::corrupt_data);
        }
    }
    // A tiny stream can expand to a huge one that is itself slow to decode: what a nested coder
    // reads is held to the bound of a source file.
    for (std::uint32_t i = 0; i < folder.bonds; ++i) {
        const auto& bond = streams.bonds[folder.firstBond + i];
        std::uint32_t reader = 0;
        for (auto input = bond.input; input >= streams.coders[folder.firstCoder + reader].inputs; ++reader) input -= streams.coders[folder.firstCoder + reader].inputs;
        const auto kind = Classify(streams.coders[folder.firstCoder + reader].method);
        if (kind != MethodClass::lzma && kind != MethodClass::lzma2 && kind != MethodClass::ppmd) continue;
        const auto size = streams.unpackSizes[folder.firstCoder + bond.coder];
        if (size > limits.maximumSourceBytes || work.nested > limits.maximumSourceBytes - size) return Fail(Error::model_limit);
        work.nested += size;
    }
    return {};
}

GraphResult RunFolder(const Streams& streams, const Folder& folder, std::span<const Bytes> packed, const Limits& limits) {
    Work work;
    if (auto checked = CheckFolder(streams, folder, limits, work); checked.error != Error::none) return checked;
    // Where each input of the folder comes from: a packed stream or another coder's output.
    constexpr std::uint32_t none = std::numeric_limits<std::uint32_t>::max();
    std::array<std::uint32_t, 32> packOf, coderOf, firstInput;
    packOf.fill(none);
    coderOf.fill(none);
    for (std::uint32_t i = 0; i < folder.packs; ++i) packOf[streams.packInputs[folder.firstPack + i]] = i;
    for (std::uint32_t i = 0; i < folder.bonds; ++i) {
        const auto& bond = streams.bonds[folder.firstBond + i];
        coderOf[bond.input] = bond.coder;
    }
    for (std::uint32_t i = 0, next = 0; i < folder.coders; ++i) {
        firstInput[i] = next;
        next += streams.coders[folder.firstCoder + i].inputs;
    }
    std::array<std::vector<std::uint8_t>, 32> outputs;
    std::array<bool, 32> done{};
    // Every pass runs each coder whose inputs are ready; a pass without progress means a cycle.
    for (bool progress = true; progress;) {
        progress = false;
        for (std::uint32_t c = 0; c < folder.coders; ++c) {
            if (done[c]) continue;
            const auto& coder = streams.coders[folder.firstCoder + c];
            std::array<Bytes, 4> in;
            bool ready = true;
            for (std::uint32_t i = 0; i < coder.inputs && ready; ++i) {
                const auto input = firstInput[c] + i;
                if (packOf[input] != none) in[i] = packed[packOf[input]];
                else if (done[coderOf[input]]) in[i] = outputs[coderOf[input]];
                else ready = false;
            }
            if (!ready) continue;
            const auto size = static_cast<std::size_t>(streams.unpackSizes[folder.firstCoder + c]);
            const auto kind = Classify(coder.method);
            auto& out = outputs[c];
            Error error = Error::none;
            if (kind == MethodClass::copy || kind == MethodClass::filter) {
                if (in[0].size() != size) return Fail(Error::corrupt_data);
                if (packOf[firstInput[c]] != none) out.assign(in[0].begin(), in[0].end());
                else out = std::move(outputs[coderOf[firstInput[c]]]);
                if (kind == MethodClass::filter) RunFilter(coder, out);
            } else {
                out.reserve(size + 1); // never a null pointer for the SDK
                out.resize(size);
                if (kind == MethodClass::lzma) error = RunLzma(coder, in[0], out);
                else if (kind == MethodClass::lzma2) error = RunLzma2(coder, in[0], out);
                else if (kind == MethodClass::ppmd) error = RunPpmd(coder, in[0], out, limits);
                else error = RunBcj2(in, out);
            }
            if (error != Error::none) return Fail(error, coder.method);
            for (std::uint32_t i = 0; i < coder.inputs; ++i) { // each output has exactly one consumer
                const auto input = firstInput[c] + i;
                if (packOf[input] == none) outputs[coderOf[input]] = {};
            }
            done[c] = progress = true;
        }
    }
    for (std::uint32_t c = 0; c < folder.coders; ++c)
        if (!done[c]) return Fail(Error::unsupported_coder_graph);
    GraphResult result;
    result.bytes = std::move(outputs[folder.mainCoder]);
    return result;
}
} // namespace arken::fmt::sevenzip::detail
