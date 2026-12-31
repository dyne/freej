#include <frei0r.h>
#include <stdlib.h>

__declspec(dllexport) int f0r_init(void) {
#ifdef TEST_INIT_FAILURE
    return 0;
#else
    return 1;
#endif
}
__declspec(dllexport) void f0r_deinit(void) {}

__declspec(dllexport) void f0r_get_plugin_info(f0r_plugin_info_t *info) {
    *info = (f0r_plugin_info_t) {
        .name = "FreeJ DLL test effect",
        .author = "FreeJ",
#ifdef TEST_SOURCE
        .plugin_type = F0R_PLUGIN_TYPE_SOURCE,
#else
        .plugin_type = F0R_PLUGIN_TYPE_FILTER,
#endif
        .color_model = F0R_COLOR_MODEL_RGBA8888,
        .frei0r_version = FREI0R_MAJOR_VERSION,
        .major_version = 1,
        .explanation = "Emit a distinctive color to verify DLL dispatch and channel order"
    };
}

__declspec(dllexport) f0r_instance_t f0r_construct(unsigned width, unsigned height) {
    size_t *count = malloc(sizeof(*count));
    if (count) *count = (size_t)width * height;
    return count;
}

__declspec(dllexport) void f0r_destruct(f0r_instance_t instance) { free(instance); }

__declspec(dllexport) void f0r_update(f0r_instance_t instance, double time,
                                      const uint32_t *input, uint32_t *output) {
    unsigned char *rgba = (unsigned char *)output;
    for (size_t i = 0; i < *(size_t *)instance; ++i) {
#ifdef TEST_SOURCE
        rgba[4*i] = 217;
        rgba[4*i+1] = 83;
#else
        rgba[4*i] = 31;
        rgba[4*i+1] = ((const unsigned char *)input)[4*i];
#endif
        rgba[4*i+2] = 49;
        rgba[4*i+3] = 255;
    }
}
