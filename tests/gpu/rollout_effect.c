/* Real arbitrary frei0r CPU boundary, deliberately without trace I/O. */
#include <frei0r.h>
#ifdef FREEJ_ROLLOUT_BUNDLE
#include <frei0r/bundle.h>
#endif
#include <stdlib.h>
struct instance { unsigned pixels; };
int f0r_init(void) { return 1; }
void f0r_deinit(void) {}
void f0r_get_plugin_info(f0r_plugin_info_t* p) {
  *p=(f0r_plugin_info_t){"Rollout", "FreeJ tests", F0R_PLUGIN_TYPE_MIXER2,
    F0R_COLOR_MODEL_BGRA8888, 1, 1, 0, 0, "CPU xor boundary"};
}
void f0r_get_param_info(f0r_param_info_t* p,int n) {(void)p;(void)n;}
f0r_instance_t f0r_construct(unsigned w,unsigned h) {
  struct instance* p=malloc(sizeof(*p));if(p)p->pixels=w*h;return p;
}
void f0r_destruct(f0r_instance_t p) {free(p);}
void f0r_set_param_value(f0r_instance_t p,f0r_param_t v,int n) {(void)p;(void)v;(void)n;}
void f0r_get_param_value(f0r_instance_t p,f0r_param_t v,int n) {(void)p;(void)v;(void)n;}
void f0r_update(f0r_instance_t p,double t,const uint32_t* a,uint32_t* out) {(void)p;(void)t;(void)a;(void)out;}
void f0r_update2(f0r_instance_t p,double t,const uint32_t* a,const uint32_t* b,const uint32_t* c,uint32_t* out) {
  (void)t;(void)c;for(unsigned n=0;n<((struct instance*)p)->pixels;++n)out[n]=(a[n]^b[n])|0xff000000;
}
#ifdef FREEJ_ROLLOUT_BUNDLE
const f0r_plugin_descriptor_t freej_rollout_fixture={
  F0R_PLUGIN_DESCRIPTOR_SIZE,F0R_PLUGIN_DESCRIPTOR_VERSION,"test-rollout",
  f0r_init,f0r_deinit,f0r_get_plugin_info,f0r_get_param_info,f0r_construct,
  f0r_destruct,f0r_set_param_value,f0r_get_param_value,f0r_update,f0r_update2};
#endif
