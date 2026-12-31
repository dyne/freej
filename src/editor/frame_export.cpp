#include "render.h"
#include "sheet.h"

#include "delivery.h"
#include "layout.h"
#include "local_write.h"
#include "../rgba_pixels.h"
#include "../show_request.h"

namespace freej_edit {

freej_preview::Frames preview_frames(std::string_view input) {
  try { return freej_preview::parse_frames(input); }
  catch (const std::invalid_argument &error) { throw Error("invalid_request","/frames",error.what()); }
}

void check_sheet_path(const std::filesystem::path &output) {
  const auto final=std::filesystem::absolute(output);
  if (final.extension()!=".png" ||
      freej_show::check_output(final,freej_show::OutputAccess::new_file).error!=freej_show::OutputError::none)
    throw Error("invalid_request","/output","expected a new .png file in an existing directory");
}

Json publish_sheet(freej_preview::Sheet &sheet,const freej_preview::Frames &frames,
                   const std::filesystem::path &output) {
  auto surface=sheet.finish();
  const auto final=std::filesystem::absolute(output);
  Json::Object report{{"ok",true},{"command","preview"},{"output",final.string()},
      {"width",surface->w},{"height",surface->h},{"frames",Json::Array(frames.begin(),frames.end())}};
  save_layout({std::move(surface),{},{}},final.string());
  return report;
}

Json preview_sheet(const Project &project,const freej_preview::Frames &frames,
                   const std::filesystem::path &output) {
  if (!project.sequence)
    throw Error("unavailable_capability","/project","contact sheets require a version-2 sequence");
  if (frames.back()>=project.output_count())
    throw Error("invalid_request","/frames","preview frame outside the sequence");
  const auto &layout=project.layout();
  const auto identity=delivery_identity(project);
  freej_preview::Sheet sheet(frames,layout.width,layout.height);
  freej_engine::CompositionClock clock({review_picture_source(project,layout)},
      {{unsigned(layout.width),unsigned(layout.height),{0}}});
  // A discontinuous request resets stateful sources and replays from zero.
  // Keep their clock sequential, but let stateless sources skip unsampled ticks.
  const bool sequential=clock.requires_sequential_frames();
  int next=0;
  for (const int frame:frames) {
    if (sequential)
      while (next<frame) clock.evaluate(project.request(next++));
    auto composed=clock.evaluate(project.request(frame));
    sheet.capture(composed->views.front()->pixels.data(),layout.width*4);
    next=frame+1;
  }
  check_delivery_inputs(project);
  if (identity_digest(delivery_identity(project))!=identity_digest(identity))
    throw Error("media_error","/layout","layout inputs changed during preview");
  return publish_sheet(sheet,frames,output);
}

Json export_rgba_frame(const Project &project,const std::filesystem::path &output,Rational time,
                       bool premultiplied) {
  if (!project.sequence)
    throw Error("unavailable_capability","/project","RGBA frame export requires a version-2 sequence");
  if (time<Rational() || !(time<project.finish))
    throw Error("invalid_request","/time","expected a time within the half-open sequence interval");
  const auto extension=output.extension();
  if (extension!=".png" && extension!=".rgba")
    throw Error("invalid_request","/output","expected a new .png or .rgba file");
  if (extension==".png" && premultiplied)
    throw Error("invalid_request","/alpha","PNG requires straight alpha; use .rgba for premultiplied alpha");
  const auto final=std::filesystem::absolute(output);
  if (!std::filesystem::is_directory(final.parent_path()) ||
      std::filesystem::exists(std::filesystem::symlink_status(final)))
    throw Error("invalid_request","/output","expected a new file in an existing directory");

  const auto &layout=project.layout();
  const auto identity=delivery_identity(project);
  const auto ticks=time*project.cadence;
  auto request=project.request(ticks.num/ticks.den);
  request.begin=time;
  request.first_sample=project.sample_at(time);
  freej_engine::CompositionOptions options;
  options.request_at=[&](auto frame,const auto &r) { return project.request(frame,r.epoch); };
  freej_engine::CompositionClock clock({review_picture_source(project,layout,true)},
      {{unsigned(layout.width),unsigned(layout.height),{0}}},options);
  const auto composed=clock.evaluate(request);
  const auto &picture=*composed->views.front();
  const auto stride=std::size_t(layout.width)*4;
  std::string bytes(stride*layout.height,'\0');
  auto *rgba=reinterpret_cast<std::uint8_t *>(bytes.data());
  for (auto pixel:picture.pixels) {
    freej_pixels::pack_rgba(rgba,premultiplied ? freej_pixels::associate(pixel) : pixel);
    rgba+=4;
  }

  check_delivery_inputs(project);
  if (identity_digest(delivery_identity(project))!=identity_digest(identity))
    throw Error("media_error","/layout","layout inputs changed during frame export");
  if (extension==".png") {
    LayoutSurface surface(SDL_CreateSurfaceFrom(layout.width,layout.height,SDL_PIXELFORMAT_RGBA32,
        bytes.data(),int(stride)),SDL_DestroySurface);
    if (!surface) throw Error("output_error","/output",SDL_GetError());
    save_layout({std::move(surface),{},{}},final.string());
  } else {
    publish_local_file(final,bytes,"/output","RGBA frame",false);
  }
  return Json::Object{{"ok",true},{"output",final.string()},{"frame",request.frame},{"time",time.json()},
      {"width",layout.width},{"height",layout.height},{"stride",std::int64_t(stride)},
      {"format",extension==".png" ? "png" : "rgba8"},{"alpha",premultiplied ? "premultiplied" : "straight"}};
}

}
