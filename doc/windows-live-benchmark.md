# Windows live playback measurements

The [reproduction commands](windows.md#reproduce-live-measurements) use
a private synthetic desktop and unchanged full-quality artwork. This
comparison covers one Intel Arc 140V laptop, driver 32.0.101.9261,
Windows UCRT64 GCC 16.2, SDL 3.4.22 and a Release windows-lite build
with tests and Vulkan enabled, GPU effects off. It measures host time.
GPU execution time, device memory and display download volume were
unavailable. The experiment does not qualify other devices or 60 FPS.

The installed 2.31.0 editor prepared the cache for both executables.
The checkout started at v2.31.0, e1f0975a. The two executable SHA-256
values distinguish the builds even though both report 2.31.0.

| Executable | SHA-256 |
|---|---|
| Installed bin/freej.exe | CE7EADF5903AB6E8C94072846CEE5359619691B34568B1AE02750CF1A33C3A51 |
| Tested build/src/freej.exe | FADD854F62184602C284CC54A8B7B7F7F071F61BEAA1D217BDC5900D4C9B7742 |

## Ten seconds of real-time playback

Each pair lists the CPU-first run followed by the Vulkan-first run.
Both used deadline pacing, 1920 x 1200, 30 FPS and all 40 paths.
Intervals include pacing, exclude the first return and terminal tail,
and use nearest-rank p95. Setup includes the first render. Skipped
slots are extra expired deadlines, split into setup and subsequent
steps. A slightly late return can still meet the next deadline.

| Build and requested mode | Returns | Median ms | p95 ms | Setup ms | Skipped slots | Incomplete samples |
|---|---|---|---|---|---|---|
| Installed CPU | 292, 291 | 33.54, 33.51 | 40.01, 40.30 | 215, 227 | unavailable | 102, 101 |
| Installed Vulkan | 280, 283 | 34.00, 33.90 | 44.19, 42.92 | 403, 428 | unavailable | 90, 94 |
| Local CPU | 282, 297 | 33.52, 33.39 | 38.22, 38.56 | 186, 197 | 2+20, 2+5 | 0, 0 |
| Local Vulkan | 285, 300 | 33.31, 33.34 | 34.62, 34.39 | 917, 354 | 18+1, 3+0 | 0, 0 |

Local Vulkan completed 1,122 and 1,182 layer draws with zero fallbacks,
2,781,184,000 and 2,946,048,000 uploaded bytes and 582 and 609 cache hits.
Both traces retained all frame totals despite losing 66,784 and 68,814
detail spans at the 100,000 limit. The installed package lacks per-frame
route evidence. Its requested Vulkan mode cannot establish GPU composition.

VSync on an intermediate build stalled inside presentation, with only
91 and 80 returns. A single pending frame still gave 90. The final
deadline runs used immediate mode, which can tear. CPU and Vulkan RGBA
readbacks matched at all four poses and at 9.5 and 299/30 seconds.
The last two frames were identical with exactly 27 and 37 solid rows
above and below the desktop. Readback cannot check physical scanout.
The first Vulkan run missed the 300-return goal and both p95 values
exceeded 33.33 ms. Startup remains significant.

Process times include launch, teardown and trace writing. Peak working
sets were sampled at 50 ms intervals. Plain runs had no frame statistics.

| Build and mode | Traced s | Plain s | Traced MiB | Plain MiB |
|---|---|---|---|---|
| Installed CPU | 10.96, 10.89 | 10.34, 10.33 | 243, 242 | 221, 222 |
| Installed Vulkan | 11.08, 11.19 | 10.51, 10.56 | 426, 438 | 411, 425 |
| Local CPU | 10.65, 10.67 | 10.31, 10.32 | 237, 240 | 224, 220 |
| Local Vulkan | 11.27, 10.84 | 10.58, 10.53 | 503, 503 | 487, 487 |

## Fixed poses

Each run submitted 300 frames. Installed CPU median/p95 was 37.36/52.74
and 37.12/50.38 ms. Installed Vulkan measured 41.56/53.05 and
42.78/53.63 ms. Local CPU measured 34.35/43.34 and 34.00/41.96 ms.
Local Vulkan measured 33.33/34.26 and 33.33/34.42 ms, with 1,200 draws,
59,392,000 uploaded bytes, 1,190 hits and zero fallbacks or skipped
slots after setup in each run.

| Seconds | Local CPU median/p95 ms | Local Vulkan median/p95 ms |
|---|---|---|
| 1.6 | 38.22/46.75, 35.76/46.31 | 33.32/34.21, 33.37/34.40 |
| 3.3 | 33.40/34.55, 33.28/34.53 | 33.35/34.22, 33.30/34.50 |
| 5.5 | 33.31/34.58, 33.30/34.35 | 33.29/34.34, 33.32/34.44 |
| 7.6 | 35.94/40.61, 35.86/40.62 | 33.33/34.28, 33.32/34.40 |

Path strokes previously charged Cairo work to the native callback.
Over the first 108 complete steps after setup in the second local
Vulkan application run, exclusive averages in ms were 14.15 raster,
1.64 native callback, 3.41 conversion, 0.16 queue wait, 2.23 host
submission, 0.09 presentation and 7.13 pacing. The change in attribution
precludes interpreting the callback reduction as a speedup. Path sampling
already uses binary search and trimming visits the selected range.
Batching point submission would still leave repeated raster strokes.
These results support profiling the rasterizer before extending the API.

## Isolated controls

Each case ran 300 steps once per backend. All Vulkan runs had zero
fallbacks and zero skipped slots after setup. These diagnostic runs
overlapped some test activity. Use the counters to check routing.

| Case | CPU median/p95 ms | Vulkan median/p95 ms | Filter calls per run | Vulkan uploads | Uploaded bytes |
|---|---|---|---|---|---|
| Unscaled | 33.30/34.38 | 33.30/34.43 | 0 | 1 | 9,216,000 |
| Moving 640 x 400 glow | 33.31/34.44 | 33.39/34.33 | 0 | 301 | 316,416,000 |
| Desktop stretch | 33.33/34.41 | 33.38/34.33 | 0 | 1 | 9,216,000 |
| Animated brightness | 33.39/34.31 | 33.36/34.42 | 300 | 300 | 2,764,800,000 |
| Live Sobel | 33.29/34.43 | 33.30/34.59 | 300 | 1 | 9,216,000 |
| Frozen Sobel | 33.31/34.39 | 33.27/34.54 | 1 | 1 | 9,216,000 |

CPU glow and frozen Sobel skipped 27 and 13 slots after setup respectively.
The other CPU controls skipped none. The live chain cost 10.11 ms of CPU
filter time per step on CPU and 10.02 ms with Vulkan. Freezing removed
that recurring work. Both reused identical uploaded pixels. The optimized
application already uses baked edges, so a GPU Sobel implementation would
not remove work from that playback path.

## Follow-up with native effects enabled

This separate experiment used the same Windows machine and Release
settings with `-DFREEJ_GPU_EFFECTS=ON`. The final test executable had
SHA-256 `484482C64C2F8B5667B3AC6774DAC0AF0DB8EA61CAAC6288EAC9C4B8EDA425D4`.
In a private copy of the full show, the edge layer used the synthetic
desktop as input to Sobel. The existing 640 x 400 light layer also
received glow. The benchmark predates the unified Filter constructor.
To repeat it use `edges.add_filter(new Filter("sobel"))` and
`light.add_filter(new Filter("glow", {radius: 4, color: 0x40eafe}))`.
This changes the workload. Compare the two rows below with each other.

| Backend | Returns in ten seconds | Median ms | p95 ms | Setup ms | Skipped after setup |
|---|---|---|---|---|---|
| CPU | 241, 236 | 40.07, 41.13 | 51.69, 52.75 | 218, 241 | 60, 65 |
| Vulkan | 301, 301 | 33.29, 33.35 | 34.43, 34.56 | 403, 464 | 0, 0 |

Both backend orders were tested. Returns include the first step at
time zero. Each Vulkan trace contained 1,486 effect passes, zero CPU
filter calls and zero fallbacks. Uploads totaled 2,946,048,000 and
2,945,024,000 bytes. Six separate CPU and Vulkan readbacks matched
byte for byte with Vulkan composition on each pose. In this synthetic
fixture those poses also matched the original cached version. This
does not establish general equivalence with a frei0r DLL.

The isolated `native-sobel` and `native-glow` controls each ran 300 steps
twice per backend. Vulkan recorded 300 and 1,200 effect passes per run,
respectively. Both CPU controls executed 300 filters per run. The GPU
counters measure submitted work. They do not measure device execution time.
