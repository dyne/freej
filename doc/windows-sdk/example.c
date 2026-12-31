/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "freej.h"
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    int status;
    if (argc == 1)
        status = freej_play("show.js");
    else if (argc == 2)
        status = freej_render("show.js", argv[1], 320, 192, 25, 100);
    else if (argc == 3)
        status = freej_render_project(argv[1], argv[2]);
    else if (argc == 4 && !strcmp(argv[1], "--allow-scripts"))
        status = freej_render_project_ex(argv[2], argv[3], FREEJ_ALLOW_SCRIPTS);
    else
        return 2;
    if (status == FREEJ_ERROR) fprintf(stderr, "%s\n", freej_error());
    freej_shutdown();
    return status == FREEJ_OK ? 0 : 1;
}
