// SPDX-License-Identifier: GPL-3.0-or-later
#include <dlfcn.h>
#include <errno.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int avcodec_send_frame(AVCodecContext *codec, const AVFrame *frame) {
    int (*send_frame)(AVCodecContext *, const AVFrame *) = dlsym(RTLD_NEXT, "avcodec_send_frame");
    if (!send_frame)
        return AVERROR(ENOSYS);
    const int status = send_frame(codec, frame);
    const char *path = getenv("FREEJ_TEST_CAPTURE_NV12");
    if (status < 0 || !path || !frame || codec->codec_id != AV_CODEC_ID_H264)
        return status;
    if (frame->format != AV_PIX_FMT_NV12 || frame->color_range != AVCOL_RANGE_MPEG ||
        frame->colorspace != AVCOL_SPC_BT709 || frame->color_trc != AVCOL_TRC_BT709 ||
        frame->color_primaries != AVCOL_PRI_BT709)
        return AVERROR(EINVAL);

    FILE *capture = fopen(path, "ab");
    if (!capture)
        return AVERROR(errno);
    int error = 0;
    for (int plane = 0; plane < 2; ++plane) {
        for (int y = 0; y < frame->height / (plane + 1); ++y) {
            if (fwrite(frame->data[plane] + y * frame->linesize[plane], 1, frame->width, capture) != (size_t)frame->width)
                error = AVERROR(EIO);
        }
    }
    if (fclose(capture) != 0)
        error = AVERROR(EIO);
    return error ? error : status;
}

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
