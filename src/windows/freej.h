/* SPDX-License-Identifier: GPL-3.0-or-later
 * FreeJ Windows SDK. See COPYING and the bundled third-party notices.
 */
#ifndef FREEJ_WINDOWS_SDK_H
#define FREEJ_WINDOWS_SDK_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32) && !defined(FREEJ_BUILD_DLL)
#define FREEJ_API __declspec(dllimport)
#else
#define FREEJ_API
#endif

enum { FREEJ_ERROR = -1, FREEJ_OK = 0, FREEJ_STOPPED = 1 };

/* All calls are synchronous. Use UTF-8 paths, one operation at a time.
 * Call play on the main thread. It owns the SDL event loop until return. */
FREEJ_API int freej_play(const char *script);

/* Write a new silent FFV1 Matroska file. Never replaces an existing file. */
FREEJ_API int freej_render(const char *script, const char *mkv,
                           int width, int height, int fps, int frames);

/* Open a version-2 YAML/JSON timeline in the review player (main thread).
 * Playback waits at the end until the user closes the window or presses Q.
 * Render uses the project's duration, picture size, frame rate and audio mix.
 * The output must be a new .mkv file. */
FREEJ_API int freej_play_project(const char *project);
FREEJ_API int freej_render_project(const char *project, const char *mkv);

/* Combine flags with |. Only allow scripts in a trusted project, including
 * any live reload. H.264 is a lossy export with automatic encoder selection. */
enum { FREEJ_ALLOW_SCRIPTS = 1, FREEJ_H264 = 2 };
FREEJ_API int freej_play_project_ex(const char *project, unsigned flags);
FREEJ_API int freej_render_project_ex(const char *project, const char *mkv, unsigned flags);
FREEJ_API int freej_render_ex(const char *script, const char *mkv, int width, int height,
                              int fps, int frames, unsigned flags);

/* Borrowed top-down RGBA8, width * 4 bytes per row. The buffer is valid only
 * during this call on the calling thread. Return zero to continue, nonzero
 * to stop. Do not throw exceptions or call back into FreeJ. */
typedef int (*freej_frame_fn)(const uint8_t *rgba, int width, int height,
                              int index, void *user);
FREEJ_API int freej_frames(const char *script, int width, int height, int fps,
                           int frames, freej_frame_fn receive, void *user);

/* On FREEJ_ERROR, read the message before the next call on this thread. */
FREEJ_API const char *freej_error(void);

/* Call once after the last show, before unloading the DLL. Terminal. */
FREEJ_API int freej_shutdown(void);

#undef FREEJ_API
#ifdef __cplusplus
}
#endif
#endif
