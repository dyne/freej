/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "freej.h"
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "%s: %s\n", #expr, freej_error()); return 1; } } while (0)

static int count, failed;
static int receive(const uint8_t *rgba, int width, int height, int index, void *user) {
    const uint8_t ink[] = {32, 176, 160, 255}, background[] = {16, 24, 40, 255};
    if (width != 320 || height != 192 || index != count ||
        memcmp(rgba, background, 4) || memcmp(rgba + (width * 80 + index * 3) * 4, ink, 4) ||
        freej_shutdown() != FREEJ_ERROR) failed = 1;
    ++count;
    return user != NULL;
}

int main(void) {
    const char *script = "show.js";
    FILE *invalid = fopen("embed-error.js", "w");
    CHECK(invalid);
    CHECK(fputs("\nthrow new Error('test error');\n", invalid) >= 0);
    CHECK(fclose(invalid) == 0);
    CHECK(freej_frames("embed-error.js", 320, 192, 25, 3, receive, NULL) == FREEJ_ERROR);
    CHECK(strstr(freej_error(), "embed-error.js:2:") && strstr(freej_error(), "test error"));
    CHECK(remove("embed-error.js") == 0);
    CHECK(freej_frames(script, 0, 192, 25, 3, receive, NULL) == FREEJ_ERROR);
    CHECK(freej_frames(script, 320, 192, 25, 3, NULL, NULL) == FREEJ_ERROR);
    CHECK(freej_frames("missing.js", 320, 192, 25, 3, receive, NULL) == FREEJ_ERROR);
    CHECK(strstr(freej_error(), "missing.js"));
    CHECK(freej_frames(script, 320, 192, 25, 3, receive, NULL) == FREEJ_OK);
    CHECK(!failed && count == 3 && !*freej_error());
    count = 0;
    CHECK(freej_frames(script, 320, 192, 25, 5, receive, &count) == FREEJ_STOPPED);
    CHECK(!failed && count == 1);
    remove("embed-test.mkv");
    CHECK(freej_render(script, "embed-test.mkv", 320, 192, 25, 101) == FREEJ_ERROR);
    CHECK(strstr(freej_error(), "ended before"));
    CHECK(freej_render(script, "embed-test.mkv", 320, 192, 25, 3) == FREEJ_OK);
    CHECK(freej_render(script, "embed-test.mkv", 320, 192, 25, 3) == FREEJ_ERROR);
    CHECK(strstr(freej_error(), "already exists"));
    CHECK(remove("embed-test.mkv") == 0);
    CHECK(freej_play(script) == FREEJ_OK);
    CHECK(freej_shutdown() == FREEJ_OK);
    CHECK(freej_play(script) == FREEJ_ERROR);
    CHECK(strstr(freej_error(), "shut down"));
    puts("PASS FreeJ C API playback, frames, cancellation, export, recovery and shutdown");
    return 0;
}
