#include <frei0r/bundle.h>
#define KIND F0R_PLUGIN_TYPE_MIXER2
#define MODEL F0R_COLOR_MODEL_BGRA8888
#define ID "transition-fixture"
#define TITLE "Transition_fixture"
#include "../show-replay/frei0r-fixture.c"
const f0r_plugin_descriptor_t freej_transition_fixture = {
  F0R_PLUGIN_DESCRIPTOR_SIZE,F0R_PLUGIN_DESCRIPTOR_VERSION,"test-transition",
  f0r_init,f0r_deinit,f0r_get_plugin_info,f0r_get_param_info,f0r_construct,
  f0r_destruct,f0r_set_param_value,f0r_get_param_value,f0r_update,f0r_update2
};
