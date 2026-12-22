#include "arken_fmt_pdf_v1/crypto.hpp"
#include <algorithm>
#include <array>
#include <vector>

namespace arken::fmt::pdf::detail {
namespace {
using U8 = std::uint8_t;
using U32 = std::uint32_t;
using U64 = std::uint64_t;
U8 At(std::string_view s, std::size_t i) { return static_cast<U8>(s[i]); }
U32 Rotl(U32 v, unsigned n) { return (v << n) | (v >> (32 - n)); }
U32 Rotr(U32 v, unsigned n) { return (v >> n) | (v << (32 - n)); }
U64 Rotr64(U64 v, unsigned n) { return (v >> n) | (v << (64 - n)); }

// Appends 0x80, zeros and the bit length so the size is a multiple of `block`.
std::string Padded(std::string_view data, std::size_t block, std::size_t lengthBytes, bool bigEndian) {
    std::string out(data);
    out.push_back(static_cast<char>(0x80));
    while (out.size() % block != block - lengthBytes) out.push_back('\0');
    const U64 bits = U64(data.size()) * 8;
    for (std::size_t i = 0; i < lengthBytes; ++i) {
        const std::size_t place = bigEndian ? lengthBytes - 1 - i : i;
        out.push_back(place < 8 ? static_cast<char>((bits >> (8 * place)) & 0xff) : '\0');
    }
    return out;
}
constexpr std::array<U32, 64> kMd5 = {
    0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
    0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
    0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
    0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
    0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
    0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
    0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
    0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
constexpr std::array<U64, 80> kSha512 = {
    0x428a2f98d728ae22, 0x7137449123ef65cd, 0xb5c0fbcfec4d3b2f, 0xe9b5dba58189dbbc, 0x3956c25bf348b538,
    0x59f111f1b605d019, 0x923f82a4af194f9b, 0xab1c5ed5da6d8118, 0xd807aa98a3030242, 0x12835b0145706fbe,
    0x243185be4ee4b28c, 0x550c7dc3d5ffb4e2, 0x72be5d74f27b896f, 0x80deb1fe3b1696b1, 0x9bdc06a725c71235,
    0xc19bf174cf692694, 0xe49b69c19ef14ad2, 0xefbe4786384f25e3, 0x0fc19dc68b8cd5b5, 0x240ca1cc77ac9c65,
    0x2de92c6f592b0275, 0x4a7484aa6ea6e483, 0x5cb0a9dcbd41fbd4, 0x76f988da831153b5, 0x983e5152ee66dfab,
    0xa831c66d2db43210, 0xb00327c898fb213f, 0xbf597fc7beef0ee4, 0xc6e00bf33da88fc2, 0xd5a79147930aa725,
    0x06ca6351e003826f, 0x142929670a0e6e70, 0x27b70a8546d22ffc, 0x2e1b21385c26c926, 0x4d2c6dfc5ac42aed,
    0x53380d139d95b3df, 0x650a73548baf63de, 0x766a0abb3c77b2a8, 0x81c2c92e47edaee6, 0x92722c851482353b,
    0xa2bfe8a14cf10364, 0xa81a664bbc423001, 0xc24b8b70d0f89791, 0xc76c51a30654be30, 0xd192e819d6ef5218,
    0xd69906245565a910, 0xf40e35855771202a, 0x106aa07032bbd1b8, 0x19a4c116b8d2d0c8, 0x1e376c085141ab53,
    0x2748774cdf8eeb99, 0x34b0bcb5e19b48a8, 0x391c0cb3c5c95a63, 0x4ed8aa4ae3418acb, 0x5b9cca4f7763e373,
    0x682e6ff3d6b2b8a3, 0x748f82ee5defb2fc, 0x78a5636f43172f60, 0x84c87814a1f0ab72, 0x8cc702081a6439ec,
    0x90befffa23631e28, 0xa4506cebde82bde9, 0xbef9a3f7b2c67915, 0xc67178f2e372532b, 0xca273eceea26619c,
    0xd186b8c721c0c207, 0xeada7dd6cde0eb1e, 0xf57d4f7fee6ed178, 0x06f067aa72176fba, 0x0a637dc5a2c898a6,
    0x113f9804bef90dae, 0x1b710b35131c471b, 0x28db77f523047d84, 0x32caab7b40c72493, 0x3c9ebe0a15c9bebc,
    0x431d67c49c100d4c, 0x4cc5d4becb3e42b6, 0x597f299cfc657e2a, 0x5fcb6fab3ad6faec, 0x6c44198c4a475817};

U8 Double(U8 v) { return static_cast<U8>((v << 1) ^ ((v & 0x80) ? 0x1b : 0)); }
U8 Multiply(U8 a, U8 b) {
    U8 r = 0;
    for (; b; b = static_cast<U8>(b >> 1), a = Double(a))
        if (b & 1) r ^= a;
    return r;
}
struct SBoxes { std::array<U8, 256> forward{}, inverse{}; };
constexpr SBoxes MakeSBoxes() {
    SBoxes boxes;
    U8 p = 1, q = 1;
    do { // p runs over the field by multiplying with 3, q by its inverse
        p = static_cast<U8>(p ^ (p << 1) ^ ((p & 0x80) ? 0x1b : 0));
        q = static_cast<U8>(q ^ (q << 1));
        q = static_cast<U8>(q ^ (q << 2));
        q = static_cast<U8>(q ^ (q << 4));
        if (q & 0x80) q ^= 0x09;
        const auto rot = [&](int n) { return static_cast<U8>((q << n) | (q >> (8 - n))); };
        const U8 x = static_cast<U8>(q ^ rot(1) ^ rot(2) ^ rot(3) ^ rot(4) ^ 0x63);
        boxes.forward[p] = x;
        boxes.inverse[x] = p;
    } while (p != 1);
    boxes.forward[0] = 0x63;
    boxes.inverse[0x63] = 0;
    return boxes;
}
constexpr SBoxes kBoxes = MakeSBoxes();
struct Aes {
    std::array<std::array<U8, 16>, 15> round{};
    unsigned rounds = 10;
    explicit Aes(std::string_view key) {
        const std::size_t words = key.size() / 4; // 4 or 8
        rounds = static_cast<unsigned>(words + 6);
        std::vector<std::array<U8, 4>> w(4 * (rounds + 1));
        for (std::size_t i = 0; i < words; ++i)
            for (std::size_t j = 0; j < 4; ++j) w[i][j] = At(key, 4 * i + j);
        U8 constant = 1;
        for (std::size_t i = words; i < w.size(); ++i) {
            auto t = w[i - 1];
            if (i % words == 0) {
                t = {static_cast<U8>(kBoxes.forward[t[1]] ^ constant), kBoxes.forward[t[2]], kBoxes.forward[t[3]], kBoxes.forward[t[0]]};
                constant = Double(constant);
            } else if (words > 6 && i % words == 4) {
                for (auto& b : t) b = kBoxes.forward[b];
            }
            for (std::size_t j = 0; j < 4; ++j) w[i][j] = static_cast<U8>(w[i - words][j] ^ t[j]);
        }
        for (std::size_t i = 0; i < w.size(); ++i)
            for (std::size_t j = 0; j < 4; ++j) round[i / 4][4 * (i % 4) + j] = w[i][j];
    }
    void add(std::array<U8, 16>& s, unsigned r) const {
        for (std::size_t i = 0; i < 16; ++i) s[i] ^= round[r][i];
    }
    void encrypt(std::array<U8, 16>& s) const {
        add(s, 0);
        for (unsigned r = 1; r <= rounds; ++r) {
            std::array<U8, 16> t{};
            for (std::size_t c = 0; c < 4; ++c)
                for (std::size_t i = 0; i < 4; ++i) t[4 * c + i] = kBoxes.forward[s[4 * ((c + i) % 4) + i]];
            s = t;
            if (r != rounds)
                for (std::size_t c = 0; c < 4; ++c) {
                    const U8 a = t[4 * c], b = t[4 * c + 1], d = t[4 * c + 2], e = t[4 * c + 3], all = static_cast<U8>(a ^ b ^ d ^ e);
                    s[4 * c] = static_cast<U8>(a ^ all ^ Double(static_cast<U8>(a ^ b)));
                    s[4 * c + 1] = static_cast<U8>(b ^ all ^ Double(static_cast<U8>(b ^ d)));
                    s[4 * c + 2] = static_cast<U8>(d ^ all ^ Double(static_cast<U8>(d ^ e)));
                    s[4 * c + 3] = static_cast<U8>(e ^ all ^ Double(static_cast<U8>(e ^ a)));
                }
            add(s, r);
        }
    }
    struct Inverse { std::array<U8, 256> m9{}, m11{}, m13{}, m14{}; };
    static Inverse MakeInverse() {
        Inverse t;
        for (unsigned i = 0; i < 256; ++i) {
            const U8 v = static_cast<U8>(i);
            t.m9[i] = Multiply(v, 9); t.m11[i] = Multiply(v, 11); t.m13[i] = Multiply(v, 13); t.m14[i] = Multiply(v, 14);
        }
        return t;
    }
    void decrypt(std::array<U8, 16>& s, const Inverse& m) const {
        add(s, rounds);
        for (unsigned r = rounds; r-- > 0;) {
            std::array<U8, 16> t{};
            for (std::size_t c = 0; c < 4; ++c)
                for (std::size_t i = 0; i < 4; ++i) t[4 * ((c + i) % 4) + i] = kBoxes.inverse[s[4 * c + i]];
            s = t;
            add(s, r);
            if (r)
                for (std::size_t c = 0; c < 4; ++c) {
                    const U8 a = s[4 * c], b = s[4 * c + 1], d = s[4 * c + 2], e = s[4 * c + 3];
                    s[4 * c] = static_cast<U8>(m.m14[a] ^ m.m11[b] ^ m.m13[d] ^ m.m9[e]);
                    s[4 * c + 1] = static_cast<U8>(m.m9[a] ^ m.m14[b] ^ m.m11[d] ^ m.m13[e]);
                    s[4 * c + 2] = static_cast<U8>(m.m13[a] ^ m.m9[b] ^ m.m14[d] ^ m.m11[e]);
                    s[4 * c + 3] = static_cast<U8>(m.m11[a] ^ m.m13[b] ^ m.m9[d] ^ m.m14[e]);
                }
        }
    }
};
constexpr unsigned char kPad[33] = "\x28\xBF\x4E\x5E\x4E\x75\x8A\x41\x64\x00\x4E\x56\xFF\xFA\x01\x08"
                                   "\x2E\x2E\x00\xB6\xD0\x68\x3E\x80\x2F\x0C\xA9\xFE\x64\x53\x69\x7A";
std::string Pad() { return std::string(reinterpret_cast<const char*>(kPad), 32); }

// ISO 32000-2 algorithm 2.B with an empty password.
std::string Hash2B(std::string_view salt, int revision) {
    std::string k = Sha256(salt);
    if (revision < 6) return k;
    for (unsigned i = 0;; ++i) {
        std::string k1;
        k1.reserve(k.size() * 64);
        for (int j = 0; j < 64; ++j) k1 += k;
        const auto e = AesCbcEncrypt(std::string_view(k).substr(0, 16), std::string_view(k).substr(16, 16), k1);
        unsigned sum = 0;
        for (std::size_t j = 0; j < 16; ++j) sum += At(e, j);
        k = sum % 3 == 0 ? Sha256(e) : Sha512(e, sum % 3 == 1);
        if (i >= 63 && At(e, e.size() - 1) <= i - 31) break; // round number i+1 >= 64, last byte <= round - 32
    }
    return k.substr(0, 32);
}
}

std::string Md5(std::string_view data) {
    const auto m = Padded(data, 64, 8, false);
    std::array<U32, 4> h = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    constexpr unsigned shifts[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};
    for (std::size_t p = 0; p < m.size(); p += 64) {
        U32 w[16];
        for (std::size_t i = 0; i < 16; ++i)
            w[i] = U32(At(m, p + 4 * i)) | U32(At(m, p + 4 * i + 1)) << 8 | U32(At(m, p + 4 * i + 2)) << 16 | U32(At(m, p + 4 * i + 3)) << 24;
        U32 a = h[0], b = h[1], c = h[2], d = h[3];
        for (unsigned i = 0; i < 64; ++i) {
            U32 f = 0;
            unsigned g = 0;
            switch (i / 16) {
                case 0: f = (b & c) | (~b & d); g = i; break;
                case 1: f = (d & b) | (~d & c); g = (5 * i + 1) % 16; break;
                case 2: f = b ^ c ^ d; g = (3 * i + 5) % 16; break;
                default: f = c ^ (b | ~d); g = (7 * i) % 16; break;
            }
            const U32 next = b + Rotl(a + f + kMd5[i] + w[g], shifts[i / 16][i % 4]);
            a = d; d = c; c = b; b = next;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    }
    std::string out;
    for (const auto v : h)
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>((v >> (8 * i)) & 0xff));
    return out;
}
std::string Sha256(std::string_view data) {
    const auto m = Padded(data, 64, 8, true);
    std::array<U32, 8> h = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    for (std::size_t p = 0; p < m.size(); p += 64) {
        U32 w[64];
        for (std::size_t i = 0; i < 16; ++i)
            w[i] = U32(At(m, p + 4 * i)) << 24 | U32(At(m, p + 4 * i + 1)) << 16 | U32(At(m, p + 4 * i + 2)) << 8 | U32(At(m, p + 4 * i + 3));
        for (std::size_t i = 16; i < 64; ++i)
            w[i] = w[i - 16] + (Rotr(w[i - 15], 7) ^ Rotr(w[i - 15], 18) ^ (w[i - 15] >> 3)) + w[i - 7]
                 + (Rotr(w[i - 2], 17) ^ Rotr(w[i - 2], 19) ^ (w[i - 2] >> 10));
        auto s = h;
        for (std::size_t i = 0; i < 64; ++i) {
            // The SHA-256 constants are the high halves of the first 64 SHA-512 constants.
            const U32 t1 = s[7] + (Rotr(s[4], 6) ^ Rotr(s[4], 11) ^ Rotr(s[4], 25)) + ((s[4] & s[5]) ^ (~s[4] & s[6]))
                         + static_cast<U32>(kSha512[i] >> 32) + w[i];
            const U32 t2 = (Rotr(s[0], 2) ^ Rotr(s[0], 13) ^ Rotr(s[0], 22)) + ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
            s = {t1 + t2, s[0], s[1], s[2], s[3] + t1, s[4], s[5], s[6]};
        }
        for (std::size_t i = 0; i < 8; ++i) h[i] += s[i];
    }
    std::string out;
    for (const auto v : h)
        for (int i = 3; i >= 0; --i) out.push_back(static_cast<char>((v >> (8 * i)) & 0xff));
    return out;
}
std::string Sha512(std::string_view data, bool sha384) {
    const auto m = Padded(data, 128, 16, true);
    std::array<U64, 8> h = {0x6a09e667f3bcc908, 0xbb67ae8584caa73b, 0x3c6ef372fe94f82b, 0xa54ff53a5f1d36f1,
                            0x510e527fade682d1, 0x9b05688c2b3e6c1f, 0x1f83d9abfb41bd6b, 0x5be0cd19137e2179};
    if (sha384)
        h = {0xcbbb9d5dc1059ed8, 0x629a292a367cd507, 0x9159015a3070dd17, 0x152fecd8f70e5939,
             0x67332667ffc00b31, 0x8eb44a8768581511, 0xdb0c2e0d64f98fa7, 0x47b5481dbefa4fa4};
    for (std::size_t p = 0; p < m.size(); p += 128) {
        U64 w[80];
        for (std::size_t i = 0; i < 16; ++i) {
            w[i] = 0;
            for (std::size_t j = 0; j < 8; ++j) w[i] = w[i] << 8 | At(m, p + 8 * i + j);
        }
        for (std::size_t i = 16; i < 80; ++i)
            w[i] = w[i - 16] + (Rotr64(w[i - 15], 1) ^ Rotr64(w[i - 15], 8) ^ (w[i - 15] >> 7)) + w[i - 7]
                 + (Rotr64(w[i - 2], 19) ^ Rotr64(w[i - 2], 61) ^ (w[i - 2] >> 6));
        auto s = h;
        for (std::size_t i = 0; i < 80; ++i) {
            const U64 t1 = s[7] + (Rotr64(s[4], 14) ^ Rotr64(s[4], 18) ^ Rotr64(s[4], 41)) + ((s[4] & s[5]) ^ (~s[4] & s[6])) + kSha512[i] + w[i];
            const U64 t2 = (Rotr64(s[0], 28) ^ Rotr64(s[0], 34) ^ Rotr64(s[0], 39)) + ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
            s = {t1 + t2, s[0], s[1], s[2], s[3] + t1, s[4], s[5], s[6]};
        }
        for (std::size_t i = 0; i < 8; ++i) h[i] += s[i];
    }
    std::string out;
    for (const auto v : h)
        for (int i = 7; i >= 0; --i) out.push_back(static_cast<char>((v >> (8 * i)) & 0xff));
    if (sha384) out.resize(48);
    return out;
}
std::string Rc4(std::string_view key, std::string_view data) {
    std::array<U8, 256> s{};
    for (unsigned i = 0; i < 256; ++i) s[i] = static_cast<U8>(i);
    if (key.empty()) return std::string(data);
    for (unsigned i = 0, j = 0; i < 256; ++i) {
        j = (j + s[i] + At(key, i % key.size())) & 255;
        std::swap(s[i], s[j]);
    }
    std::string out(data);
    unsigned a = 0, b = 0;
    for (auto& c : out) {
        a = (a + 1) & 255;
        b = (b + s[a]) & 255;
        std::swap(s[a], s[b]);
        c = static_cast<char>(static_cast<U8>(c) ^ s[(s[a] + s[b]) & 255]);
    }
    return out;
}
std::string AesCbcDecrypt(std::string_view key, std::string_view iv, std::string_view data) {
    if ((key.size() != 16 && key.size() != 32) || iv.size() < 16) return {};
    const Aes aes(key);
    static const Aes::Inverse inverse = Aes::MakeInverse(); // immutable after construction
    std::string out(data.size() / 16 * 16, '\0');
    std::array<U8, 16> previous{}, block{}, cipher{};
    for (std::size_t i = 0; i < 16; ++i) previous[i] = At(iv, i);
    for (std::size_t p = 0; p < out.size(); p += 16) {
        for (std::size_t i = 0; i < 16; ++i) cipher[i] = At(data, p + i);
        block = cipher;
        aes.decrypt(block, inverse);
        for (std::size_t i = 0; i < 16; ++i) out[p + i] = static_cast<char>(block[i] ^ previous[i]);
        previous = cipher;
    }
    return out;
}
std::string AesCbcEncrypt(std::string_view key, std::string_view iv, std::string_view data) {
    if ((key.size() != 16 && key.size() != 32) || iv.size() < 16) return {};
    const Aes aes(key);
    std::string out(data.size() / 16 * 16, '\0');
    std::array<U8, 16> block{};
    for (std::size_t i = 0; i < 16; ++i) block[i] = At(iv, i);
    for (std::size_t p = 0; p < out.size(); p += 16) {
        for (std::size_t i = 0; i < 16; ++i) block[i] ^= At(data, p + i);
        aes.encrypt(block);
        for (std::size_t i = 0; i < 16; ++i) out[p + i] = static_cast<char>(block[i]);
    }
    return out;
}

bool Decryptor::open(const SecurityParameters& parameters) {
    parameters_ = parameters;
    if (parameters.revision >= 5) {
        if (parameters.user.size() < 48 || parameters.userKey.size() < 32) return false;
        const std::string_view u = parameters.user;
        if (Hash2B(u.substr(32, 8), parameters.revision) != u.substr(0, 32)) return false;
        key_ = AesCbcDecrypt(Hash2B(u.substr(40, 8), parameters.revision), std::string(16, '\0'),
                             std::string_view(parameters.userKey).substr(0, 32));
        return true;
    }
    std::string input = Pad();
    input += parameters.owner.substr(0, 32);
    const auto bits = static_cast<U32>(parameters.permissions);
    for (int i = 0; i < 4; ++i) input.push_back(static_cast<char>((bits >> (8 * i)) & 0xff));
    input += parameters.permissionsId;
    if (parameters.revision >= 4 && !parameters.encryptMetadata) input += "\xff\xff\xff\xff";
    const std::size_t length = parameters.revision == 2 ? 5 : std::clamp<std::size_t>(parameters.keyBytes, 5, 16);
    key_ = Md5(input);
    if (parameters.revision >= 3)
        for (int i = 0; i < 50; ++i) key_ = Md5(std::string_view(key_).substr(0, length));
    key_.resize(length);
    if (parameters.revision == 2) return Rc4(key_, Pad()) == parameters.user.substr(0, 32);
    std::string check = Rc4(key_, Md5(Pad() + parameters.permissionsId));
    for (int i = 1; i <= 19; ++i) {
        std::string step = key_;
        for (auto& c : step) c = static_cast<char>(static_cast<U8>(c) ^ i);
        check = Rc4(step, check);
    }
    return parameters.user.size() >= 16 && check == parameters.user.substr(0, 16);
}
std::string Decryptor::decrypt(std::string_view data, U32 number, U32 generation, bool isString) const {
    const auto cipher = isString ? parameters_.strings : parameters_.streams;
    if (cipher == Cipher::identity) return std::string(data);
    std::string key = key_;
    if (parameters_.revision < 5) {
        for (int i = 0; i < 3; ++i) key.push_back(static_cast<char>((number >> (8 * i)) & 0xff));
        for (int i = 0; i < 2; ++i) key.push_back(static_cast<char>((generation >> (8 * i)) & 0xff));
        if (cipher == Cipher::aes) key += "sAlT";
        const auto size = std::min<std::size_t>(16, key_.size() + 5);
        key = Md5(key).substr(0, size);
    }
    if (cipher == Cipher::rc4) return Rc4(key, data);
    if (key.size() != 16 && key.size() != 32) return {}; // AES keys are always whole
    if (data.size() < 32) return {}; // an initialization vector and at least one block
    auto out = AesCbcDecrypt(key, data.substr(0, 16), data.substr(16));
    const auto padding = static_cast<U8>(out.back());
    return padding >= 1 && padding <= 16 ? out.substr(0, out.size() - padding) : out;
}
} // namespace arken::fmt::pdf::detail
