#ifndef FREEJ_EDITOR_DELIVERY_H
#define FREEJ_EDITOR_DELIVERY_H

#include "project.h"
extern "C" {
#include <libavutil/pixfmt.h>
}

namespace freej_edit {
enum class DeliveryPreset { reference, ffv1_flac, webm_sdr, webm_quality, h264 };
constexpr int flac_sample_bits=24;
constexpr int flac_sample_scale=1<<(flac_sample_bits-1);

struct DeliveryVideo {
  AVColorPrimaries primaries=AVCOL_PRI_BT709;
  AVColorTransferCharacteristic transfer=AVCOL_TRC_BT709;
  Rational sample_aspect{1};
  int width=0, height=0, rotation=0;
};

DeliveryPreset delivery_preset(const std::string &name);
const char *delivery_name(DeliveryPreset preset);
const char *delivery_audio_encoder(DeliveryPreset preset);
bool webm_delivery(DeliveryPreset preset);
DeliveryPreset default_show_delivery();
std::int32_t flac_sample(float sample);
void require_delivery(DeliveryPreset preset,bool check_encoder_registration=true);
Json delivery_capabilities();
Json delivery_preset_list();
int delivery_channels(const Project &project);
DeliveryVideo validate_delivery(const Project &project,DeliveryPreset preset);
Json delivery_identity(const Project &project);
Json legacy_delivery_identity(const Project &project);
std::string identity_digest(const Json &identity);
void check_delivery_inputs(const Project &project);
Json verify_delivery(const Project &project,const std::filesystem::path &artifact, const std::string &target);
}
#endif
