# mpvNova-libass

A fork of [libass](https://github.com/libass/libass) with subtitle-rendering improvements for Android devices. Used by [mpvNova](https://github.com/Laskco/mpvNova) and [Nuvio](https://github.com/NuvioMedia/NuvioTV).

<p align="center">
  <a href="https://github.com/Laskco/mpvNova"><img src="https://raw.githubusercontent.com/Laskco/mpvNova/main/fastlane/metadata/android/en-US/images/tvBanner.png" width="48%" alt="mpvNova" /></a>
  <a href="https://github.com/NuvioMedia/NuvioTV"><img src="https://raw.githubusercontent.com/NuvioMedia/NuvioTV/main/app/src/main/res/drawable-nodpi/tv_banner.png" width="48%" alt="Nuvio" /></a>
</p>

## Changes

- Multi-threaded subtitle event rendering (adaptive dispatch with affinity-first work stealing, 2-phase dominant-event deferral, and worker-side frame/cache prep) and work-based sliced blur execution.
- ARM64 and 32-bit ARMv7 NEON SIMD optimizations for 2D/3D/clipped outline transforms, outline cbox, rasterization (pre-zeroed large bitmaps, linear solid fills, 2-chunk interleaved halfplane tiles), 32-byte `ldp`/`stp` bitmap blends, 3-operand `\iclip` compositing, and blur filters (64 px column-tiled unpack, fused vertical boundary passes, row-pipelined `be_blur`, symmetric tap pre-add `umlal` kernels, uniform-run vertical skip, and zero-copy cropped single-bitmap blur).
- Transparent-plateau, static-plateau, and exact-mode event caching to skip redundant frame work, plus a 64-event block min/max time index and Aegisub `fx` fast-reject.
- Fused change detection + `PrevImageDesc` snapshotting during image-list concatenation, capped per-renderer `ASS_ImagePriv` pooling, early frame-buffer release before cache trimming, zero-copy shared composite/shadow bitmaps, faster vector-clip compositing (with moving-clip guards), off-screen Mode 0 glyph culling, cached trig/blur dedup, and 32-frame windowed scratch decay.
- Zero-copy FreeType/HarfBuzz embedded SFNT font loading (with lazy face opening and zero-reparse worker font cloning), dynamic right-sized power-of-two cache hash tables that shrink when idle, bulk POD key hashing, byte-capped outline cache (`24 MB`), and age-based stale cache trimming (`96` frames) above a warm floor to keep RAM bounded during and after heavy openings.
- Per-glyph cached outline LOD, vector-clip quantization, zero-copy integer shadow snapping, and contour simplification for Performance (`1`) and Ultra (`2`) edge modes, while keeping sharp/readable text (`r2 < 1.25` and `< 320` points) at exact Mode 0 precision and positioning to prevent subpixel text wiggle on moving signs.
- Faster SIMD/strchr ASS tag/number parsing, precompiled event format layout, pure-LTR ASCII/Japanese FriBidi bypass, and HarfBuzz/FriBidi `bidi_brackets` shaper buffer growth fix.

## Before and After

Full-length openings played locally with original ASS tracks and embedded fonts (`vo=gpu-next`, `video-sync=audio`, `interpolation=no`, `sub-ass-override=no`). Every build was speed compiled (`cmd package compile -m speed`).

- **Stock:** `mpv-android` 2026-09-17 (upstream libass 0.17.5; `mediacodec-copy` on Shield since upstream lacks the `libplacebo` update for Direct, `mediacodec` Direct on Onn, Hisense, and S10e).
- **2026-11-26:** mpvNova 2026-11-26 (`6a7c6c9`, Direct).
- **Current:** mpvNova (`26e1854`, Direct).

Values in **Mode 0/1/2** columns correspond to **Exact / Performance / Ultra**. **Saved** compares Current Mode 1 against Stock.

### Dropped Frames

| Device | Opening | Stock | 2026-11-26 (Mode 0/1/2) | Current (Mode 0/1/2) | Saved |
| --- | --- | ---: | ---: | ---: | ---: |
| Shield TV Pro 2019 | [FLE] Apothecary S02E02 | 571 | **0**&nbsp;/&nbsp;**0**&nbsp;/&nbsp;**0** | **0**&nbsp;/&nbsp;**0**&nbsp;/&nbsp;**0** | **100%** |
| Shield TV Pro 2019 | [FLE] Wistoria S01E02 | 562 | **0**&nbsp;/&nbsp;**0**&nbsp;/&nbsp;**0** | **0**&nbsp;/&nbsp;**0**&nbsp;/&nbsp;**0** | **100%** |
| Shield TV Pro 2019 | [Kawatare] Fate/strange Fake S01E02 | 520 | **0**&nbsp;/&nbsp;**0**&nbsp;/&nbsp;**0** | **0**&nbsp;/&nbsp;**0**&nbsp;/&nbsp;**0** | **100%** |
| Onn 4K Pro | [FLE] Apothecary S02E02 | 1,360 | 311&nbsp;/&nbsp;**0**&nbsp;/&nbsp;**0** | **278**&nbsp;/&nbsp;**0**&nbsp;/&nbsp;**0** | **100%** |
| Onn 4K Pro | [FLE] Wistoria S01E02 | 979 | 229&nbsp;/&nbsp;**0**&nbsp;/&nbsp;**0** | **201**&nbsp;/&nbsp;**0**&nbsp;/&nbsp;**0** | **100%** |
| Onn 4K Pro | [Kawatare] Fate/strange Fake S01E02 | 1,394 | 102&nbsp;/&nbsp;**0**&nbsp;/&nbsp;1 | **31**&nbsp;/&nbsp;**0**&nbsp;/&nbsp;**0** | **100%** |
| Hisense SmartTV 4K | [FLE] Apothecary S02E02 | 1,244 | 100&nbsp;/&nbsp;**0**&nbsp;/&nbsp;**0** | **64**&nbsp;/&nbsp;**0**&nbsp;/&nbsp;**0** | **100%** |
| Hisense SmartTV 4K | [FLE] Wistoria S01E02 | 828 | 105&nbsp;/&nbsp;**0**&nbsp;/&nbsp;**0** | **89**&nbsp;/&nbsp;**0**&nbsp;/&nbsp;**0** | **100%** |
| Hisense SmartTV 4K | [Kawatare] Fate/strange Fake S01E02 | 1,190 | 3&nbsp;/&nbsp;**0**&nbsp;/&nbsp;**0** | **0**&nbsp;/&nbsp;**0**&nbsp;/&nbsp;**0** | **100%** |
| Galaxy S10e | [FLE] Apothecary S02E02 | 33 | **0**&nbsp;/&nbsp;**0**&nbsp;/&nbsp;**0** | **0**&nbsp;/&nbsp;**0**&nbsp;/&nbsp;**0** | **100%** |
| Galaxy S10e | [FLE] Wistoria S01E02 | 204 | **0**&nbsp;/&nbsp;**0**&nbsp;/&nbsp;**0** | **0**&nbsp;/&nbsp;**0**&nbsp;/&nbsp;**0** | **100%** |
| Galaxy S10e | [Kawatare] Fate/strange Fake S01E02 | 0 | **0**&nbsp;/&nbsp;**0**&nbsp;/&nbsp;**0** | **0**&nbsp;/&nbsp;**0**&nbsp;/&nbsp;**0** | — |

### Peak A/V Drift (`max |avsync|`)

| Device | Opening | Stock | 2026-11-26 (Mode 0/1/2) | Current (Mode 0/1/2) |
| --- | --- | ---: | ---: | ---: |
| Shield TV Pro 2019 | [FLE] Apothecary S02E02 | 0.100s | 0.002s&nbsp;/&nbsp;0.000s&nbsp;/&nbsp;0.001s | **0.000s**&nbsp;/&nbsp;**0.000s**&nbsp;/&nbsp;**0.000s** |
| Shield TV Pro 2019 | [FLE] Wistoria S01E02 | 0.233s | 0.001s&nbsp;/&nbsp;0.000s&nbsp;/&nbsp;0.000s | **0.003s**&nbsp;/&nbsp;**0.000s**&nbsp;/&nbsp;**0.000s** |
| Shield TV Pro 2019 | [Kawatare] Fate/strange Fake S01E02 | 0.103s | 0.002s&nbsp;/&nbsp;0.000s&nbsp;/&nbsp;0.001s | **0.000s**&nbsp;/&nbsp;**0.000s**&nbsp;/&nbsp;**0.000s** |
| Onn 4K Pro | [FLE] Apothecary S02E02 | 0.499s | 0.104s&nbsp;/&nbsp;0.003s&nbsp;/&nbsp;0.006s | 0.149s&nbsp;/&nbsp;**0.002s**&nbsp;/&nbsp;**0.005s** |
| Onn 4K Pro | [FLE] Wistoria S01E02 | 0.414s | 0.115s&nbsp;/&nbsp;0.002s&nbsp;/&nbsp;0.004s | **0.087s**&nbsp;/&nbsp;**0.003s**&nbsp;/&nbsp;**0.003s** |
| Onn 4K Pro | [Kawatare] Fate/strange Fake S01E02 | 0.276s | 0.096s&nbsp;/&nbsp;0.033s&nbsp;/&nbsp;0.044s | **0.053s**&nbsp;/&nbsp;**0.007s**&nbsp;/&nbsp;**0.003s** |
| Hisense SmartTV 4K | [FLE] Apothecary S02E02 | 0.364s | 0.056s&nbsp;/&nbsp;0.001s&nbsp;/&nbsp;0.000s | **0.046s**&nbsp;/&nbsp;**0.000s**&nbsp;/&nbsp;0.005s |
| Hisense SmartTV 4K | [FLE] Wistoria S01E02 | 0.358s | 0.076s&nbsp;/&nbsp;0.003s&nbsp;/&nbsp;0.002s | 0.162s&nbsp;/&nbsp;0.024s&nbsp;/&nbsp;**0.003s** |
| Hisense SmartTV 4K | [Kawatare] Fate/strange Fake S01E02 | 0.329s | 0.046s&nbsp;/&nbsp;0.017s&nbsp;/&nbsp;0.004s | **0.005s**&nbsp;/&nbsp;**0.005s**&nbsp;/&nbsp;**0.003s** |
| Galaxy S10e | [FLE] Apothecary S02E02 | 0.081s | 0.010s&nbsp;/&nbsp;0.005s&nbsp;/&nbsp;0.002s | **0.002s**&nbsp;/&nbsp;**0.004s**&nbsp;/&nbsp;**0.002s** |
| Galaxy S10e | [FLE] Wistoria S01E02 | 0.100s | 0.003s&nbsp;/&nbsp;0.002s&nbsp;/&nbsp;0.001s | **0.005s**&nbsp;/&nbsp;**0.002s**&nbsp;/&nbsp;**0.001s** |
| Galaxy S10e | [Kawatare] Fate/strange Fake S01E02 | 0.027s | 0.011s&nbsp;/&nbsp;0.029s&nbsp;/&nbsp;0.013s | **0.009s**&nbsp;/&nbsp;**0.020s**&nbsp;/&nbsp;**0.012s** |

### Peak App RAM Usage (`VmHWM`)

| Device | Opening | Stock | 2026-11-26 (Mode 0/1/2) | Current (Mode 0/1/2) |
| --- | --- | ---: | ---: | ---: |
| Shield TV Pro 2019 | [FLE] Apothecary S02E02 | 604 MB | 630&nbsp;/&nbsp;606&nbsp;/&nbsp;607 MB | **625**&nbsp;/&nbsp;**574**&nbsp;/&nbsp;**576 MB** |
| Shield TV Pro 2019 | [FLE] Wistoria S01E02 | 740 MB | 706&nbsp;/&nbsp;692&nbsp;/&nbsp;710 MB | **678**&nbsp;/&nbsp;**670**&nbsp;/&nbsp;**667 MB** |
| Shield TV Pro 2019 | [Kawatare] Fate/strange Fake S01E02 | 778 MB | 777&nbsp;/&nbsp;757&nbsp;/&nbsp;760 MB | **752**&nbsp;/&nbsp;**723**&nbsp;/&nbsp;**702 MB** |
| Onn 4K Pro | [FLE] Apothecary S02E02 | 522 MB | 589&nbsp;/&nbsp;590&nbsp;/&nbsp;588 MB | **562**&nbsp;/&nbsp;**571**&nbsp;/&nbsp;**567 MB** |
| Onn 4K Pro | [FLE] Wistoria S01E02 | 644 MB | 645&nbsp;/&nbsp;636&nbsp;/&nbsp;640 MB | 655&nbsp;/&nbsp;**632**&nbsp;/&nbsp;**633 MB** |
| Onn 4K Pro | [Kawatare] Fate/strange Fake S01E02 | 657 MB | 658&nbsp;/&nbsp;668&nbsp;/&nbsp;671 MB | 702&nbsp;/&nbsp;**613**&nbsp;/&nbsp;**599 MB** |
| Hisense SmartTV 4K | [FLE] Apothecary S02E02 | 550 MB | 608&nbsp;/&nbsp;595&nbsp;/&nbsp;596 MB | **584**&nbsp;/&nbsp;**567**&nbsp;/&nbsp;**568 MB** |
| Hisense SmartTV 4K | [FLE] Wistoria S01E02 | 687 MB | 716&nbsp;/&nbsp;728&nbsp;/&nbsp;722 MB | **679**&nbsp;/&nbsp;**684**&nbsp;/&nbsp;**684 MB** |
| Hisense SmartTV 4K | [Kawatare] Fate/strange Fake S01E02 | 708 MB | 749&nbsp;/&nbsp;731&nbsp;/&nbsp;719 MB | **730**&nbsp;/&nbsp;**697**&nbsp;/&nbsp;**671 MB** |
| Galaxy S10e | [FLE] Apothecary S02E02 | 596 MB | 620&nbsp;/&nbsp;581&nbsp;/&nbsp;584 MB | **584**&nbsp;/&nbsp;**564**&nbsp;/&nbsp;**563 MB** |
| Galaxy S10e | [FLE] Wistoria S01E02 | 745 MB | 697&nbsp;/&nbsp;699&nbsp;/&nbsp;696 MB | **664**&nbsp;/&nbsp;**662**&nbsp;/&nbsp;**656 MB** |
| Galaxy S10e | [Kawatare] Fate/strange Fake S01E02 | 760 MB | 772&nbsp;/&nbsp;739&nbsp;/&nbsp;736 MB | **770**&nbsp;/&nbsp;**718**&nbsp;/&nbsp;**696 MB** |

All files were tested locally, so network streaming will have different results due to additional network, TLS, and buffering overhead. These are full playback comparisons (including JVM, MediaCodec, and Vulkan overhead), not a libass-only benchmark. Even in **Mode 0 (Exact)** with 100% bit-exact output (verified 0 diffs across 1,720 frames), current `master` cuts drops by **86.3%** on Onn 4K Pro (`3,733 -> 510`) and **95.3%** on Hisense SmartTV 4K (`3,262 -> 153`), and hits **0 drops** across all three openings on both Shield TV Pro 2019 and Galaxy S10e.

## Using It in mpvNova

Get the app from [mpvNova releases](https://github.com/Laskco/mpvNova/releases/latest). **ASS rendering mode** is under **Settings > Advanced** and defaults to **Performance (`1`)**. Reopen playback after changing it.

- **Exact (`0`):** Pixel-identical output (full rasterizer precision, full subpixel positioning, exact Gaussian blur selection, and exact `0xFF` alpha only) with all lossless speedups (multi-threading, plateau caching, vector-clip bounds, shadow reuse, zero-copy embedded fonts, NEON SIMD, and stale cache trimming).
- **Performance (`1`):** Keeps sharp readable text (`r2 < 1.25`) at exact Mode 0 precision and positioning to prevent text wiggle, while applying subtle approximations to `\p1` drawings and heavily blurred glow layers (`r2 >= 1.25`): `2x` curve tolerance, per-glyph outline LOD and contour clipping, half-pixel (`0.5 px`) snapping, a narrow small-blur fast path, and skipping nearly invisible `1/255` (`0xFE`) fade tails.
- **Ultra (`2`):** Same exact sharp-text protection as Performance (`1`), with stronger approximations for extreme particle, vector-drawing, and heavy-glow scenes: `4x` curve tolerance, stronger outline LOD, whole-pixel (`1 px`) drawing/glow and vector-clip snapping, and a wider small-blur fast path.

## Building

Autotools and Meson are supported. For Android, see [mpvNova's build scripts](https://github.com/Laskco/mpvNova/tree/main/buildscripts) and [libass build recipe](https://github.com/Laskco/mpvNova/blob/main/buildscripts/scripts/libass.sh).

mpvNova uses a pinned library revision, so changes here need to be rebuilt into the player before they appear in a release.

### Integration Options

| Option | Purpose |
| --- | --- |
| `ASS_EVENT_THREADS` | Compile-time define for multi-threaded rendering. |
| `LIBASS_EXPERIMENTAL_EDGES=0\|1\|2` | Selects Exact (`0`), Performance (`1`), or Ultra (`2`) rendering mode. |
| `LIBASS_RENDER_THREADS=1..4` | Sets the requested render-thread count; `1` selects serial rendering. |

The last two are environment variables, set before creating the renderer. Threaded rendering requires a build with `ASS_EVENT_THREADS` enabled.

### Companion `mpv` Subtitle Patch

When integrating this fork with `mpv`, `mpvNova` also applies an optional `mpv`-side subtitle patch in [`buildscripts/patches`](https://github.com/Laskco/mpvNova/tree/main/buildscripts/patches):

- [`mpv-ass-fade-upload.patch`](https://github.com/Laskco/mpvNova/blob/main/buildscripts/patches/mpv-ass-fade-upload.patch): reuses the packed subtitle atlas instead of re-uploading unchanged pixels during fade, color, and position animations.

## Issues

Report Android playback problems in [mpvNova's issue tracker](https://github.com/Laskco/mpvNova/issues). Include your device, player settings, and a sample or timestamp when possible.

## License

Based on [libass](https://github.com/libass/libass), under the [ISC license](COPYING). Original copyright notices are retained.
