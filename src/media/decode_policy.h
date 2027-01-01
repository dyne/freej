// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef FREEJ_DECODE_POLICY_H
#define FREEJ_DECODE_POLICY_H

#include "movie_decoder.h"
#include <config.h>
#include <cstdlib>
#include <stdexcept>
#include <string_view>

namespace freej_media {
constexpr DecodeBackend native_decode_backend() {
#if defined(FREEJ_STRICT_STATIC) || defined(__EMSCRIPTEN__)
  return DecodeBackend::software;
#elif defined(_WIN32)
  return DecodeBackend::d3d11va;
#elif defined(__linux__)
  return DecodeBackend::vaapi;
#else
  return DecodeBackend::software;
#endif
}

constexpr const char *decode_backend_name(DecodeBackend backend) {
  switch (backend) {
  case DecodeBackend::vaapi: return "vaapi";
  case DecodeBackend::d3d11va: return "d3d11va";
  default: return "software";
  }
}

inline __attribute__((visibility("hidden"))) MovieDecoder::DecodeOptions decode_options(DecodeUse use) {
  MovieDecoder::DecodeOptions options;
  const auto native = native_decode_backend();
  if (use == DecodeUse::reference || native == DecodeBackend::software)
    return options;
  const char *policy = std::getenv("FREEJ_MOVIE_DECODE");
  if (!policy || std::string_view(policy) == "off")
    return options;
  if (std::string_view(policy) != decode_backend_name(native))
    throw std::invalid_argument(std::string("FREEJ_MOVIE_DECODE expects off or ") + decode_backend_name(native));
  options.backend = native;
  if (const char *device = std::getenv("FREEJ_MOVIE_DEVICE"))
    options.device = device;
  return options;
}
}
#endif
