#include <plugger.h>
#include <frei0r_freej.h>
#include "../../src/windows/mix.h"
#include "../../src/editor/json.h"
#include <frei0r/bundle.h>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>

using freej_edit::Json;
namespace {
void require(bool ok, const std::string &message) { if (!ok) throw std::runtime_error(message); }
std::string string(const Json &v) { return std::get<std::string>(v.value); }
int number(const Json &v) { return int(std::get<std::int64_t>(v.value)); }
const Json::Array &array(const Json &v) { return std::get<Json::Array>(v.value); }
std::string read(const std::string &path) {
  std::ifstream input(path, std::ios::binary);
  require(bool(input), "cannot read staged metadata: "+path);
  return {std::istreambuf_iterator<char>(input), {}};
}
void inventory(const std::string &stage) {
  Plugger registry;
  for (const auto &name : {"plugins", "manifest", "omissions", "provenance"}) {
    const auto *embedded=registry.bundle_metadata(name);
    require(embedded && Json::parse(read(stage+"/"+name+".json")).dump() == Json::parse(embedded).dump(), std::string("staged/generated metadata differs: ")+name);
  }
  const auto metadata = Json::parse(registry.bundle_metadata("plugins"));
  const auto &expected = array(metadata.at("plugins"));
  auto entries = registry.catalog();
  for (const auto &entry : expected) {
    auto id=string(entry.at("id"));
    if (std::none_of(entries.begin(),entries.end(),[&](const auto &e) { return e.first==id; }))
      std::cerr << "registration " << id << ": " << registry.registration_failure(id) << '\n';
  }
  require(entries.size() == expected.size() && entries.size() == f0r_bundle_plugin_count(), "missing descriptor registrations");
  std::set<std::string> ids;
  unsigned kinds[4]{};
  for (const auto &entry : expected) {
    const auto id = string(entry.at("id"));
    require(ids.insert(id).second, "duplicate metadata ID: "+id);
    const auto *descriptor = f0r_bundle_plugin_by_id(id.c_str());
    require(descriptor && descriptor->descriptor_version == unsigned(number(entry.at("descriptor_version"))) &&
      descriptor->descriptor_size == unsigned(number(entry.at("descriptor_size"))), "descriptor ABI: "+id);
    const auto found = std::find_if(entries.begin(),entries.end(),[&](const auto &e) { return e.first==id; });
    require(found!=entries.end(), "missing registration: "+id);
    auto *effect = dynamic_cast<Freior *>(found->second.get());
    require(effect && effect->opened && effect->info.name == string(entry.at("name")) &&
      effect->info.plugin_type == number(entry.at("plugin_type")) &&
      effect->info.color_model == number(entry.at("color_model")) &&
      effect->info.num_params == number(entry.at("num_params")), "plugin metadata: "+id);
    ++kinds[effect->info.plugin_type];
    const auto &parameters = array(entry.at("parameters"));
    require(parameters.size() == effect->param_infos.size(), "parameter count: "+id);
    for (std::size_t p=0; p<parameters.size(); ++p)
      require(effect->param_infos[p].name == string(parameters[p].at("name")) &&
        effect->get_parameter_type(int(p)) == number(parameters[p].at("type")), "parameter descriptor: "+id);
    if (effect->info.plugin_type != F0R_PLUGIN_TYPE_FILTER) {
      bool rejected = false;
      try { registry.create_filter(id); } catch (const std::runtime_error &e) {
        rejected = std::string(e.what()).find("not a one-input") != std::string::npos;
      }
      require(rejected, "source/mixer accepted as unary filter: "+id);
    }
  }
  for (std::size_t i=0; i<f0r_bundle_plugin_count(); ++i) {
    auto *descriptor = f0r_bundle_plugin_by_index(i);
    require(descriptor && descriptor->id && ids.count(descriptor->id), "unknown/duplicate descriptor");
    require(f0r_bundle_plugin_by_id(descriptor->id) == descriptor, "descriptor lookup mismatch");
  }
  bool unknown = false;
  try { registry.create_filter("not-a-real-filter"); } catch (const std::runtime_error &e) {
    unknown = std::string(e.what()).find("unknown filter registration") != std::string::npos;
  }
  require(unknown, "unknown filter accepted");
  for (const auto &id : {"autothresh0ld", "colorenhance", "pixs0r"}) {
    auto instance = registry.create_filter(id);
    require(instance->prepare_frame(16,16), std::string("corrected initializer cannot construct: ")+id);
    std::vector<std::uint32_t> input(256,0xffc08040);
    Frei0rFrame frame{input.data(),16,16};
    require(instance->process_frames_at(0,&frame,1)!=nullptr, std::string("corrected initializer cannot process: ")+id);
  }
  std::cout << "inventory " << ids.size() << " verified; kinds " << kinds[0] << '/' << kinds[1]
    << '/' << kinds[2] << '/' << kinds[3] << "; unsupported kinds rejected\n";
}

void pixels() {
  // Deliberately padded, asymmetric BGRA pixels: red differs from blue.
  std::vector<std::uint32_t> input(20*16, 0xffc08040);
  for (int cycle=0; cycle<32; ++cycle) {
    std::shared_ptr<FilterInstance> brightness, red;
    {
      Plugger registry;
      brightness = registry.create_filter("brightness");
      red = registry.create_filter("R");
    } // Instances must retain their prototypes/modules after the registry dies.
    freej_windows::MixControls controls;
    controls.add_filter(freej_windows::MixLayer::second, brightness);
    require(controls.opacity(freej_windows::MixLayer::second, 128.0/255), "opacity");
    freej_mixer::Surface target{SDL_CreateSurface(16,16,freej_mixer::pixel_format()),SDL_DestroySurface};
    require(bool(target), "create target");
    freej_mixer::Renderer renderer;
    for (double value : {0.25,0.75}) {
      require(brightness->set_parameter_value(1,&value), "brightness parameter");
      require(SDL_ClearSurface(target.get(),0,0,0,1), "clear target");
      freej_mixer::Draw draw{{input.data(),16,16,80},{0,0,16,16},LayoutFit::stretch};
      draw=controls.draw(freej_windows::MixLayer::second,draw,0.125);
      const auto *out=static_cast<const std::uint32_t *>(draw.frame.pixels);
      // Pinned brightness LUT scales toward black/white around neutral 0.5.
      const std::uint32_t want=value==0.25 ? 0xff604020 : 0xffe0c0a0;
      if (out[0]!=want) std::cerr << "brightness " << value << " actual 0x" << std::hex << out[0] << " expected 0x" << want << std::dec << '\n';
      require(std::all_of(out,out+256,[&](auto p) { return p==want; }),"known brightness pixels");
      require(!renderer.render(target.get(),std::span(&draw,1)), "render filtered layer");
      const auto *blended=static_cast<const std::uint32_t *>(target->pixels);
      const std::uint32_t blend=value==0.25 ? 0xff302010 : 0xff706050;
      require(blended[0]==blend, "filter must run before layer opacity blend");
    }
    freej_engine::FilterChain chroma;
    chroma.add(red);
    auto frame=chroma.process({input.data(),16,16,80},0);
    auto *out=static_cast<const std::uint32_t *>(frame.pixels);
    require(std::all_of(out,out+256,[](auto p) { return p==0xffc0c0c0; }),"RGBA R filter must extract canonical red");
    require(input[0]==0xffc08040,"caller raster mutated");
    bool invalid_geometry=false;
    try { chroma.process({input.data(),15,16,80},0); }
    catch (const std::runtime_error &e) { invalid_geometry=std::string(e.what()).find("multiples of 8")!=std::string::npos; }
    require(invalid_geometry,"invalid geometry silently accepted");
  }
  std::cout << "32 registry/create/teardown cycles; exact two-value brightness, RGBA red, padded BGRA and pre-blend pixels verified\n";
}
}
int main(int argc,char **argv) {
  try {
    require(argc==2,"expected staged inventory directory");
    inventory(argv[1]); pixels(); return 0;
  } catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
}
