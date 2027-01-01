#ifndef FREEJ_EDITOR_RENDER_H
#define FREEJ_EDITOR_RENDER_H
#include "delivery.h"
#include "gpu_options.h"
#include <array>
#include <functional>
#include <variant>
namespace freej_edit {
using EffectInstances=std::vector<std::unique_ptr<FilterInstance>>;
using NativeColorEffect=std::array<int,8>;
struct NativeGaussianEffect {unsigned radius;};
using NativeEffect=std::variant<NativeColorEffect,NativeGaussianEffect>;
bool editor_gpu_effects_enabled();
std::optional<NativeEffect> prepare_native_effect(const Effect &effect,Rational at);
void process_native_effect(const NativeEffect &effect,freej_engine::Frame &frame,const std::function<void()> &check);
EffectInstances effect_instances(const std::vector<Effect> &effects,int width,int height);
void process_effects(const std::vector<Effect> &effects,EffectInstances &instances,
    freej_engine::Frame &frame,Rational project_time,Rational local_time,const std::function<void()> &check);
void fade_picture(freej_engine::Frame &frame,Rational gain,const std::function<void()> &check);
std::shared_ptr<freej_engine::CompositionSource> pre_title_effect_source(const Project &project,
    std::shared_ptr<freej_engine::CompositionSource> source,int width,int height);
std::shared_ptr<freej_engine::CompositionSource> effect_source(const Project &project,std::shared_ptr<freej_engine::CompositionSource> source);
std::shared_ptr<freej_engine::CompositionSource> effect_source(const Project &project,
    std::shared_ptr<freej_engine::CompositionSource> source,int width,int height);
Json export_rgba_frame(const Project &project,const std::filesystem::path &output,Rational time,
                       bool premultiplied);
Json swatch(const Project &project,const std::filesystem::path &output,std::int64_t frame);
// Bound to one immutable project/layout. Both consumers use the same text
// placement, clipping and raster sampling.
class SequenceText {
public:
  virtual ~SequenceText()=default;
  virtual freej_engine::FrameLease paint(Rational,freej_engine::FrameLease,const std::function<void()> &)=0;
  virtual std::vector<freej_engine::FrameLease> freeze(Rational,const std::function<void()> &,std::uint64_t &)=0;
};
std::unique_ptr<SequenceText> sequence_text(const Project&,const SequenceLayout&,bool transparent);
std::shared_ptr<freej_engine::CompositionSource> title_source(const Project &project,const SequenceLayout &layout,
    std::shared_ptr<freej_engine::CompositionSource> source,bool transparent=false);
std::shared_ptr<freej_engine::CompositionSource> sequence_source(const Project &project,
    const SequenceLayout &layout,bool delivery_color,bool include_audio=true,bool transparent=false);
std::shared_ptr<freej_engine::CompositionSource> sequence_source(const Project &project,
    const SequenceLayout &layout,bool delivery_color,bool include_audio,bool transparent,freej_media::DecodeUse decode_use);
std::shared_ptr<freej_engine::CompositionSource> review_picture_source(const Project &project,const SequenceLayout &layout,
    bool transparent=false);
std::shared_ptr<freej_engine::CompositionSource> review_picture_source(const Project &project,const SequenceLayout &layout,
    bool transparent,freej_media::DecodeUse decode_use);
// Project must outlive the context-local source and its settled preparation.
std::shared_ptr<freej_engine::CompositionSource> project_source(const Project &project);
std::shared_ptr<freej_engine::CompositionSource> project_source(const Project &project,
    std::shared_ptr<const AudioData> audio);
std::shared_ptr<freej_engine::CompositionSource> delivery_source(const Project &project,bool delivery_color);
std::size_t delivery_pixel(const DeliveryVideo &video,int x,int y);
// A live show supplies an already composited native viewport. The muxer takes
// one completed tick at a time, with the same sample intervals as a saved edit.
using DeliveryTick = std::function<freej_engine::CompletedComposition(const freej_engine::CompositionRequest &)>;
void check_render_destination(const Project &project,const std::filesystem::path &output);
Json render_show_delivery(const Project &project,const std::filesystem::path &output,DeliveryPreset preset,
                          const DeliveryTick &tick,const std::function<void()> &check_inputs,
                          const std::function<bool()> &cancelled,GpuMode gpu_mode);

Json render(const Project &project,const std::filesystem::path &output,
            const std::function<bool()> &cancelled={},DeliveryPreset preset=DeliveryPreset::reference,
            const ExportGpuOptions &gpu={});
Json render_command(const Project &project,const std::filesystem::path &output);
Json render_command(const Project &project,const std::filesystem::path &output,DeliveryPreset preset,
                    const ExportGpuOptions &gpu={});
Json render_range(const Project &project,const std::filesystem::path &output,
                  std::int64_t first,std::int64_t end,const std::function<bool()> &cancelled={},
                  std::stop_token interruption={},const ExportGpuOptions &gpu={});
Json preview(const Project &project,const std::filesystem::path &output,const std::string &cut,
             std::int64_t context,const std::function<bool()> &cancelled={});
Json preview_command(const Project &project,const std::filesystem::path &output,const std::string &cut,std::int64_t context);
Json preview_edge(const Project &project,const std::filesystem::path &output,const std::string &cut,
                  std::int64_t context,const std::function<bool()> &cancelled,const std::string &edge,
                  std::stop_token interruption={},const ExportGpuOptions &gpu={});
Json preview_edge_command(const Project &project,const std::filesystem::path &output,const std::string &cut,
                          std::int64_t context,const std::string &edge,const ExportGpuOptions &gpu={});
Json patch_project(const std::filesystem::path &project,const std::filesystem::path &patch,bool dry_run);
Json apply_project_patch(const std::filesystem::path &project,const Json &patch,bool dry_run);
}
#endif
