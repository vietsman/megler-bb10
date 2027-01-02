# What Megler for BlackBerry 10 is made with

Megler itself is under the GNU General Public License, version 3 (`LICENSE`). Its package also holds the works below, each under its
own licence; the texts are in `licenses/`. Where a licence asks for the source, the last column says where it is.

## In the player (`megler-player`)

| What | Licence | Source |
| --- | --- | --- |
| The Java framework, `core/framework` | GPL-2.0-or-later, here under GPL-3.0 | this repository; `core/framework/NOTICE` says where it comes from |
| FFmpeg 4.3.1: decoders, demuxers | LGPL-2.1-or-later (built without `--enable-gpl`) | https://ffmpeg.org/releases/ffmpeg-4.3.1.tar.xz, built by `tools/build-ffmpeg-qnx.sh` |
| eSpeak NG 1.52.0: speech, with its data | GPL-3.0-or-later; parts Apache-2.0, BSD-2, Unicode | https://github.com/espeak-ng/espeak-ng/archive/refs/tags/1.52.0.tar.gz, `tools/build-espeak-qnx.sh` |
| BearSSL 0.6: TLS | MIT | https://bearssl.org/bearssl-0.6.tar.gz, `tools/build-bearssl-qnx.sh` |
| libvpx 1.15.2: VP8, VP9 | BSD-3 | `core/third_party/libvpx` |
| libjpeg-turbo 1.5.3: JPEG | IJG, BSD-3, zlib. This software is based in part on the work of the Independent JPEG Group | `app/bb10/libjpeg-turbo` |
| libwebp | BSD-3 | https://chromium.googlesource.com/webm/libwebp |
| libxaac: AAC, xHE-AAC | Apache-2.0 | `core/third_party/libxaac` |
| libopus 1.5.2, its decoder: Opus | BSD-3 | `core/third_party/opus`, from https://downloads.xiph.org/releases/opus/opus-1.5.2.tar.gz |
| VisualOn's AAC encoder, as Android 8.1 had it: apps' recordings | Apache-2.0 | `core/third_party/vo-aacenc` |
| stb_vorbis 1.22 | public domain or MIT | `core/third_party/stb_vorbis` |
| zlib 1.3.2 | zlib | `core/third_party/zlib` |
| SQLite 3.54.0 | public domain | https://sqlite.org |
| OpenMAX's headers | Apache-2.0 | `app/bb10/openmax` |
| Mozilla's root certificates | MPL-2.0 | `core/cacerts` |

## In the Android root (`android-root.tar`)

| What | Licence | Source |
| --- | --- | --- |
| Android 9: framework, resources, ART, native libraries, Settings | Apache-2.0 | https://android.googlesource.com, tag `android-9.0.0_r47`; ART and libcore changed by the W10M repository's `tools/android9-art.sh` |
| libphonenumber, as Android 14 has it: phone numbers and what each country's are like | Apache-2.0 | https://android.googlesource.com/platform/external/libphonenumber, `core/framework-overlay/com/android/i18n/phonenumbers` |
| Android's core Java classes, of OpenJDK 8 | GPL-2.0 with the Classpath exception (below) | https://android.googlesource.com/platform/libcore |
| Android System WebView: Chromium | BSD-3 and others | https://chromium.googlesource.com/chromium/src |
| BoringSSL | OpenSSL and ISC | https://boringssl.googlesource.com/boringssl |
| ICU and its data | Unicode/ICU | https://github.com/unicode-org/icu |
| PDFium, as Android 14 has it: the pages of PDF files; with Anti-Grain Geometry 2.3, Little CMS 2 and OpenJPEG 2 | BSD-3; AGG's own, MIT, BSD-2 | https://android.googlesource.com/platform/external/pdfium, tag `android-14.0.0_r1`, `tools/build-pdfium.sh` |
| FreeType, in that: portions of this software are copyright © 2022 The FreeType Project (www.freetype.org). All rights reserved | FTL | https://android.googlesource.com/platform/external/freetype, the same tag |
| libjpeg-turbo 2.1, in that | IJG, BSD-3, zlib | https://android.googlesource.com/platform/external/libjpeg-turbo, the same tag |
| Expat; Bouncy Castle | MIT | https://libexpat.github.io; https://www.bouncycastle.org |
| Android's fonts, Noto Color Emoji | Apache-2.0; SIL OFL 1.1 | https://android.googlesource.com/platform/frameworks/base, https://github.com/googlefonts/noto-emoji |
| The time zones | public domain | https://www.iana.org/time-zones |

The Classpath exception: "As a special exception, the copyright holders of this library give you permission to link this library with
independent modules to produce an executable, regardless of the license terms of these independent modules, and to copy and distribute
the resulting executable under terms of your choice, provided that you also meet, for each linked independent module, the terms and
conditions of the license of that module."

## In the package's folder `google`

As in the packages of Megler for Windows 10 Mobile. The APKs are as their makers signed them, none of them changed; Megler's licence does
not cover them, and Megler runs without them.

| File | What | Whose | SHA-256 |
| --- | --- | --- | --- |
| `PrebuiltGmsCore.apk` | Google Play services 26.41.31 for armeabi-v7a | Google, its own terms | `38b3ae7392eef4d73507addf15fc9a0efe9893c03c000a0fff3ff441619d01f8` |
| `Phonesky.apk` | Google Play Store 53.7.23 | Google, its own terms | `beb4a3b38332f920f8aeb6e85cf7487d9378d94c8b90591670cbfe4ecd4cf86b` |
| `GoogleServicesFramework.apk` | Google Services Framework 9 | Google, its own terms | `df055d4dc6f3cddf2924b2334341c8f3c4807330c31c756659be4f1566e889e4` |
| `MicroGGmsCore.apk` | microG's Google Play services 0.3.17.252432, source for the metadata-only `MgcAgentGms.apk` (manifest and resources, no code; mgcagent serves GmsCore) | the microG project, Apache-2.0; source: https://github.com/microg/GmsCore/tree/v0.3.17.252432 | `e5e6cba078bdec812b5450599350e5c1a12c8b7438da5bf77123af170f8c1a35` |

The Android root holds code compiled ahead of time from that version of Google Play services (`ready/`), which saves the phone some minutes
of compiling.
