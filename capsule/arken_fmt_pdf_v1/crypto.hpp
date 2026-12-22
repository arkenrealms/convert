#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace arken::fmt::pdf::detail {
[[nodiscard]] std::string Md5(std::string_view);
[[nodiscard]] std::string Sha256(std::string_view);
[[nodiscard]] std::string Sha512(std::string_view, bool sha384 = false);
[[nodiscard]] std::string Rc4(std::string_view key, std::string_view data);
// data: whole blocks only (a partial tail is ignored). key: 16 or 32 bytes.
[[nodiscard]] std::string AesCbcDecrypt(std::string_view key, std::string_view iv, std::string_view data);
[[nodiscard]] std::string AesCbcEncrypt(std::string_view key, std::string_view iv, std::string_view data);

enum class Cipher : std::uint8_t { identity, rc4, aes };
struct SecurityParameters {
    int version = 0, revision = 0;
    std::size_t keyBytes = 5;
    std::string owner, user, ownerKey, userKey, permissionsId; // O, U, OE, UE, first element of ID
    std::int32_t permissions = 0;
    bool encryptMetadata = true;
    Cipher strings = Cipher::rc4, streams = Cipher::rc4;
};
// Standard security handler, opened with the empty user password only.
class Decryptor {
public:
    // False when the empty user password does not open the file.
    [[nodiscard]] bool open(const SecurityParameters&);
    [[nodiscard]] std::string decrypt(std::string_view data, std::uint32_t number, std::uint32_t generation, bool isString) const;
    [[nodiscard]] Cipher streams() const noexcept { return parameters_.streams; }

private:
    SecurityParameters parameters_;
    std::string key_;
};
} // namespace arken::fmt::pdf::detail
