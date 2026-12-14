# Media Cue Control 0.8.17

[한국어](README.md) · Author: **SunjooAn** · Windows x64 · GPL-2.0-or-later

An OBS Studio filter for the built-in **Media Source**. Drag a local video into OBS as usual, then add **Media Cue Control** as an audio/video filter.

- Studio preview: hold the first frame, or the configured In point, silently.
- Before the first preview, a background worker reads one file at a time into a shared 64 MiB still cache. Eligible sources are untrimmed local SDR 8-bit YUV 4:2:0 clips up to 1080p with default software decoding. If the still is unavailable, the native preview proceeds immediately.
- When a frame-zero still is already prepared, show it immediately on preview re-entry and restore it during decoder restart at the start of a Cut or Fade.
- Program entry: start playback when the transition begins.
- With looping enabled, Program repeats the selected In/Out range. With looping disabled, Out or EOF: hold the final picture silently. Play starts a new pass from the beginning/In. Ordinary Pause resumes in place.
- Resetting a nonzero In to the whole range restores the first-frame poster.
- Visibility traversal is shared per video frame; equivalent in-flight cue requests are coalesced. The five-second decoder policy is unchanged.
- Program Stop: hold the first/In frame silently until explicit Play. Pause keeps the current position. A new preview-to-program transition still auto plays.
- Leaving both program and preview: stop video/audio immediately, then close the native decoder after five continuously unused seconds.
- Sources shared with program keep playing. Visible sources in a scene are controlled individually; hidden items and hidden parent groups are excluded.
- A separate, silent video editor provides draggable In/Out handles, frame stepping, zoom and pan.
- Optional video thumbnails and audio waveforms are **both hidden by default**. Enable each checkbox as needed.
- Editing uses separate file readers. Applying a range during program playback takes effect on the next cue/program entry.

After the five-second idle timeout, preview restores the cached first frame when available and keeps the picture visible during the initial seek. Existing filter names and saved settings are preserved.

## Bulk management

Open **Tools → Media Cue Control**. Choose all scenes, preview, or multiple scenes. Search by source or scene, show only unfiltered sources, select all visible rows and apply. Shared sources are counted once, including groups and nested scenes. Active program sources are protected. Removing a filter also removes its saved In/Out settings in every scene sharing that source.

Optional automatic application to newly created local Media Sources is off by default and saved per scene collection. See the [0.8.17 release notes](RELEASE-0.8.17.md).

## Download and install

Download the ZIP matching your OBS version from [Releases](https://github.com/sunjoo1968-design/sunjoo-media-cue-control/releases/latest).

| Package | Tested target |
|---|---|
| `OBS32-MediaCueControl-0.8.17-Windows-x64.zip` | OBS Studio 32.2.2, Windows x64 |
| `OBS33-MediaCueControl-0.8.17-Windows-x64.zip` | OBS Studio 33.0.3, Windows x64 |

1. Close OBS and extract the complete ZIP.
2. Run `Install-MediaCueControl.cmd` as administrator.
3. For a custom or portable installation, run `Install.ps1 -ObsRoot 'D:\OBS'` in an elevated PowerShell window.
4. Open OBS, enable Studio Mode, and add the filter to each local Media Source, once per source.
5. Select the scene in preview and wait for its first/In frame before transitioning.

The packages use the matching OBS plugin folder layout and include no OBS, Qt or FFmpeg runtime DLLs. Use the runtimes provided by the tested OBS version. The installer checks the target version and dependencies and backs up an existing installation of this plugin.

## Manual program standby

Place the media in program and press OBS media Stop. Its prepared first/In picture remains visible and silent. Press Play to start from the cue; broadcast start/stop buttons are not intercepted. A fresh preview-to-program transition restores automatic playback. Attaching the filter to already playing program media does not rewind it. Wait for preparation before going live. No decoded frame can be shown before the file has initially loaded, and black frames contained in the file remain black.

## Range editor

Open the filter properties and click the range-editor button. Drag the green In and red Out handles, or click the timeline to scrub. Previous/next-frame controls, independent silent playback and numeric fields are available. Enable **영상 썸네일** for thumbnails and **오디오 파형** for waveforms. Ctrl+wheel zooms; the scrollbar or ordinary wheel pans. Apply saves the draft; Cancel discards it. The current UI uses Korean labels.

The waveform uses the maximum absolute amplitude across channels, preserving opposite-phase stereo. It stores at most 32,768 peak bins and reanalyses the visible interval when zoomed. It is a visual editing aid, not a dB meter or sample-accurate playback cutter.

## Validation and limitations

In six paired tests with the first frame cached, median time to first picture fell from 85.44 to 24.65 ms versus 0.8.14. Standby CPU and memory increased slightly. First Play passed 16 times per OBS version. Across 12 transitions, none of 252 output frames were black. See the [0.8.15 validation notes](RELEASE-0.8.15.md).

See [0.8.2 performance and playback results](PERFORMANCE-0.8.2.md) for that earlier build. The earlier 0.8.0 binaries passed **1046 checks** across OBS 32.2.2 and 33.0.0. Tests used real libobs, D3D11, native media sources, CUT/fade transitions and Qt editor windows. The practical load test used 64 filtered media sources with four 1080p videos playing and local 1080p60 H.264/AAC recording. See [validation](VALIDATION.md), [structured results](validation-summary.json) and [broadcast review](BROADCAST-REVIEW.md).

Unused decoder file handles and poster caches are released through the native source update path. Shared, preview and transitioning sources remain loaded. Re-entering preview silently prepares the first/In frame. Preparation and decoder destruction take time; requests are staggered, and Windows/FFmpeg/GPU allocators may retain reusable memory. Four-HD playback/cleanup recording and a rapid 64-source switching test are reported separately in [validation](VALIDATION.md). The rapid test still has rendering lag, so these results do not guarantee zero broadcast impact on every PC, codec or scene collection.

Local SDR video is the editor target. MP4 H.264/AAC, MOV ProRes/PCM and WebM VP9/Opus or VP8/Vorbis were tested. VLC sources, URLs, HDR preview and independent multi-canvas programs are outside the verified scope. Media preparation still takes time; the filter does not remove black frames already present in a file.

## Build

Use Visual Studio 2022 C++ Build Tools, CMake 3.28+, the matching OBS source SDK/import libraries, Qt 6 SDK and FFmpeg 8 shared SDK. Run `scripts/Build.ps1` with `-ObsMajor`, `-ObsSdk`, `-ObsImports`, `-FFmpegSdk` and `-QtSdk`; see the [build example](README.md#소스-빌드). No SDK or test media is committed.

Generate fixtures with `tests/Generate-Fixtures.ps1`. Tests require an isolated OBS runtime inside the parent workspace. Frontend helper modules automatically close OBS and must never be installed into a production OBS installation. `scripts/Package.ps1` is a maintainer script requiring the recorded validation logs.

## License

Copyright © 2026 **SunjooAn**. Distributed under [GPL-2.0-or-later](LICENSE). OBS Studio, Qt and FFmpeg retain their original copyrights and licenses; see [NOTICE.txt](NOTICE.txt). The creator/version display is not an Authenticode certificate signature. This is an independent project, not an official OBS Studio release.
