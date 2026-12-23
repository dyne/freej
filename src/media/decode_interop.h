#pragma once
namespace freej_media {
// Pinned SDL 3.4.20 public GPU API has no external image/modifier import or
// external semaphore handoff. Descriptive device strings cannot prove identity.
__attribute__((visibility("hidden"))) inline constexpr const char *decode_import_reason="sdl-gpu-public-import-unavailable";
__attribute__((visibility("hidden"))) inline constexpr bool decode_direct_import_supported=false;
}
