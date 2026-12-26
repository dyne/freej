#include "editor/play_gpu.h"
#include <iostream>
#include <stdexcept>
using namespace freej_edit;
namespace {
unsigned constructions=0;
class Usable final:public ReviewGpu {
  void expect(const freej_engine::CompositionRequest&)override{}
  void poll()override{}
  Present prepare(const freej_engine::CompositionLease&)override{return Present::submitted;}
  Present present(SDL_Surface*,const SDL_FRect&)override{return Present::submitted;}
};
std::unique_ptr<ReviewGpu> usable(SDL_Window*,const std::string&){++constructions;return std::make_unique<Usable>();}
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
}
int main(){
  review_gpu_factory=usable;
  for(bool eligible:{true,false}) {
    require(!select_review_gpu(nullptr,"auto",eligible),"unqualified editor auto constructed a usable GPU adapter");
    require(!select_review_gpu(nullptr,"off",eligible),"off constructed GPU adapter");
  }
  require(constructions==0,"CPU choice touched factory");
  require(bool(select_review_gpu(nullptr,"vulkan",true)),"forced usable adapter lost");
  require(bool(select_review_gpu(nullptr,"vulkan",false)),"forced driver diagnostic bypassed on ineligible input");
  require(constructions==2,"forced adapter not constructed");
  review_gpu_factory=nullptr;
  require(!select_review_gpu(nullptr,"auto",true),"compiled-out auto not CPU");
  std::cout<<"editor automatic CPU selection precedes usable factory construction\n";
}
