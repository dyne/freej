// SPDX-License-Identifier: GPL-3.0-or-later
#include <dlfcn.h>
#include <errno.h>
#include <libavformat/avformat.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int av_interleaved_write_frame(AVFormatContext *mux, AVPacket *packet) {
    int (*write_frame)(AVFormatContext *, AVPacket *) = dlsym(RTLD_NEXT, "av_interleaved_write_frame");
    if (!write_frame)
        return AVERROR(ENOSYS);

    const char *fault = getenv("FREEJ_TEST_EXPORT_FAULT");
    if (!fault || !packet || mux->streams[packet->stream_index]->codecpar->codec_type != AVMEDIA_TYPE_VIDEO)
        return write_frame(mux, packet);

    static unsigned pictures = 0;
    ++pictures;
    if ((pictures == 1 && strcmp(fault, "fail-write") == 0) ||
        (pictures == 9 && strcmp(fault, "fail-final-picture") == 0)) {
        fprintf(stderr, "export fault %s at picture %u\n", fault, pictures);
        return AVERROR(EIO);
    }

    const int status = write_frame(mux, packet);
    if (status >= 0 && pictures == 1 && strcmp(fault, "cancel-write") == 0) {
        fprintf(stderr, "export fault %s at picture %u\n", fault, pictures);
        raise(SIGINT);
    }
    return status;
}

int av_write_trailer(AVFormatContext *mux) {
    int (*write_trailer)(AVFormatContext *) = dlsym(RTLD_NEXT, "av_write_trailer");
    if (!write_trailer)
        return AVERROR(ENOSYS);

    const char *fault = getenv("FREEJ_TEST_EXPORT_FAULT");
    if (fault && strcmp(fault, "fail-trailer") == 0) {
        fprintf(stderr, "export fault %s at mux drain\n", fault);
        return AVERROR(EIO);
    }

    const int status = write_trailer(mux);
    if (status >= 0 && fault && strcmp(fault, "cancel-trailer") == 0) {
        fprintf(stderr, "export fault %s at mux drain\n", fault);
        raise(SIGINT);
    }
    return status;
}
