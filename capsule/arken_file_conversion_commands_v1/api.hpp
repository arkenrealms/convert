#pragma once
#include "arken_mcp_protocol_v1/api.hpp"
#include <filesystem>
#include <memory>

namespace arken::file_conversion::commands::v1 {
std::string catalog();
// Markdown catalogue of the format registry (docs/FORMATS.md). Throws std::runtime_error
// naming the offending capsules when the assembled registry is invalid.
std::string formatsMarkdown();
class Session final {
public:
  static std::unique_ptr<Session> open(const std::filesystem::path& authorized_root,std::string& error) noexcept;
  ~Session();
  Session(const Session&)=delete;
  Session& operator=(const Session&)=delete;
  arken::mcp::v1::Json request(std::string_view) noexcept;
private:
  struct Impl;
  explicit Session(std::unique_ptr<Impl>) noexcept;
  std::unique_ptr<Impl> impl_;
};
}
