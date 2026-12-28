#pragma once
#include <string_view>

namespace freej_engine {
// Exact producer artifact audited with sobel/invert0r at frei0r
// 72dabf9034afa956cd7403cc8aca3bb9fcab7e11. See doc/frei0r-still-audit.md.
// Another compiler, platform or archive needs its own audit. Missing metadata
// and matching plugin names never admit an unaudited build.
constexpr bool audited_still_archive(std::string_view sha256) {
  return sha256 == "c4f562d09f9fce1877981eeb52820b02ec47d306615b79af8d9055ed8bce82f3";
}
}
