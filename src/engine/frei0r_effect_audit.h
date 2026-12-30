#pragma once

#include "still_effect_audit.h"
#include <frei0r/bundle.h>
#include <array>

namespace freej_engine {

enum class AuditedFilter { none, invert0r, sobel };
enum class Frei0rBundle { native, wasi };

struct AuditedProvider {
  const char *id;
  AuditedFilter filter;
  int minor_version;
};

inline constexpr std::array audited_providers{
  AuditedProvider{"invert0r", AuditedFilter::invert0r, 9},
  AuditedProvider{"sobel", AuditedFilter::sobel, 2},
};

struct EffectAudit {
  AuditedFilter filter = AuditedFilter::none;
  const char *status;
};

constexpr bool audited_effect_archive(Frei0rBundle bundle, std::string_view digest) {
  if (bundle == Frei0rBundle::native) return audited_still_archive(digest);
  // This is the complete debug-stripped WASI archive used at link time.
  return digest == "97f67bb8f05f923f09bcf29c5409f22c96c71b5d9f9128c913530d08e46cc05c";
}

inline EffectAudit audit_effect(Frei0rBundle bundle, std::string_view digest,
                                const void *selected, const f0r_plugin_info_t &info) {
  if (!audited_effect_archive(bundle, digest)) return {AuditedFilter::none, "unverified-archive"};
  if (!selected) return {AuditedFilter::none, "missing-provider"};
  for (const auto &provider : audited_providers) {
    const auto *descriptor = f0r_bundle_plugin_by_id(provider.id);
    if (descriptor != selected) continue;
    if (descriptor->descriptor_size != F0R_PLUGIN_DESCRIPTOR_SIZE ||
        descriptor->descriptor_version != F0R_PLUGIN_DESCRIPTOR_VERSION ||
        !descriptor->id || std::string_view(descriptor->id) != provider.id ||
        !descriptor->update || descriptor->update2 ||
        info.plugin_type != F0R_PLUGIN_TYPE_FILTER || info.num_params != 0 ||
        info.color_model != F0R_COLOR_MODEL_RGBA8888 || info.frei0r_version != FREI0R_MAJOR_VERSION ||
        info.major_version != 0 || info.minor_version != provider.minor_version)
      return {AuditedFilter::none, "provider-contract"};
    return {provider.filter, "eligible"};
  }
  return {AuditedFilter::none, "unverified-provider"};
}

} // namespace freej_engine
