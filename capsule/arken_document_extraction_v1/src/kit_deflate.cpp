#include "../kit.hpp"
#include "detail.hpp"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>

// Private instantiations of stb_image's zlib inflater (caller-owned output, as in
// inflate.cpp) and stb_image_write's zlib compressor. Both are memory-only and
// every other codec is compiled out or unused.
namespace {
// stb_image_write neither checks nor reports a failed allocation. Its blocks are
// therefore linked into the list of the scope that called it: a failure throws
// and the scope frees every block. The thread-local pointer is set only while
// one compression runs, so no state outlives a call.
struct alignas(std::max_align_t) CompressorBlock {CompressorBlock *previous,*next;};
class CompressorScope {
public:
    CompressorScope():outer_(current) {head_.previous=head_.next=&head_;current=this;}
    ~CompressorScope() {
        while(head_.next!=&head_)Free(head_.next+1);
        current=outer_;
    }
    CompressorScope(const CompressorScope&)=delete;
    CompressorScope& operator=(const CompressorScope&)=delete;
    static void* Resize(void* old,std::size_t size) {
        auto* block=old?static_cast<CompressorBlock*>(old)-1:nullptr;
        if(block)Unlink(block);
        auto* resized=static_cast<CompressorBlock*>(std::realloc(block,sizeof(CompressorBlock)+size));
        if(!resized) {if(block)Link(block);throw std::bad_alloc();}
        Link(resized);
        return resized+1;
    }
    static void Free(void* old) {
        if(!old)return;
        auto* block=static_cast<CompressorBlock*>(old)-1;
        Unlink(block);
        std::free(block);
    }
private:
    static void Link(CompressorBlock* block) {
        auto& head=current->head_;
        block->previous=&head;block->next=head.next;
        head.next->previous=block;head.next=block;
    }
    static void Unlink(CompressorBlock* block) {block->previous->next=block->next;block->next->previous=block->previous;}
    static thread_local CompressorScope* current;
    CompressorBlock head_{};
    CompressorScope* outer_;
};
thread_local CompressorScope* CompressorScope::current=nullptr;
}

#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_SIMD
#define STBI_NO_LINEAR
#define STBI_NO_THREAD_LOCALS
#define STBI_NO_FAILURE_STRINGS
#define STBI_MAX_DIMENSIONS 8192
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBIW_MALLOC(size) CompressorScope::Resize(nullptr,std::size_t(size))
#define STBIW_REALLOC(pointer,size) CompressorScope::Resize(pointer,std::size_t(size))
#define STBIW_FREE(pointer) CompressorScope::Free(pointer)
#define STBIW_ASSERT(condition) ((void)0)
#if defined(__GNUC__)
// Vendored code: unused static API functions, C-style aggregate initialization
// and the GCC false positive described in arken_image_codecs_v1/src/raster.cpp.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#if !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#endif
#include <stb_image.h>
#include <stb_image_write.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace arken::document::v1::kit {
std::uint32_t Crc32(Bytes bytes,std::uint32_t previous) noexcept {
    static constexpr auto table=[] {
        std::array<std::uint32_t,256> t{};
        for(std::uint32_t i=0;i<256;++i) {
            auto c=i;
            for(int k=0;k<8;++k)c=(c&1)?0xedb88320u^(c>>1):c>>1;
            t[i]=c;
        }
        return t;
    }();
    auto c=~previous;
    for(const auto b:bytes)c=table[(c^std::to_integer<std::uint32_t>(b))&0xff]^(c>>8);
    return ~c;
}

