#include "editor/frei0r_evaluation.h"
#include <iostream>
#include <stdexcept>
using namespace freej_edit;
namespace {
void require(bool ok,const char *reason) {if(!ok) throw std::runtime_error(reason);}
void unknown(const Json &binding) {
  require(binding.null(),"foreign bundle inherited pinned binding");
  for(const char *id:{"brightness","delay0r","rgbnoise"}) {
    auto policy=detail::evaluation_policy(id,binding);
    require(std::get<std::string>(policy.at("repeatability").value)=="unverified" &&
            !std::get<bool>(policy.at("seek_replay_verified").value) &&
            std::get<bool>(policy.at("saved_render_eligible").value) &&
            policy.at("implementation_binding").null(),"same-ID foreign implementation inherited a classification");
  }
}
}
int main() {
  try {
    const std::string archive(64,'a');
    Json provenance=Json::Object{{"source",Json::Object{{"revision","72dabf9034afa956cd7403cc8aca3bb9fcab7e11"},
      {"sha256","e7f826476784d0d8f64d6f55bfc3fec6583f7a2f868db5beda0e1f6b616e6b00"}}},
      {"sdk",Json::Object{{"version","v4.1.0"},{"target","x86_64-linux-musl"},
      {"sha256","54b9085c5ac05fd7da7c8e9a2b68e0f949766824b56d60ab72c160d3daa1391b"}}},
      {"bundle_profile","all"},{"cairo",true},{"files",Json::Object{{"lib/libfrei0r-bundle-static.a",archive}}}};
    const Json manifest=Json::Object{{"target","x86_64-linux-musl"},{"version","3.8.0"}};
    const auto binding=detail::evaluation_binding(provenance,manifest,archive);
    require(!binding.null(),"matching portable identity rejected");
    for(auto [target,digest]:{std::pair{"aarch64-linux-musl","e7b49d934c7b27d0f1c6fbd4658d8ef78ba720073cb47cfa6ac196cfc76b96dc"},
                              std::pair{"riscv64-linux-musl","5ff2272eda54188509d9357b8cf1cce7483758baeb94b101a55da3f25d092b7f"}}) {
      auto cross=provenance;
      auto &sdk=std::get<Json::Object>(std::get<Json::Object>(cross.value).at("sdk").value);
      const Json catalog=Json::Object{{"target",target},{"version","3.8.0"}};
      sdk["target"]=target;
      unknown(detail::evaluation_binding(cross,catalog,archive));
      sdk["sha256"]=digest;
      unknown(detail::evaluation_binding(cross,manifest,archive));
      require(!detail::evaluation_binding(cross,catalog,archive).null(),"matching cross SDK rejected");
    }
    unknown(detail::evaluation_binding(nullptr,manifest,archive));
    unknown(detail::evaluation_binding(provenance,nullptr,archive));
    unknown(detail::evaluation_binding(provenance,manifest,std::string(64,'b')));
    for(auto section:{"source","sdk","files"}) {
      auto changed=provenance;std::get<Json::Object>(changed.value)[section]=nullptr;
      unknown(detail::evaluation_binding(changed,manifest,archive));
    }
    for(auto key:{"revision","sha256"}) {
      auto changed=provenance;
      auto &source=std::get<Json::Object>(std::get<Json::Object>(changed.value).at("source").value);
      source[key]="different";
      unknown(detail::evaluation_binding(changed,manifest,archive));
    }
    auto changed=provenance;std::get<Json::Object>(changed.value)["bundle_profile"]="custom";
    unknown(detail::evaluation_binding(changed,manifest,archive));
    for(const char *id:{"filmgrain","glitch0r","rgbnoise","cluster","gateweave","tehroxx0r","water","partik0l","nervous","delaygrab"}) {
      const auto policy=detail::evaluation_policy(id,binding);
      require(std::get<std::string>(policy.at("repeatability").value)=="not-reproducible" &&
              !std::get<bool>(policy.at("saved_render_eligible").value) && !policy.at("limitation").null(),"confirmed nonreproducible implementation advertised for saved rendering");
    }
    const auto ntsc=detail::evaluation_policy("ntsc",binding);
    require(std::get<std::string>(ntsc.at("repeatability").value)=="unverified" &&
            std::get<bool>(ntsc.at("saved_render_eligible").value),"inactive VHS-only rand calls disqualified standard NTSC");
    std::cout<<"PASS 9 foreign identity cases preserve unknown same-ID behavior; 10 confirmed limitations and inactive NTSC branch\n";
    return 0;
  } catch(const std::exception &error) {std::cerr<<error.what()<<'\n';return 1;}
}
