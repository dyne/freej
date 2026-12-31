/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "freej.h"
#include <stdio.h>

int main(int argc, char **argv) {
    int status = argc == 3
        ? freej_render_project(argv[1], argv[2])
        : argc > 1
        ? freej_render("show.js", argv[1], 320, 192, 25, 100)
        : freej_play("show.js");
    if (status == FREEJ_ERROR) fprintf(stderr, "%s\n", freej_error());
    freej_shutdown();
    return status == FREEJ_OK ? 0 : 1;
}