InflateResult Inflate(Bytes input,std::uint64_t maximumOutputBytes,bool admitTrailingBytes) noexcept {
    InflateResult result;
    result.error=detail::Guard([&] {
        // Zero guard bytes keep the inflater's read-ahead inside real memory, so the
        // exact number of consumed bits is observable (see inflate.cpp).
        constexpr std::size_t guard=8;
        // One stored block emits at most 65535 bytes at once and one match 258. An
        // attempt that failed with more room than that left did not run out of
        // output, so it is corrupt and must not be retried with more memory.
        constexpr std::uint64_t slack=65536;
        const auto maximum=std::min(maximumOutputBytes,maximumInflateBytes);
        // Deflate expands at most 1032:1 (258 bytes from two bits).
        const auto reachable=std::uint64_t(input.size())*1032+slack;
        const auto last=std::min(maximum,reachable)+slack;
        std::vector<stbi_uc> source(input.size()+guard,0);
        if(!input.empty())std::memcpy(source.data(),input.data(),input.size());
        auto capacity=std::min(last,std::max<std::uint64_t>(std::uint64_t(input.size())*4,2*slack));
        for(;;) {
            result.bytes={}; // Release the previous attempt first.
            result.bytes.resize(std::size_t(capacity));
            stbi__zbuf z{};
            z.zbuffer=source.data();
            z.zbuffer_end=source.data()+source.size();
            const auto ok=stbi__do_zlib(&z,reinterpret_cast<char*>(result.bytes.data()),int(capacity),0,0);
            const auto produced=std::uint64_t(z.zout-z.zout_start);
            if(produced>maximum)detail::Fail(Error::output_limit);
            if(!ok) {
                if(capacity==last||produced+slack<=capacity)detail::Fail(Error::zip_corrupt_data);
                capacity=std::min(last,capacity*4);
                continue;
            }
            if(z.hit_zeof_once||z.num_bits<0||z.zbuffer>=z.zbuffer_end)detail::Fail(Error::zip_corrupt_data);
            const auto loadedBits=std::uint64_t(z.zbuffer-source.data())*8;
            if(loadedBits<std::uint64_t(z.num_bits))detail::Fail(Error::zip_corrupt_data);
            const auto consumed=(loadedBits-std::uint64_t(z.num_bits)+7)/8;
            if(consumed>input.size()||(!admitTrailingBytes&&consumed!=input.size()))detail::Fail(Error::zip_corrupt_data);
            result.consumed=std::size_t(consumed);
            result.bytes.resize(std::size_t(produced));
            if(result.bytes.capacity()/2>result.bytes.size())result.bytes.shrink_to_fit();
            return;
        }
    });
    if(!result) {result.bytes={};result.consumed=0;}
    return result;
}

BytesResult Deflate(Bytes input,std::uint64_t maximumOutputBytes) noexcept {
    BytesResult result;
    // stb counts in int and may double a buffer holding 9/8 of the input.
    if(input.size()>maximumDeflateSourceBytes) {result.error=Error::source_limit;return result;}
    result.error=detail::Guard([&] {
        if(input.empty()) {
            // stb writes no block at all for empty input; one empty final
            // fixed-Huffman block is the shortest valid stream.
            if(maximumOutputBytes<2)detail::Fail(Error::output_limit);
            result.bytes={std::byte{0x03},std::byte{0x00}};
            return;
        }
        // Candidate matches kept per hash bucket. Part of the output format:
        // changing it changes the bytes of every deflated member.
        constexpr int effort=16;
        const CompressorScope scope;
        int size=0;
        // The input is only read; stb's signature lacks const.
        auto* data=const_cast<unsigned char*>(reinterpret_cast<const unsigned char*>(input.data()));
        const auto* framed=stbi_zlib_compress(data,int(input.size()),&size,effort);
        constexpr int header=2,trailer=4; // zlib CMF/FLG and Adler-32.
        if(!framed||size<=header+trailer)detail::Fail(Error::allocation_failed);
        const auto raw=std::size_t(size-header-trailer);
        if(raw>maximumOutputBytes)detail::Fail(Error::output_limit);
        const auto* first=reinterpret_cast<const std::byte*>(framed)+header;
        result.bytes.assign(first,first+raw);
    });
    if(!result)result.bytes={};
    return result;
}
}
