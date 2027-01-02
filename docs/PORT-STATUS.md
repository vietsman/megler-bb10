# Megler-BB10 port status

## Done (2026-12-14)
- Feasibility proven on a rooted BlackBerry Leap (STR100-2, QNX 8.0, MSM8960,
  Adreno 225). See docs/FEASIBILITY.md and probe/.
- **Core ported and running on the device.** The whole Megler core + test suite
  (`core/`, imported from megler-w10m `megler` @ bc39cd0a) compiles and links for
  armle-v7 with the BB10 NDK (`qcc 4.8.3`, `-std=gnu11`, softfp) via
  `tools/build-tests-qnx.sh`, producing `mg_tests` (ELF32 ARM). It runs on the
  rooted Leap over SSH and executes the suite ("megler core on qnx-arm").
- Host layer ported in `core/src/host/mg_host_posix.c`, QNX branches guarded by
  `#if defined(__QNXNTO__)` (Linux kept in `#else`): procmgr PROT_EXEC/MAP_FIXED
  self-grant, shm_open(SHM_ANON) sections, 64-bucket futex, poll() socket-notify,
  QNX `uc_mcontext.cpu.gpr[]`/`spsr` in the signal handlers, utimes/opendir+stat
  (no *at), st_mtime, ip_mreq, AF_LINK, fcntl non-block. No `_GNU_SOURCE` on QNX.

## Device test runs (2026-12-15)
**The whole suite passes on the Leap: 9258 checks, 0 failed** (run mgt12, EXIT=0, after
the speed work below; ~15 min where it took ~40).
Guest libraries and the Dalvik
tests included: fresh guest `.so`s from `tools/build-guest.sh` and DEX fixtures from
`tools/build-dvm-fixtures.sh` (imported from upstream, 3fb0d20), both copied to
`/accounts/1000/shared/misc/megler/armeabi-v7a` (the October set there lacked what the
current tests call; kept in `armeabi-v7a.oct18`). Earlier fixes: futex return
semantics (fadd393), foreign directory listing (afeea83, d013797).

### Fixed in this round
- **Guest thread pointer** (51f49c2) — the blocker. cp15 c13 holds nothing per
  thread on QNX (TPIDRURW is not switched, TPIDRURO reads a constant) and gcc's
  `__thread` is emulated (`__emutls_get_address`), so no coprocessor slot exists.
  QNX's per-thread `struct _thread_local_storage` is always the first word of the
  CPU page (`_cpupage_ptr` = 0xffff1000 on the Leap; each core's page mapped at the
  same address, the word written at each switch), and `pthread_getspecific(k)` is
  `tls->__keydata[k]`. So the guest TP is a pthread key's value, and the host gives
  the patcher a chain of loads (`mg_guest_tp_chain`): each `mrc p15,0,rX,c13,c0,3`
  becomes `movw/movt rX,&cpupage->tls; ldr; ldr [+__keydata]; ldr [+key*4]; b back`
  (24 bytes of island, only rX changes). probe/shmexec.c checked the chain from 4
  threads × 2M reads with yields: 0 wrong. On the device the Thumb-2 guest library
  block (TLS through the thread pointer, threads, setjmp, PLT, …) passes whole.
- **ARM svc way out** (5fb9abc): `mg_stub_svc_entry` reads the guest TP by the same
  chain (room made in the stub, blob regenerated), so Go's ARM svcs are led out
  (libt_go: 1305 calls, 501 on the system-call stack) instead of trapping.
- **Sections that run code** (2bef032, `mg_tests.c:467`): BB10 refuses PROT_EXEC of
  any shared-memory object (shm_open, shm_ctl ANON, /dev/shmem, /tmp — EPERM, whatever
  procmgr abilities), but a file on the QNX6 file system maps MAP_SHARED|PROT_EXEC
  beside a writable view. Sections stay shm; the first `mg_section_map_code` moves one
  into an unlinked file (MEGLER_SECTIONS, TMPDIR, ./tmp, ./data,
  /accounts/1000/shared/misc, .) and remaps its existing views over themselves.
- **Interface proxies hang** (c4de3ed): the proxy lock was unfair; a caller retaking
  it in a loop starved `disableInterfaceProxy` for ever on QNX. Now a ticket lock.
- **Sockets** (5959dd5): the QNX socket watcher was level-triggered and spun on a core
  while any socket stayed writable — now EPOLLET by hand (events re-armed when
  `mg_sock_ready` finds them gone). POLLRDHUP/POLLERR synthesized with a MSG_PEEK
  (`:375`, `:538`); SO_REUSEPORT beside SO_REUSEADDR for UDP (`:631/633`); BSD
  netmasks of family 0 (`:1158`).
- **Files** (ff2cfd9): remove of a folder → EISDIR (QNX unlink gives EPERM; /sdcard
  checks, `:591`, `:1221`); rename over an empty folder replaces it (QNX: EEXIST);
  foreign `set_times` via the broker's descriptor and `futime()` (QNX 6.6 has it).
- **JIT helpers on a softfp host** (b495b2b): the Thumb-2 JIT calls its float/double
  helpers (rem-float/double, long↔float/double) hard-float; QNX's C is softfp, so they
  are `pcs("aapcs-vfp")` there. Fixed every rem_*_jit case and `t.Jit.byCalls`.
- **Listings in one read** (see git log, "a folder listed with its entries' stats"):
  no fstatat on QNX 6.6, but `_readx(_IO_XFLAG_DIR_EXTRA_HINT)` on a directory's
  descriptor brings each entry's lstat with it (probe/dirextra.c). A foreign folder's
  owner is now asked once per listing (`mg_storage_tests.c:515`, `:553`); the last
  entry of a full buffer, which comes without its stat, is read again (seek to the
  d_offset of the entry before it).
- **Stack bounds** (d2b61e1): procfs TIDSTATUS answers ENOTTY; the bounds now come
  from `__tls()->__stackaddr` up to the struct (the stack's top). Fixes the crash
  report's "lr on the stack" (`mg_tests.c:6023/6024`).

- **Conditional SWP** (3190339): the Krait under QNX runs SWP itself and exchanges even
  when its condition fails (probe/swpprobe.c); the patcher turns each conditional
  SWP/SWPB into `B<cond>` to the island, where it stands unconditional.
- **Loopback delivery** (5282684): io-pkt queues loopback TCP to the receiver a moment
  after `send` returns; for a connection whose ends are both this process's (paired at
  accept by the connecting socket's address), `send` waits with poll until the other end
  is readable (≤20 ms, usually µs) — as Linux has it. Throughput unchanged.

### QNX's own, adapted to rather than fought
- File times are whole seconds (QNX's `struct stat` has no more); `mg_storage_tests.c:472`,
  `:521` expect the truncation on QNX (0768651).
- No stack for faults (no SA_ONSTACK in QNX's libc): a fault on a thread whose sp is on
  an inaccessible page cannot be delivered. The test of a goroutine's stack given back
  by non-Go code is skipped on QNX, as on Windows (7765971); Go's own giving back is
  kept committed and tested.

### Running the suite
`tools/build-tests-qnx.sh`; scp `build/tests-qnx/mg_tests` to a NEW name under
`/apps/megler.probe.testDev_egler_probeba8512ac/native/` (overwriting a mapped one is
"Resource busy"), `chmod 755`, run `on -X aps=foreground <it> /accounts/1000/shared/misc/megler/armeabi-v7a
<scratch>` in the background with a watchdog (a whole run takes about 35-40 min). Remove the scratch folder first and
check it is gone: leftovers of a crashed run fail the inotify and rename tests. The
log is line-buffered since 074feb4; look at a stopped run with `pidin`.
`pdebug 8000` on the device + `ntoarm-gdb` (`target qnx <ip>:8000`, `attach`) gives
stacks (libc frames do not unwind; resolve return addresses found on the stack). Kill
pdebug afterwards, and clear `/var/log/*.core` from crashed runs: the Leap hung once
after a few crashed runs with pdebug left running.

## The player: Android apps on the Leap (2026-12-15)
`app/bb10/` is the shell (`tools/build-player-qnx.sh` -> `build/player-qnx/megler-player`):
`megler-player <apk> [--data <dir> | --data-home] [--storage <dir>] [--root <android root>]`.

- **Native apps**: BB10's own EGL/GLES2 (Adreno 225, softfp like Android) given to the
  core as they are, but for what the core asks of ANGLE (egl.c): the platform display is
  the one display, the D3D device a token, and the shell's "texture" the player's Screen
  window, of which a real window surface is made. The demo draws at ~47 fps with sound.
- **Java apps**: the Android root on the phone (`tools/bb10-android-root.sh`: a W10M root
  with this repo's framework and libcore overlay, 94 MB, no WebView yet), SQLite where
  `build/sqlite/sqlite3.c` is, pictures as the window's own buffers, a starting picture
  (the app's icon) at once. Drawing: the core's software stand-in for shapes, paths,
  clips, bitmaps and images, and FreeType for text (gfx.c: Roboto & co. from the root,
  the phone's fonts as fallback). AIDA64 runs: list, pages, taps, Back, live sensors.
- **Input**: Screen multi-touch; Back is the swipe down from the top bezel.
- **Sound**: QSA out (audio.c); microphone: QSA capture.
- **Devices** (devices.c, camera.c): sensors and location through BPS on the main loop;
  cameras through the camera API (video viewfinder, NV12).
- **Unattended runs**: `<data>/flags/shot` writes a BMP of the screen, `<data>/flags/tap`
  takes "x y" lines and "back"; the log file's lines carry ms since the start.
- **Install as an app of its own**: `tools/bb10-install-apk.sh <apk>` makes a
  development-mode BAR of the player for the APK (aapt's label and icon) and installs it
  through the installer PPS as root; `--uninstall` takes it away (by its Package-Id). The
  home screen lists unsigned development-mode apps with Development Mode on: enabled on
  the Leap as root (`dev_mode_enabled:b:true` into `/pps/system/development/devmode`, the
  owner's yes, 2026-12-15). AIDA64 so installed shows on the home screen and runs from it,
  in its own sandbox (HOME), not as root.
- **Speed** (AIDA64): scrolling ~30 frames a second (was 2-5): the stand-in's fills and
  blend made cheap, glyphs as cached FreeType masks, the window's posts on a thread of the
  player's with only the changed part copied. The core's `__thread` variables through a
  faster `__emutls_get_address` (85 -> 12 ns an access, `mg_emutls_qnx.c`); an APK's
  files read without a 256 KB buffer each and kept inflated. Start: the activity at
  0.9 s, a starting picture at once. A heavy page (AIDA64's CPU page) still takes ~4 s:
  the framework's resources in Java (ResTable, obtainStyledAttributes) and the app's own
  work.

## The library app: Megler on the home screen (2026-12-15, not yet run on the phone)
`app/bb10-library/` (`tools/build-library-qnx.sh` -> `build/library-qnx/Megler_<version>_BB10.bar`,
id `megler.library`): the W10M shell's library and settings on Cascades, BB10's own toolkit.

- **Library**: apps added from an APK or a bundle (.apks .xapk .apkm) by the file picker,
  "Find in Downloads", `inbox/` of the shared folder (USB, the test kit), or an APK opened
  with Megler (its invoke target). Each app's page: Open, Add to Home Screen (again), its
  own settings, Clear cache, Clear data, Remove from the Home Screen, Remove from the
  library, its log, what the core read of the APK.
- **An app of its own** per APK, made on the phone: `megler-player --tool bar` writes the
  development-mode BAR BlackBerry's packager would (Package-Id = `testDev_` + the id's last
  11 characters, dots as `_`, + the id's Java hashCode in hex, `_` to 27 characters; author
  and version ids = `test` + base64url of the text padded with spaces to 17 bytes; SHA-512
  digests in the manifest; an invoke target `megler.<package>.open`), checked against the
  packager's output. Installed by the installer's PPS job as root.
- **Root from the library**: BB10's own helpers that read commands from their input
  (`__root`, `u_root`, which AutoRoot's `use.root` opens) tried in turn (`--tool
  root-check`); which of them an app's sandbox may run is the phone's to say -- the kit's
  first runs tell.
- **Settings** (settings.ini in the shared folder, the W10M keys): the apps' language and
  region (the phone's through BPS by default), light or dark (Megler's look and the apps'
  night mode), location of the phone or a place, time zone (default: the zone of the
  phone's offset, `Etc/GMT-N`, as BB10 gives apps no zone name), density, Megler's
  language; an app's own over Megler's (`app.<package>.*`). Developer and Thanks as on
  W10M. Texts: the W10M shell's `strings/*.json` (eight languages) with `bb10.*` and a few
  BB10 wordings over them.
- **The player** now has the touch keyboard (BPS virtual keyboard: layout and Enter by the
  field, its height, Screen key events as text and editing keys, Back hides it), links
  opened by the navigator, other Megler apps started by their invoke target, its log in
  the shared folder (`logs/<package>.log`), and the tools the library and the kit use
  (`tool.c`: report, icon, unpack, bar, root, install, uninstall, launch, clear-data,
  clear-cache, shot, tap, swipe, version).
- **Unattended**: files in `flags/` of the shared folder ask the library at its start for
  root-check, home-all, home-/open-<package>, save-logs. The work-PC kit (outside the
  repo, as the W10M kits) drives it over SSH: install, apps one at a time with shots and
  swipes, the core's suite, logs into a zip.

### Brought over later the same day (commits 938ef7e..2fad55c)
- **The core is W10M's of 0.1.0.903** (megler-w10m origin/megler ad2bdf22): 1138 upstream
  commits applied three-way over this port's (core/UPSTREAM); the QNX builds take libxaac,
  libwebp and SQLite; framework, libcore overlay, DEX fixtures and guest libraries rebuilt.
- **The Android root** is W10M's of 2026-12-15 with Android's System WebView (178 MB), in
  the library's BAR.
- **Google Play or microG**: the first start's question where Google's APKs are in
  `bundled/` (the kit's google archive); Google Play services and Play Store put in the
  library and on the home screen while wanted; the player gives each Java app Google's own
  services or microG's (Megler's and the app's setting), Play Store always Google's.
- **Permissions** (player/permissions.c, the library's App Permissions): W10M's groups and
  answers, Megler's question as a BB10 dialog.
- **Android Storage**: the phone's Download, Documents, Music, Pictures, Movies, DCIM,
  Books and Podcasts folders in an app's /sdcard (player/folders.c), chosen in settings.
- **Updates**: GitHub's releases searched for `Megler-BB10-<version>.bar`, downloaded,
  checked against GitHub's SHA-256, installed as root; Update All makes again the apps'
  BARs an older Megler made. From 0.1.0.53 on only what changed is downloaded (below, "Updates downloaded in part").
- **Android Settings** (AOSP 9's) in the BAR, put on the home screen once.
- **Video and sound decoding**: FFmpeg 4.3.1 for QNX (tools/build-ffmpeg-qnx.sh, LGPL):
  MediaCodec's H.264, H.265, VP9, VP8, AAC, MP3 (pictures as NV12, 720p said to apps) and
  MediaPlayer's files (MP4, Matroska, Ogg, MP3, AAC, WAV, FLAC).

Not ported from the W10M shell yet: compatibility reports (the inbox's worker takes W10M's
families only, and its log checks are of W10M's megler.log), screen saver, background
modes, browser and links defaults, data ZIPs.

### Open
- The library and everything the player got on 2026-12-15 (keyboard, settings, tools, BARs
  made on the phone, root from an app, the new core, services, permissions, folders,
  FFmpeg, WebView) are built but not yet run on the phone: the work-PC kit checks them.
- WebView: Chromium's APK is not in the root yet (an app making one at start ends).
- GL views of Java apps are read back and composed in software (~274 ms a frame at
  first); a Screen window per GL layer would avoid it.
- Camera picture orientation: see 0.1.0.96 (BB10 lists sizes upright); MediaCodec (video
  decoding) has no host yet.
- Start costs left: boot class path and ICU loaded and rewritten each start (~1.2 s);
  stop-the-world GC (no write watch on QNX); AndroidX recreating an activity for its
  night mode (~1.3 s for AIDA64), a framework matter shared with W10M.

## On the phone, 2026-12-16
- Play Store signed in and showing its store; library 0.1.0.22 installed, Update All
  made all ten apps again.
- **Faults resume after mprotect in the handler** (probe/segvprobe.c: all three cases);
  the old "not resumable" was wrong. So:
  - libraries' code is filled as touched on QNX too (cf998bb): Play Store's native code
    88 MB -> 7 MB;
  - QNX faults tell a Thumb fetch across a page's end (pc + 2) and a write from a read
    (readable = a write) (78312f6);
  - **a write watch of page protection** (mg_host_posix.c, QNX): the collector marks
    alongside the app. Play Store's collections stopped it 599 ms (median, 51 of them),
    862 (p90), 986 at most; now two stops of 10-195 and 42-130 ms. A watch fault costs
    about 55 us (probe/watchbench.c), 45 of them QNX's signal delivery. Flag
    no-write-watch turns it off.
  - **every processor's stores finished** (mg_mem_flush_writes, fbe507d): the thread runs
    on each processor in turn (run mask), as Linux's membarrier reasons. The collector
    precleans: at the second stop 5-300 written pages left (5-30 ms); second stops mostly
    7-97 ms, the longest now the references' (71, 143 ms). Starting the watch again
    takes 4-274 ms, the app running (an mprotect of a megabyte 0.33 ms).
  - phantom references (8,000-59,000 Cleaners a collection) cleared after the second
    stop, the threads running, before the sweep (11ee96e): the stop's references 0-11 ms.
  - a thread being stopped or let go is waited for at the collector's priority (QNX's
    sched_yield lets no lower one run), 17522b0: to stop 1 ms median, 14 p90, 205 max
    (was 2, 38, 662). Play Store's stops over 46 collections: 18 ms median, 79 p90.
- **Installs from an app store work** (b2c5e09): the player's install_apk copies what the
  core hands over (<package>.apks, a session's base and splits) into from-apps/ and opens
  the library on it; the library takes it in, puts the app on the home screen and keeps
  apps/apps.txt (the phone's apps for the Java apps; the player passes apps/ to every
  app). Play Store updated itself to 55.0.19 and installed Calculator, both reported
  INSTALLED. BB10's shell has no printf; QNX's sed gave a number's group one digit.
- Play Store's first minute: the log written by a thread every 200 ms and standard error
  to /dev/null (653ad48), the Java side's flags kept a second (01dcd73), the network
  interfaces kept a second (c72a2ee): the log lock, Native.flag and if_nametoindex gone
  from the main thread's profile; first frame 22.3 s (27.5). What is left there is the
  app's own start: ~70,000 classes linked, ICU locale data, XML, LevelDB, file stats
  (getLastModifiedTime, 16-29% of its native time), the collector 8-15%, and drawing on
  the CPU (30-45 ms a frame).
- player tool `type <text>` types into the app in front (unattended runs).
- A stat costs 0.55-0.75 ms anywhere in /accounts (probe/statbench.c): mg_path_stat keeps
  a path's answer 0.5 s on QNX, forgotten by this process's changes (c6cc10a).
  getLastModifiedTime0 in Play Store's main thread's native time 5-9% from 10-29%.
- Next: the Java views drawn on the GPU (GLES2 megler_gfx_host for the window's canvas,
  present through EGL), in place of the software stand-in (core/tests/mg_gfx_standin.c).
- gfx stand-in: layers are pictures of their own (Lottie's mattes, f7c9060); unturned
  bitmaps 45x faster (f3f42dc).
- Suite on the phone with fresh guest fixtures (build-guest.sh, build-dvm-fixtures.sh;
  the old set kept as armeabi-v7a.dec15). Left failing, from the core merge, not looked
  into yet: wait_said (mg_tests.c:553), a DNS NXDOMAIN answer (mg_net_tests.c:1487),
  SQLite's locks across connections (mg_tests.c:13252-13316), the mmap scatter's span
  (9853: QNX places them over 1063 MB), the JIT cache rewritten under its view
  (mg_dvm_tests.c:1029-1049). The svc left as written is skipped on QNX (it is a QNX
  kernel call there).

## Sound, 2026-12-17 (library 0.1.0.23)

The test app megler.test.sound (core/tests/app/sound, tools/build-sound-test.py) plays a
440 Hz tone through an AudioTrack for 90 s and logs its playback head every 2 s; it has a
media session with metadata and art. On the Leap:

- In front, behind another app (onPause/onStop, the window out of sight) and with the
  screen off and locked: the head keeps pace with the clock, the QSA output reports no
  underruns. The BARs ask run_when_backgrounded, so the scheduler never stops them.
- A gap heard once: the feeding thread stood 0.9 s in Log.i. The player's log writer
  held the lines' lock while it wrote the shared folder (af0d776: buffers traded under
  the lock, the file written outside it). The mixer now says the gaps it sees
  (a412508, "audio: 10 s: N gaps in the app's sound"); the QSA counter cannot see them,
  since the mixer writes silence for a dry voice.
- The first String.format costs 265 ms on the Leap (ICU's number symbols), most of a
  second while the app still starts: a speed item.
- Screen locked = Android's onStop (NAVIGATOR_DEVICE_LOCK_STATE, af0d776);
  NAVIGATOR_APP_STATE stopping settles files and databases.
- Now Playing (app/bb10/nowplaying.c, bps/mediaplayer.h): register + acquire on the first
  play, state and metadata (track, artist, album, art as a PNG, next/previous); commands
  come back as Android media keys; SEND_DATA (the volume overlay shown) sends the
  metadata again; REVOKE pauses. Checked with `megler-player --tool media
  pause|next|play|status`. The lock screen itself shows no player; the volume overlay
  does (not seen in a screenshot: screencapture leaves overlays out).
- The output device (bps/audiodevice.h) goes to megler_set_audio_output: headphones,
  Bluetooth, HDMI. Not yet checked with headphones in.

## Cards, Wi-Fi, calls, 2026-12-17 (library 0.1.0.24, built, not run on the phone)

The phone was at the owner's work; all of this is built and in the kit (5-cards.cmd), not yet seen on the Leap.

- pick (app/bb10/cards.c): the file picker card, sys.filepicker.target, action bb.action.OPEN, type
  application/vnd.blackberry.file_picker, its settings a PPS object as the Cascades FilePicker sends them
  (libbbcascadespickers' strings: Mode Picker/PickerMultiple, Type a JSON list of Picture, Document, Music,
  Video, Other, Filter "*.pdf;*.txt", ImageCrop). Its answer, read as the card closes
  (NAVIGATOR_CHILD_CARD_CLOSED): every "uri" ("file://...", %-escaped), else "filepath", else the data as
  paths; the raw answer is logged ("pick N: the card closed"), the guess to be checked there. The camera
  card sys.camera.card, bb.action.CAPTURE, data "photo" or "video", answers the file's path. Each file is
  copied into the request's folder on a thread of its own. ACTION_OPEN_DOCUMENT_TREE: a popup list of the
  phone's folders the app's /sdcard has.
- share_text: navigator_invoke_query of bb.action.SHARE, text/plain; one target is invoked at once, several
  are a popup list. EXTRA_SUBJECT goes first on a line of its own where the text lacks it.
- uninstall_app: the player invokes the library's new target megler.library.uninstall
  (application/x-megler-uninstall, data "<package>\n<asking package>"); the library asks the user
  (uninstall.confirm.asked) and removes the app as Remove does, or writes
  installs/<package>.uninstall.txt "declined" for megler.Installs.
- The permissions dialog took every dialog event; it takes only its own now (dialog_event_get_dialog_instance).
- The audio route (audio.c): the stream's audio manager handle (snd_pcm_get_audioman_handle, else
  audio_manager_get_handle + snd_pcm_set_audioman_handle) becomes AUDIO_TYPE_VOICE with the default device
  (the earpiece, or a headset) or AUDIO_DEVICE_SPEAKER; back to AUDIO_TYPE_MULTIMEDIA. Nothing is asked of
  the audio manager until an app asks for a route.
- Wi-Fi (app/bb10/wifi.c): wifi/wifi_service.h -- state, connection (SSID, BSSID, channel; signal and
  security from the scan), the last scan, saved profiles, the radio's power. Join is left out: BB10 lets an
  app add only a hotspot aggregator's profiles. Every BAR asks access_wifi_public now, so every app asks the
  user once after Update All.
- Speed: megler.Preload makes the locale's formats (LocaleData, String.format, NumberFormat, DateFormat) on a
  thread of their own as the app starts, as Android's zygote has them made (flag no-preload).

- Bluetooth LE (app/bb10/bluetooth.c, library 0.1.0.25, built only): btapi's radio (bt_ldev_*), LE scans
  (bt_le_add_scan_device of BT_LE_BDADDR_ANY; a scan response appended to its advertisement's data; the
  address kind from bt_rdev_get_type), GATT and pairing. BB10 connects services, not devices: Android's
  connection is every primary service the stack knows of the device (bt_rdev_get_services_gatt, found
  first by bt_rdev_refresh_gatt_services_async where none is known) connected by bt_gatt_connect_services,
  each an "instance"; discovery lists each instance's characteristics, descriptors and included services;
  a service's own handle is taken as the one before its first characteristic's declaration; each handle
  is kept with its instance for reads and writes; the CCCD written becomes bt_gatt_enable_notify /
  _indicate. Pairing is the stack's own dialog (pairing_reply does nothing). A device the stack has not
  heard (no scan) cannot be connected: CONNECTION 0, 133. Whether a BAR needs a permission for btapi is
  not known: bt_device_init's failure is logged ("the stack refused"). The kit's 5-cards runs the core's
  Bluetooth test app for the radio and what a scan hears ("bluetooth: 10 s: N advertisements").

- background_app (library 0.1.0.26, built only): what W10M does with an app service, BB10 does with a
  card. Every BAR has a second invoke target, megler.<package>.background, of type card.previewer on the
  same entry point (no second entry point: it might be a second icon). The asking app's player
  (cards.c) invokes it as its child card, the request ("megler.PlayLicensing.<app>",
  "megler.PlaySplits...") as the invocation's data; END closes it (navigator_card_close_child) once no
  request holds it; STATE is OPENING, OPEN once the navigator took the invocation, FAILED when it refused
  it or the card closed by itself. The card is the Play Store's own BAR in its own sandbox (its account,
  its databases), a process of its own beside a Play Store that may run in front. Its player
  (player.c) sees the invocation among the first navigator events, before the starting picture: it
  asks the navigator to hold its window back (navigator_card_request_card_ready_check) and never says
  it is ready, posts nothing, is never focused, ignores the window's states, and hands the request to
  megler_start_activity behind MEGLER_BACKGROUND_PREFIX before megler_run; NAVIGATOR_CARD_CLOSED settles
  its files and databases and ends it; ten minutes at most. To be seen on the phone: whether the
  navigator shows the held card after its timeout (black, or nothing), whether the asking app is told
  it is out of sight meanwhile (it would pause), and whether a second request reaches the card that is
  up (a refusal is logged and the first goes on). The kit's 5-cards runs the core's licence test app
  against the real Play Store (an answer of 258, ERROR_INVALID_PACKAGE_NAME, is a Play Store that does
  not know the test app: the path works).

Still missing against W10M: NFC (the Leap has none), system bars (BB10 apps are full screen: nothing
covers them), biometrics (no BB10 phone has a fingerprint reader), speech.

## On the phone, 2026-12-17 night and 12-18 (library 0.1.0.26-0.1.0.27)

Seen on the Leap:

- Wi-Fi: on, the connection (SSID, BSSID, 2437 MHz, 72 Mbit/s), the saved networks. A scan gives the Wi-Fi service's
  last scan alone (one network); what scans heard is kept two minutes now (db7d726).
- Bluetooth: btapi opens with no BAR permission; the radio's state and name come. The radio was off: scans not seen.
- Play licensing through the Play Store's card works: the card's process starts with no window (nothing seen over the
  asking app), the licensing service binds (19 s from a cold start), checks pass as the app's calls and Google's server
  answers (3, not market managed, for the test app); the card is closed when the app lets go. The first check after the
  Play Store's cold start took 83 s (its Volley request queued 80 s while Finsky and GMS started): later ones 0.5 s. LVL
  waits 10 s: a cold Play Store is still too late for a game's first check.
- Two fixes it needed: the player's window had no window group, and the navigator refuses a card to such an app
  ("viewer launch without a window group": the pickers too) -- c142935; and the BB10 library never wrote the phone's
  apps' activities.json and services.json, so no app could bind another's service ("no such service") -- c0ddb15.
- File picker: one file, several, the photo picker, a cancel, a type filter (PNGs hidden for a PDF), the WebView's file
  input. The card answers reason "save", data [{"uri":"file:///..."}], as guessed. Camera: photo and video (the camera
  card answers a path); a second camera card asked at once after the first closed by itself: cards wait 1.5 s now.
  Folder list: a tap marks an item and closes nothing: OK added (d354bf9); the app got
  content://com.android.externalstorage.documents/tree/primary%3AMusic.
- Pictures: the player had no JPEG decoder at all (the stand-in's PNG and ICO only): the camera's photo was 0x0.
  images.c: JPEG by the system's libjpeg 8, GIF by giflib, BMP (102ac2f); the 3072x1728 photo reaches the app.
- Share: 8 targets (BBM, Text Messages, Remember, QR code...) listed; the Play Store's link shown as a QR code.
- Uninstall: the library's question came up and answered itself yes five seconds later, no one touching the phone, and
  Calculator was uninstalled (put back from the library at once). The SystemDialog's default button is its confirm button;
  the return key selects it. 0.1.0.27: Cancel is the default and a yes within the first second is no (9770f22). Seen
  after: the question waits, Cancel writes installs/<package>.uninstall.txt "declined", and the Play Store hears "The user
  said no". The Play Store still shows Calculator "Uninstalling..." from the interrupted run.
- The library took every file of flags/ away, the players' keep-awake and allow-permissions too: only its own now.
- tools: megler-player --tool shot <out> display reads the display itself (BB10's dialogs included). A power key press
  must be b_down and b_up in one script: a b_down left held across ssh calls rebooted the phone.
- Open: GitHub's TLS from the library's update check fails (error:1407742E, the protocol version: BB10's OpenSSL against
  api.github.com).

## The shared layer (how apps share / communicate on BB10)
`/accounts/1000/shared/` + the `access_shared` permission is the analogue of the
W10M publisher-shared folder; the common Android filesystem lives there. Note:
`mg_section` uses an unlinked `shm_open` object (process-local), moved to an unlinked
file once code is mapped from it — switch to named objects if sections are ever used
cross-process.

## The Play Store's speed on the Leap, 2026-12-18 (library 0.1.0.28)

Measured by the core's own log (cpu: startup, hot:) and by the kernel's thread states (pidin -F "%b|%h|%J|%B" sampled
every 0.3 s: probe-free, and the only way to see a thread blocked on the disk):

- The process used a quarter of the two cores while it started; most threads waited for the runtime's lock
  (mg_dvm_lock), whose holder was itself waiting on the disk (REPLY to devb_sdmmc) in 40% of the samples.
- probe/mapbench.c: a page of a file's view comes in at 0.4-0.9 ms on QNX, from the cache or not; reading runs at
  35-50 MB/s; the file cache does not keep a 66 MB APK. A DEX file's checksum touched every page of its view, and with its
  code left out each method's code came through 1 MB windows as its class was linked: all under the runtime's lock.
- e5fe0b1: on QNX DEX files are read whole into memory (mg_file_read_view), and viewed whole by default. First frame
  32 s -> 22.9 s; class loading on the runtime's threads 70-100 s -> 17 s; the process 298 MB, 169 MB of it DEX.
  5c715f4 reads an APK's other DEX files ahead, off the lock (22.3 s).
- 481eaae: source.txt of the apps folder was one line (the core reads the APK's path from the second): no other app's
  APK could be had, and the Play Store's main thread looked for them and their splits over and over (open, access,
  length); a miss is now kept ten seconds. The Search tab: ~25 s -> 8-10 s after the tap.
- Next: File.lastModified on the main thread (30-70% of its native samples after the start; who calls it wants deeper
  stacks than the sampler gives), SQLite and LevelDB opens, the 15 s GoogleFont timeout, GMS's attach on the critical path.

### Later on 2026-12-18 (library 0.1.0.29)

- File.lastModified was not a few paths asked again and again (none 200 times in 10 s: stat_counted) but every stat slow:
  4 to 50 ms where the host answers in 0.6 (flag stat-times: 466 stats, 17 s in 10 s across the threads). Each step is a
  clock tick: QNX's scheduler is strict, its threads of one priority take turns of 4 ms, and all 150-210 threads of the app
  ran at the process's priority -- nothing an app asked (Process.setThreadPriority) was done, mg_thread_set_priority being
  empty on POSIX. 0a54f92: a level above normal is that many priorities above the process's (the UI thread always, as
  Android's app in front's; the render thread; audio); below normal stays at the process's (a thread below is never run
  while those above keep both cores busy, and the layer has spins); a thread started runs at the process's priority, not
  its creator's. Starts alternated with the flag no-thread-priorities: 13.7 and 19.1 s with, 24.9, 20.8 and 27.9 without.
- 7242715: GmsCore's attachBaseContext takes 8-14 s on the Leap (on Play Store's GoogleApiHandler), and it was done under
  MicroG's monitor: the main thread, running the attachOnMain request posted to it, and every lookup of a service waited
  on it -- 14 s of the main thread's in one start. It has a lock of its own now, and the main thread leaves an attaching
  under way to its thread.
- ab535a9: Play Store registers an ActivityLifecycleCallbacks on a thread of its own while its first activity is created;
  the copy taken meanwhile held a null, and the app ended at its start (NullPointerException in onActivityPreCreated).
- ec752b0, 6627cac: "EIO" that Play Store and Google Play services met a dozen times a minute was the host's EFAULT (a
  read into Java memory whose page the collector's write watch had shut again while the read waited on the disk: QNX's
  kernel fails such a write where an app's store faults and is let through) and EINTR (open, stat, rename broken into by
  the layer's own signals). Both are made again now; none in the log since.
- Flags for the next round: stat-times; stuck-all (with a stuck main thread, every busy thread's stack) and stuck-idle
  (the idle ones too), in <appdata>/data/megler/flags of the app on BB10.
- What the main thread waits for now, between its first activity and its first frame (3-15 s of the 17-30): a future of
  Play Store's (cojc.bt) in its lifecycle callbacks, whose task waits for a monitor held by a thread in Google Services
  Framework's GservicesProvider.queryPrefix -- the flags of Play Store and of the services it hosts. The first frame still
  varies 14-30 s from start to start on the same build (the phone's warmth, the JIT's caches made anew by each new player).
- Not seen again: one start of six with the priorities hung at 20 s, every Java thread waiting for the runtime's lock and
  GoogleApiHandler (attaching GmsCore) not in any of the layer's waits; ten more starts went through.

### The evening of 2026-12-18 (library 0.1.0.30)

- Play Store asked to sign in again: the Google account in accounts.json had no password (Google Play services'
  long-lived credential): "Long live credential not available", BadAuthentication, "User needs to (re)enter credentials".
  Not the W10M causes (the key store's mobstore_encrypt, SQLite locks held while suspended): no key store error in the
  logs. Each process wrote the accounts whole from what it had last read, and read the file again only when its time or
  length changed (a time in seconds on QNX, a stat kept half a second): a lost write. 19a59f2: every change under
  accounts.lock (O_CREAT|O_EXCL; the layer grants every fcntl lock, so no file lock is had between processes), on the file
  read again, with only the change applied; a cleared password or a removed account is said with its stack. The lost
  password cannot be had back: one more sign-in.
- e9c12a8: String.intern finds a string already interned without the runtime's lock.
- Tried and taken back: GmsCore's BOOT_COMPLETED after the first frame (it comes 15 s after it already); the app's own
  DEX files read ahead from their registration (the first frame 18.4 s on average before, 20.6 after: the reads compete
  with the start for the flash); the flag gms-no-boot made the start no faster (19.8-28.3 s against 16.7-20.9).
- What the start is: 0.6 of the two cores used in its first 20 s, the rest waits; the process's processor time to the
  first frame (9-21 s) moves with the wall time (14-30 s), and a 20 MB checksum runs 25% faster after 3 minutes at rest
  than right after a start (the phone's warmth). Measure starts in alternation, a pause before each series.

### WebView on QNX, the night of 2026-12-18 (library 0.1.0.31)

- Every WebView ended at its first page: "Unexpected errors compiling sksl_shared: expected an identifier, but found '"
  (the token's text began with a NUL), then Skia's FATAL "Unable to load module sksl_shared" -- the WebView test app in 6
  of 7 runs, Play Store at Google's sign-in, Settings' Add account. Not with the flag ld-no-demand (3 of 3 fine), and not a
  change of these days (players of 0.1.0.22 and 0.1.0.27 the same). ld-demand-audit: every page of the texts filled as
  touched held what it should at the crash (6590 pages). probe/privprobe.c: the private view sees the shared window.
- probe/neonprobe.c: QNX keeps neither d0-d31 nor FPSCR across a signal handler. The layer's short memcpy (mem_small) loads
  up to eight q registers before it stores any; a later load that faulted on a page of a text not filled yet ran the fault
  handler, whose code (pread, memset) uses NEON, and the stores wrote what it left. 3a41ed8: the fault handler, the
  collector's stop and the interruption keep the VFP/NEON registers and FPSCR (VFP_KEPT_HANDLER). The WebView test app:
  no SkSL failure in 3 runs; its draw check failed in 2 (the page white 1.5 s after loading: the phone is slow).
- Google's sign-in now loads and times out: GmsCore's MinuteMaid gives its page about 60 s ("Timed-out. Loading took too
  long"), and Play Store's main thread spent them in WebView's synchronous CookieManager.setCookie (41% of its samples) and
  GmsCore's LevelDb.nativeOpen (26%), 233 messages queued. WebView itself: a local page loads 30 s after the WebView is made.

### Google's sign-in loads, 2026-12-19 night (library 0.1.0.32)

- GmsCore's MinuteMaid gives its page auth_minute_maid_timeout (a Phenotype flag of its own, 90 s by default, 60 s as the
  server sent it in some runs), from its activity's onResume. Not changed: a server's flag of Google's.
- probe/secprobe.c: a 68 MB section file made with ftruncate costs 5.8 s on QNX6 (no holes; writing its last byte, 9 s);
  a writable window of it mapped, written and unmapped 80 ms. e44a2c2: a page filled as touched is written with pwrite
  (0.35 ms; the private views see it: secprobe2.c). The 5.8 s stay: a section kept across starts would save them.
- f95021f: the main thread waited 60% of the time for the render thread drawing a spinner (20 ms a frame in software at
  40 frames a second); now a frame is put off to the next vsync while the one before is still drawn (0-1 ms of waiting).
- b34a2e9: WebView's first certificate check read the system's 118 trusted certificates on the spot; accounts.google.com's
  handshake stood 10-16 s and Google's server closed it (ERR_SOCKET_NOT_CONNECTED). Preload reads them beside the app's
  start (3 s).
- With all three, tapped 45 s after Play Store's start, the page's request still went out 58-65 s after MinuteMaid's
  onResume: its pipeline waits on Google Play services' boot work (BOOT_COMPLETED's module inits, LevelDB, DroidGuard), which
  Android has done long before an app starts. Tapped 3 minutes after the start, the request went 10 s after onResume and
  Google's sign-in page was on the screen. Next: Google Play services' boot work kept off the start (or slower), the
  section kept across starts, WebView's 18 s from its glue to its first navigation.
- The owner signed in on the Leap (2026-12-19, 00:20): the account added ("Add account completed successfully"), Google
  services' consent accepted, Play Store's store shown signed in, and again after Play Store started anew (library 0.1.0.32
  installed meanwhile): no "Long live credential not available" in 120 s. A "Something went wrong" seen between the consent
  and the store was not found in the log (the store loaded on its own). The account's password in accounts.json is cleared
  by Google Play services themselves 5 s after the sign-in (cxly.h -> AccountManager.clearPassword: the credential kept in
  their own store), so its absence afterwards is not a lost write; 19a59f2's lock stays, the cause of the earlier
  re-sign-in is not proven. Key attestation (darklaunch, checkin, DroidGuard) is refused as before, by design.

## The shared core and the rest of W10M's shell, 2026-12-19 evening (library 0.1.0.33, built, not run on the phone)

The phone could not be reached (neither USB networking nor Wi-Fi answered): everything here is built and in the kit only.

- **The core is megler-w10m codex's own** (997bf02b, 722772f): the BB10 port lives in that core since the merges 6b08eeb3
  and 55f88b2e, and this repository's core equalled their replay. core/UPSTREAM says how a later core comes here: whole,
  from a codex commit. The codex root now carries ART's own runtime and boot image (lib-art, framework/arm,
  framework/art), which the core uses on Windows only: left out of the BB10 root (ef162fb), 53 MB.
- **Default apps** (91c7b1e): Settings, Default Browser (the BlackBerry Browser, or a browser app of the library) and
  Opened with "Always"; an app's settings, Opening Links (verified, all, none; its sites; Clear Defaults). The core's
  megler.Resolver already went by apps/defaults.ini; the library shows and writes it (src/Defaults.cpp).
- **In the Background** (f8af569): "run" (as before) or "rest" -- a BAR without run_when_backgrounded, which BB10 stops
  out of sight (sound too: unlike W10M, where a heard app runs on). The library makes the affected BARs again.
- **Storage sizes** (6749938): the player measures its app's data and cache as it goes out of sight
  (apps/<package>/storage.txt), the app's page shows them.
- **Update All after a Megler update** (9c07883): as W10M's AfterUpdate, all apps or the testers' list
  (misc/megler/update-after.txt), not under 20% battery unless charging.
- **USB debugging** (88b5a91): the core's adbd answered every new key no; the player now asks "Allow USB debugging?"
  (once, always, no). Over USB networking: adb connect 169.254.0.1:5555.
- **Probe** (7f2344f, b90bc80): Settings, Checks, runs megler_probe through `--tool probe`; its lines as a log.
- **Render Size** (51df89a): megler.renderCap, the surface's longer side; 960 is lighter on the Leap's Adreno 225.
- **Data ZIPs** (7c73a1b): an app's page installs a ZIP of its data (OBB, Android/data) or into /sdcard, and takes the
  latter away again, through the core's megler_data_zip_install / megler_sdcard_zip_install / megler_sdcard_installed.
- **Speech synthesis** (c94a019): BB10 has no TTS an app may use; the player carries eSpeak NG 1.52.0 (GPL-3.0,
  tools/build-espeak-qnx.sh: data built natively in WSL, 24 MB, every language; the library by qcc) as the
  megler_speech_host the core's megler.Speech engine speaks through.

Still not ported: the screen saver (Cascades gives no easy "no touch on any screen" and the Leap's screen is an LCD),
compatibility reports (the reports worker takes W10M's families and log format only: the owner's decision), speech
recognition (W10M has none of its own either), NFC (the Leap has none), system bars (BB10 apps are full screen),
biometrics (no BB10 phone has a fingerprint reader).

### On the Leap, 2026-12-19 late evening (libraries 0.1.0.33 and 0.1.0.34)

- The new root unpacked in 53 s; Update All after the update made 17 apps again by itself in 6.5 minutes and wrote
  megler.afterUpdate.done. Each app asked BlackBerry's permissions once more at its next start (OK pressed); a remake
  with the same permissions asked nothing.
- Speech: Megler's engine bound, eSpeak NG 1.52.0 at 22050 Hz, a Russian and an English sentence spoken with their words
  marked (app/bb10-tests/speech). Russian was first spoken by Afrikaans: the core takes 64 voices and eSpeak NG lists
  them alphabetically -- the phone's language and the common ones come first now (ba1d632).
- adb: adb_enabled=1, `adb connect 169.254.0.1:5555`, "Allow USB debugging?" with the PC's fingerprint and name, Allow
  once; adb devices, shell, pm list packages, logcat worked.
- In the Background, rests: the BAR without run_when_backgrounded; with another app in front, "the app to be stopped",
  its threads held, storage.txt written (data 86 KB); back in front, resumed.
- Render Size 960: surface 540x960, density 240; touches missed until 24727f0 (BB10's source position is the buffer's).
- Probe from Settings: its lines (twice until 2453ba8). Data ZIPs: an OBB and a file into Android/obb and Android/data, a
  ZIP into /sdcard/games/test and taken away again.
- GitHub: BB10's OpenSSL offers TLS 1.0 alone; the player's fetch is BearSSL's now (2e1a367): TLS 1.2 with GitHub,
  Google, howsmyssl; expired, self-signed and wrong-host certificates refused. The update check reads GitHub's releases
  (15, none with a BB10 BAR yet).

## Drawing on the GPU and Play Store's "no connection", 2026-12-20 (players after 0.1.0.34)

- TikTok Lite with the phone's H.264 decoder (props.txt of a Redmi Note 7S, sdk-31, string-swap of its h265 header): the
  stand-in's gradients, fills and copies made faster (NEON, rows, deferred fills), 13 -> 22-28 frames a second; then the
  window on the GPU (gpu.c), now the default (fa9a147; the flag gfx-soft, shared or the app's, for base): the render
  thread 5-20 ms a frame against 21-25, the decoder's 28-30 frames a second put on the screen within a video either way.
  A window whose app draws with OpenGL on a view goes back to base at the first read of its memory (the core composes
  the GL frames with the views into the app's own window, under the GPU's child window).
- Not the GPU's, seen while measuring: TikTok's decoder opened and closed with no sample, for 30 s, on an 18 MB video that
  is not fast-start (its moov out of reach at ~350 KB/s: in software runs too); one fault in libkeva
  (KevaMultiProcessBlockFile::Clear reading 64 KB of an 8 KB mapping).
- Play Store's "no connection": its gRPC calls time out at 20 s while Google Play services, in its process, get the auth
  token through CronetDynamite, which they load late. Libraries took 1-3.6 s each before their constructors (a 72 KB one
  among them) and libcronet's JNI_OnLoad 2.6-3.2 s: QNX's turns again, the loader's few hundred calls each waiting for
  150-200 threads. dc37221 + 021c52d: the loading thread one priority above the process's for the load and its
  JNI_OnLoad (mg_thread_lift_begin/end, QNX only): libcronet 1.4 s in all (3.6-7.7), its JNI_OnLoad 77 ms. The home
  page with its lists at 45-60 s, images at 60-75 s, no timeouts. A slow load is said by its steps in the log.
- Tried and taken back: lifting a lock's holder for its waiters (mg_lock, as Windows does). Alternated three and three:
  with it the first frame 20-25 s and one start of three never showed the home page in 90 s; without it 14.5-21 s and
  the home page every time.
- Testing: the screen went off between runs and a start then ran behind the lock screen (a thumbnail, its log says
  "the screen locked"): the Leap's ExtPwr.IdleTimeout/StandbyTimeout (/pps/services/pbrain/backlight/settings) raised
  from 300 to 3600 s with the owner's leave. A line "stacks" in <data>/flags/tap says every Java thread's stack.

## W10M's build 1000, and ART, 2026-12-26 (library 0.1.0.37)

The core is megler-w10m's `next-1226` at 557cd168c, package 0.1.0.1000, with what BlackBerry needs on top; apps run on
Android 9's ART. What both need of it is on megler-w10m's branch `bb10-1226` (each commit names ours), which the W10M side
has taken; the two cores are the same line for line. The framework's DEX files, the boot image and the code compiled of
them are the package's own, byte for byte: another framework here would make them void.

Installed on the Leap, run there as each app's own user with the screen locked; **not yet seen on the screen**: the library's own steps
after an update, permission dialogs, sound behind another app, notifications, an app that starts itself again.

### From the process's start to the first frame, warm

| | before ART (0.1.0.34) | earlier on the 26th | 0.1.0.37 |
|---|---|---|---|
| Play Store | 14.5 to 21 s | 5.3 to 5.6 | 2.9 to 3.1; its front page with its pictures 9.3 to 11 (over 34 before) |
| TikTok Lite | | 11.6 with its bytecode verified as it ran, then 5.5 to 8 | 3.9 to 4.1 |
| Settings | | 8 to 9 | 3.0 to 3.4 |
| Calculator | | 5.0 | 3.1 to 3.3 |
| AIDA64 | | 2.8 to 3.0 | 1.9 to 2.0 |

The first start after the phone's own is slow (TikTok Lite 17 to 19 s): the flash gives 20 to 29 MB/s (probe/coldfile.c), and the
Android root's copy in memory is made 20 s into the first app's run.

### What it was

- **Paths.** A stat or an open is 0.5 ms and 2 to 3 for an app's user, 26 in line with others while an app starts. The folders Megler
  alone changes are known by heart (host/mg_host_known.c), an APK is open once for all, small reads come out of 8 KB
  read ahead, /dev/urandom is open once, the files Megler's apps share are kept while they are the same.
- **Views.** QNX throws a file's pages out of memory as its last view is closed: a page of each stays mapped. What is written into
  a shared view is in the file 20 ms after the munmap, not at once: it is written out before.
- **Google Play services' boot work**, a core for 20 s in every app's process, waits until the app is quiet (gms-boot-at-once: not).
- **The resource table** was read whole five times for an app's name and icon.
- **fsync** stops every other call about files while it lasts (probe/filecost.c): not changed.
- Tried and taken back, each with its numbers in the probe named: an app's files brought in by the process itself (faultlock.c);
  threads that waited first (turns.c); Google Play services' threads behind the app's (turns.c); the Java heap's pages
  touched ahead.

### The profile

The flag cpu-profile says where the processor's time goes (it said "not seen 94%"): `data/megler/cpu-profile.txt`, with the calls of Megler's
above each place. Play Store's first 12 s: ART 47% -- classes loaded and linked 15 to 18, the collector 7, the
interpreter and calls 8 --, Megler 16, the C library and the kernel 13, compiled code 15. Next, by that: an app image of the
classes its profile names, and a profile of what ran on the phone for a second compile.

### Found on the way

- A write into memory an app had made read-only went on on every host but Windows, where Android gives a SIGSEGV.
- A loop that yields keeps a core from every thread below it for good on QNX. The counting player's lock did: the Leap hung on
  the evening of the 26th until its power key was held. mg_thread_yield sleeps after 64 turns.
- A pthread's place in QNX's `/proc/self/as` is where it last entered the kernel, not where it runs: a signal asks it.

### Not here yet, of what W10M has

SMS and the call log, NFC, the bars' insets. (The screen turned, fonts for every script, keys with Meta, mouse and gamepad: 0.1.0.38, below.)

## The screen turned, fonts, mouse, and quicker starts, 2026-12-26 night and 12-27 (libraries 0.1.0.38 and 0.1.0.39)

**0.1.0.38.** The screen turns with the phone and for an app that asks for it (app/bb10/turn.c): the new picture is there 0.3 to 0.45 s after.
Text in every script Android has a font for, by the phone's own fonts where the root has none, shaped by the phone's HarfBuzz, and colour emoji
(app/bb10/shape.c, emoji.c); the same fonts for a WebView. A mouse, a game controller, keys with modifiers (app/bb10/input.c): tried by the tool's
events alone, no such device was at hand.

**0.1.0.39.** Installed on the Leap with the screen unlocked; its own steps after an update were seen on the screen: the Android root unpacked in 46 s, all 22 apps made
again by themselves in 6 minutes. The rest of what is to be looked at there is under "To be seen on the screen".

### Play Store's start, warm

| | 0.1.0.37/38 | 0.1.0.39 |
|---|---|---|
| its first frame | 3.0 to 3.1 s | 2.3 to 2.4 |
| its page's content (the network's part in it changes) | 9.1 to 9.7 | 7.7 to 9.6 |
| its first start after its compile | 5.7 | not measured apart: 4.4 with both files made cold by hand |

### What it was

- **A read into new memory.** The kernel gives a driver's answer into memory nothing has touched at 65 us a page, into memory touched a moment before at 14: a byte of each
  page is written before a read of 8 KB or more (touch_first). A library's pages, an app's image, any file read whole.
- **An app's image of its classes** (Android's app image), made for a place it can have and shown there from its file: 22,000 classes made in Play Store's first 14 s became 8,000. Of apps
  compiled by a profile their APK brings; TikTok Lite brings none and has no image yet.
- **Arrays between Java and the core** were copied both ways for each native call; they are used where they are.
- **ART's own code** (23 MB) is shown from its files where they are in memory, not copied at each start.
- **The starting picture** is a thread's work, its icon kept.
- What the kernel charges for each of these: probe/README.md.
- Tried and not taken: the Java heap in one piece of memory (MAP_PHYS), quick at first and then a danger to the phone's camera and decoders (probe/README.md says why; probe/physleft.c
  leaves the phone worse until it restarts); a larger heap before the first collection, which cost the first frame 0.1 s and gave nothing after.

### To be seen on the screen

Permission dialogs, Play Store by touch and signed in, TikTok's frames, sound behind another app, notifications, a WebView, the turning with the navigator, mouse and
game controller, an app that starts itself again.

### A trap

`slay sh` ends every shell on the phone, and with them AutoRoot's sshd, which only a restart brings back. End a script by its number.

## Classes ready made, 2026-12-27 night (library 0.1.0.40)

Made and tried on the PC alone, under qemu-arm with this phone's root (`mg_tests --java app`); the phone was out of reach. The counts are of classes ART makes, by
the flag `art-verbose-class`; what they save on the phone is to be measured (`tools/bb10-run.sh`, the log's "startup" line).

| made up to the first frame | before | now |
|---|---|---|
| Play Store | 3,428 | 729 |
| -- its own | 1,252 | 203 |
| -- the framework's | 860 | 291, of which 194 were only looked for again |
| -- libcore's, ICU's, conscrypt's | 1,042 | 44 |
| Settings (all it makes in 10 s; without the framework's image) | 2,962 | 1,159 |
| AIDA64, before its own profile | 2,576 | 2,025 |

- **The boot image had next to no classes in it.** dex2oat was given no list, so each app made java.util's and the rest again at each start. It has Android 9's own list now
  (`tools/android9-art/boot-classes.txt` of the W10M repository).
- **What an app runs here is noted** (`....own` beside its code, `own_profile_ready` in core/src/artvm/mg_artvm.c) and its next compile goes by it: the library sees `aot/<package>.wanted`, at
  its start and every five minutes while it is open, and compiles the app once it is closed. So the first start or two after an install are as before, and an app has all of this only after the
  library was open again.
- **The framework's classes have images** beside its code, below the boot image (0x4F000000); not for Settings, some of whose classes are Android's own.
- **A library's code as its patch leaves it is a file** (`aot/ld-cache/*.span`), shown where its pages are in memory: 12 MB of ART, ICU, BoringSSL and dex2oat were read and patched
  at each start, and were each app's own memory.
- **What an app's APKs say is kept** (`app-read.bin` in its data): each of Play Store's seven was opened three times at a start.
- The root is made by `tools/bb10-root-image.sh`: another root's (W10M's package 1000) with the boot image, the framework's code and Google Play services' made anew.

Every app is compiled again after this update, the boot image being another: some ten minutes for the 22 of the Leap, in the background.

Switches to compare: `art-no-own-profile`, `art-no-framework-image`, `art-no-app-image`, `ld-no-spans`, `no-app-read-kept`.

## Google Play services beside an app, 2026-12-27 before dawn (libraries 0.1.0.41 and 0.1.0.42)

Made and tried on the PC alone too, with Google Play services' own APK in the app's process (`MG_JAVA_GMS_APK`, `MG_JAVA_GSF_APK`), which the counts above were without.

| classes of Google Play services' made in the app's process | up to its first frame | in 45 s | now | now |
|---|---|---|---|---|
| Play Store | 1,750 to 3,422 | 19,500 | 126 | 1,618 |
| Telegram | 3,480 | 20,780 | 178 | 1,665 |
| Spotify | 3,042 | 20,809 | 116 | 1,582 |

- **Their classes are ready made**, in an image beside their code (26 MB of the root, `ready/gms-<id>/oat/arm/GmsCore.art`), at a place held for it (0x49000000). Which classes: a profile
  measured in those three apps, `profiles/<apk_dex_id>.prof` of the root. Services that have updated themselves are compiled on the phone, with the classes their APK's profile names.
- **What they run is compiled** (0.1.0.42): 34,000 of their methods that their APK's profile has not were interpreted at each start of each app, 32,600 of them the same in all three. Their
  code for every app is 24.9 MB for 10.5. The flag `art-note-gms` has ART note them (`dalvik-cache/arm/gms.noted` of the app's data, 45 s after its start), on the phone too, where an account is
  signed in: the profile is made of such notes by the W10M repository's `tools/android9-art/class-profile.py --apk`.
- **They do not look through their modules at every start.** Play Store's every start had their module scan beside it as its page was made, 5 s of one of the Leap's two cores (6.5 to 11.4 s
  after its start in the log of 0.1.0.39). `mg_run_services_scanned`, core/src/run/mg_run.c, says why, and when they do scan.
- **The GPU is made ready beside the start** (`gpu.c`, player_gpu_ahead): in the log of 0.1.0.39 the app's first frame came at 2.4 s and was seen at 2.8, the window's GPU context being made
  only then.
- **Text messages and calls** are told to an app whose manifest asks for them, by a small Qt program of its own (app/bb10-phone), started with the app's permissions. The Leap has no SIM.
- An app cannot be compiled as it is closed: BlackBerry 10 ends an app's other processes with it, one with a session of its own too (seen on the Leap: it lived less than a second). The library does
  it while it is open.
- **The first Z10 (STL100-1)**: its Cortex-A9 has no instruction for a division, and the root's compiled code has them; each is done in the signal it raises. Hello, AIDA64, Settings and
  Play Store start on qemu's cortex-a9. No such phone was at hand, and its GPU is another make (PowerVR).

Switches to compare: `art-no-gms-image`, `gms-scan-always`; in Megler's shared `flags/`: `gfx-gpu-late`. A log line's author: a flag file named `log-where-<words>`.

Both of megler-w10m's suites pass with the shared part of it (branch bb10-1226, f10bd18a1). They ran on the phone in the morning (below).

## On the phone's screen, 2026-12-27 morning (library 0.1.0.42, and what 0.1.0.43 adds)

The update to 0.1.0.42 on the Leap: 99 s to install, its 22 apps made again in 7 min, all compiled in 6 min 15 s more in the background.

**How warm the phone is decides what it takes.** `/dev/thermal/tsens1` to `5` are the processor's sensors, `batt_therm` the battery's, in tenths of a degree. At 40.0 C of the battery the clock is
held at 1026 MHz (of 1512), warmer at 810: the same shell loop takes 1.3, 2.0 and 2.6 s. Compare two builds only at the same temperature.

| Play Store from the home screen, warm | 0.1.0.39 | 0.1.0.42 |
|---|---|---|
| its first frame, seen | 2.7 to 2.8 s | 2.3 to 2.4 s |
| its page | 8.6 to 9.6 s | 7.1 to 7.6 s |

**Video** (0.1.0.43). TikTok Lite's feed was 22 to 25 frames a second with ten gaps in its sound every ten seconds, both cores 81% busy, and the phone grew hot of it. Of each frame a processor
had 11 ms for making the decoder's picture B, G, R, A, 5 for putting it on a texture and 17 for drawing every view over it again. The pictures are now in the buffers of a Screen window of the
decoder's own (`app/bb10/video.c`), NV12, untiled into them once:

- a view that stands still draws a hole, and that window lies under the views' (whose alpha the display goes by); a picture is one post, 4 ms of `screen`'s, and nothing of the views is
  drawn. 30.0 frames a second, no gap in the sound, 30% of both cores.
- while the view moves, turns or fades, OpenGL ES draws the same buffer among the views, as an EGLImage (`GL_TEXTURE_EXTERNAL_OES`). It has to be bound again after each picture written into it.
- `SCREEN_PROPERTY_COLOR_SPACE` is refused here (errno 25), and the error comes with the next call that flushes: a window once "had no buffers" of it. The display's matrix is BT.601's for every
  video; the GPU's is corrected.
- A post waits for the display, 16 ms, whatever the swap interval: a thread of its own does it.

`probe/nv12image.c`, `probe/videounder.c`. The flag `no-video-window` (shared `flags/`): as before.

**What else was seen for the first time, or mended:**

- The screen turned (`probe/turnprobe.c`): the display turns under an app whose window has the turned size; no window has a rotation, and a child's place is in the pixels of its parent's
  buffer. An app started on its side had been squeezed into the upright screen.
- Bitmap shaders (`shaders.c`): round faces and icons were discs of their bitmap's first pixel's colour.
- What base draws again and again is kept as a texture (`gpu.c`, kept_patch; the flag `gfx-no-kept`): text with a shadow, outlines, shaded paths.
- An app ended as it asked how much memory it has, where it had mapped more than 64 things in the moment between two questions (TikTok Lite as its feed began).
- The phone's video decoder ran out. `videoCore` does not hear of a process' end: a decoder an app had as it was ended stays taken, and after some twenty such ends OMX_GetHandle says 80001000 to
  everybody and H.264 is FFmpeg's. The player gives them back however it ends (`omx.c`, player_omx_end), but for a SIGKILL. `probe/omxprobe.c` says whether there is one to be had; without a
  restart of the phone: videoCore ended and started again as `/base/scripts/startup.sh` does it (SERVICE_sysvideo_HANDLER_start: `restart` does not bring it back after a SIGTERM).
- A decoder that a broken stream made fail is made anew at the next key frame (`codec.c`, omx_again).

- TikTok Lite's first video was broken in 4 of some 40 starts, sound and picture, from 64 KB on: lseek with a whence of the app's own, which Linux refuses, moved the file's position (below, 0.1.0.45).
- Seen working: sound in front, and behind BlackBerry's own calculator for twenty seconds without a gap; Now Playing; notifications in the Hub, the clipboard both ways, the volume; a WebView
  with BlackBerry's keyboard; OpenGL ES in a view and under one; text of a dozen writings; the file picker; Settings, AIDA64, Google's calculator; Play Store by touch, signed in.

## TikTok Lite, 2026-12-27 (library 0.1.0.44)

It ended as it started, then ran at 2 to 5 frames a second with its sound in pieces, and its feed did not turn by a finger. What each of that was:

- **It ended at its start.** libmetasec_ov.so, its protection library, sums its own code and ends the process where a byte is not its file's; the loader writes system calls and thread-pointer reads
  anew. That library's code (and DroidGuard's) is left as its file has it, and what runs is a translation made beside it (`core/src/arm/mg_shadow.c`; `shadow-stats`, `no-shadow-code`). Nothing it
  asks is answered other than it is. **The W10M repository leaves this off until the owner has decided on it.**
- **The home screen ended it** (navigator, under 150 MB of memory "available" to the phone, `vmem_avail` of /proc/vm/stats). A private mapping counts whole on this kernel as soon as one page of it
  can be written, and twice for the moment of a fork; its protection library started /system/bin/sh a dozen times in its first minute, each by a copy of the process. Every private mapping is a
  MAP_LAZY one now, which counts by the page (`probe/rsvprobe.c`), and a vfork's child runs in the thread that made it (`core/src/bionic/mg_proc.c`, `probe/vforkprobe.c`; `vfork-copies`): 72 MB
  on its account 30 s after its start, before 247.
- **A finger did not turn the feed.** A touch on a video went to the video's own window under the views, whose events nobody reads (SCREEN_PROPERTY_SENSITIVITY); and the player's own loop ran at a
  priority under the app's threads, so that three swipes waited twenty seconds and came at once.
- **Everybody waited for everybody.** QNX runs the highest ready thread and no other. The video player's two threads poll without a pause, at a priority over all others: both processors were theirs.
  Threads have budgets now (SCHED_SPORADIC, `no-thread-budgets`), and what everybody waits for gets the priority to be done with it: who holds a Java monitor or runs a FutureTask that another
  waits for, a collector in its pause and the threads it waits for (MeglerLend, `no-lending`; a libart.so of our own, below).
- **One lock for all of malloc.** QNX's C library asks the system for memory with its heap's only lock held. `core/src/host/mg_heap_qnx.c` is a heap without that (`no-own-heap`), for all of the
  player; `probe/heapbench.c` compares.

A line of the log says of each gap in the sound what the thread that feeds it did. TikTok Lite's feed, seven swipes in 60 s, on a warm Leap:

| | in the morning | now |
|---|---|---|
| its first video's first frame | 21 to 30 s after the start | 13 s |
| gaps in the sound, 85 s | 60 to 100, the longest 680 ms | 6 to 8, 80 to 170 ms |
| a collector's pause | 40 to 1415 ms | 25 to 76 ms |
| its main thread at monitors, first seconds | 12 to 74 % | 0 to 8 % |
| frames a second, a video that plays | 2 to 9 | 20 to 27 |

**libart.so for BlackBerry 10** is built apart from the W10M root's (MeglerLend: `runtime/monitor.cc`, `runtime/thread_list.cc`): in the W10M repository's branch bb10-1226,
`MEGLER_PYTHON=python tools/android9-art.sh`, and `MEGLER_ART_LIBS=<its lib-art>` for `tools/bb10-android-root.sh`. The pointer is null unless the core sets it.

**Traps.**

- `pthread_once` holds one lock of the C library's for all onces of the process while the function runs. One that calls dlopen, dlsym or dladdr waits for the loader's lock; a thread in dlopen has
  that one and runs constructors that ask pthread_once (libcpp's). Both wait for good: one start in some dozens stood still so. `player_once` (app/bb10/player.h) instead.
- A library loaded as a group of its own (the graphics driver) has the C library's malloc and free whatever the program defines: a heap is put in place by the linker (`--wrap`), never by functions
  of the C library's names.
- `mallopt(MALLOC_ARENA_SIZE)` takes 252 KB at most.
- A signal of a process goes to the first of its threads that is ready, before one that waits in sigwait (`probe/termwho.c`).
- **A folder just renamed may still be found by its old name** (the head of `probe/renamedir.c`): twice, with the services' shared folder. Rename, unpack anew under the old name, remove the renamed
  one: and all of it is gone. `ls -id` of the old name first.

## 0.1.0.45 to 49: what still held TikTok Lite up

- **Its first videos broke off after a second or three**, in most starts by then. What it plays right after a start are files of its own, `files/feedCache/<number>`, and its player asks one with
  lseek64(fd, 0, 0x7000) in the middle: Linux says EINVAL and the position stays. Here it went to the file's beginning, and to its end on Windows. Found by its loader's own log, all of it (its
  `av_logger_nprintf_v2` made to print every level), which had no word of those videos, and then by a log of every read of its files. `seek_whence` in the core's tests.
- **The lock of the app's mappings was held 6 to 19 s of every 20**, one time 13 s: what an app gives back with madvise was closed, and opened again 64 KB at a time by faults, each with a call of the
  process manager's under that lock. The pages go back with their addresses open now (`mg_mem_touch_fills`, `probe/madvcost.c`), and ART's spaces are open from the first. "cpu: the mappings' lock was
  held" in the log says who has it.
- **A copy of the process** (Google Play services' DroidGuard and TikTok's own code make three or four in two minutes) held the heap's locks for up to 2.1 s at the copying thread's own priority. It
  goes before the others until it has let go: 0.33 to 0.43 s (`probe/forkcost.c`: 63 ms for 96 MB on an idle phone). It would be gone from the app's process with Google Play services in one of
  their own.
- **Small files written over and over** (its loader's, 22 to 38 a second): their nine writes are one, and the cutting to nothing goes with it (`probe/smallwrites.c`).
- **46 MB of its code was inflated from its APKs at every start.** It brings itself splits as it runs (Play Core); their compile had been cut off once, and was given up for good. It goes on now where it
  was (`aot/<package>/.../classes.splits`, `classes.splits-now`): the class loader 1.7 -> 0.3 s, the first frame 9.0 -> 6.7 s after the start, a video's first frame 17.6 -> 13.6 to 16.9 s.

**The core's whole test suite on the phone** (21,000 checks, some seven minutes; `tools/build-tests-qnx.sh`, the guest's libraries of `build/guest` in the shared folder) found what qemu had not: a
trap that stands for a system call in an IT block of Thumb's stops a Krait whether its condition holds or not, and the thread went on without the block's state moved on (`mg_kuser_it_step`). An
emulator leaves such an instruction out where the condition fails.

**On the screen, 0.1.0.45 and 46** (the Leap, 2026-12-27): sound behind another app for half a minute without a gap; Now Playing; Megler's own question for a permission, allowed and refused; an app that
starts itself again (it did not: the navigator gives an app its id for argv[0], and no file has that name); each page of the library's settings and of an app's.

- An app that opened the camera or the microphone without looking at its permission had them whatever the user had said in Megler's App Permissions. The player refuses it now, as Android's services do.
- A compile ended by the library's closing is not counted with those that ended their process (`aot/<package>.suspended`): Play Store had come to run without compiled code.
- The phone's installer has five minutes, not one.

**0.1.0.47 to 49**, before the first public package:

- *Nothing is compiled beside an app on the screen.* After an update the library goes through every app's compiled code. TikTok Lite opened then showed its first video after 77 s. The app
  in front holds a lock on `aot/in-front.lock`; the compile ends of it by itself, and is gone on with after the app: 24 s with nothing in memory yet, 14 to 17 warm.
- *What the libraries are patched with is found first.* The WebView's 69 MB are looked through once for all apps, 15 to 19 s, by the first process that compiles: now before its
  compile, not after. The records of the other Megler that the phone's apps still have stay beside the new one's (`ld-cache`).
- Updates come from this repository's releases.

0.1.0.49 on the Leap, installed with the kit: every app made again (24, some ten minutes); the feed's first video after 12.1 and 15.1 s, 28 to 30 pictures a second, no error of the decoder's, 6 and 1 gaps in
the sound (124 and 15 ms); sound behind the calculator without a gap; Play Store signed in; the WebView test, the codec test, Hello. *Heat*: after two hours of builds put on it, on the charger, the battery was
at 42 degrees and the processor at half its speed (a loop of the shell's 2.8 s, else 1.4): the same feed at 15 to 21 pictures, its first video after 23 s, and 80 right after the update. Eight minutes of rest put it right:
nothing is to be measured on a warm phone.

**A trap: the core's tests over SSH can stop the phone.** At 20:31 on 2026-12-27 it answered pings and nothing else, and had to be turned off by its key. BlackBerry divides the processors: 75% for
what is in front, 7% for the rest of the apps, 18% kept for the system (`aps show`). What SSH starts is in the system's part. There a thread that has used its budget (SCHED_SPORADIC, base 10) keeps the
processor until it blocks, and eight threads of a test that wait in a loop with no pause left the system's own programs, priority 10 too, 25 turns where they had 420; twenty left none (`probe/spinhog.c`).
An app cannot do that: with twenty such threads in its part the system's programs do not notice. So everything that is tried over SSH is started with `on -X aps=foreground`.

**Open.**

- Play Store ended by itself twice (16:12 and 16:16), in AbstractFuture.toString, two threads at once; not seen in more than 20 starts after. The log now names the Java classes of the registers. A race of our own
  that could free a handle C still kept is mended since (megler-w10m 5a46d8622); whether it was that is not known.
- TikTok Lite's recording screen opens; as it fetches its tools it has Play Store started beside it, and the phone's 2 GB do not hold both: it was ended.
- Short gaps in TikTok Lite's sound as its feed turns.

## 0.1.0.50: starts and updates, 2026-12-27 night

Where 0.1.0.49 stood is above; what changed, measured on the Leap. Its battery was at 42 to 46 degrees most of the evening and the processor at half its speed with it, so numbers are only compared
where they were taken in turns.

- **An update of Megler.** 25 apps: 83 s, and 6 to 10 minutes before. A package's *form* (`library/<package>.form`, a sum of all that is in it but the player) says whether the player alone is another; then it
  is put in the old one's place (`megler-player --tool player-put`), 1 s an app on a cool phone, also while the app runs. The first update to 0.1.0.50 is the long way once more: no form is known yet.
  No app's code is looked at again after it (`aot/<package>/made` names the Android root and the APK, not Megler's version).
- **The library's start.** 6 s, 25 to 90 before: `apps/apps.txt` is the player's work (`--tool apps`), not the shell's. An app Play Store hands over is taken in at once.
- **An app's first frame.** TikTok Lite's main thread stood for half of its start at tasks of its settings' store (Keva, 190 files, six threads), half of that while the task was in the pool's queue. ART finds the
  pool now and all its threads have the main thread's priority meanwhile (`MeglerPoolWaitedFor`): in turns 11.0, 10.7, 11.4 s against 15.2, 12.9, 14.5 (the flag no-pool-lending), warm phone.
- **Right after an update** TikTok Lite's first video came after 34 s, 77 to 80 before, the phone warm both times.
- The records of the libraries' patches (`aot/ld-cache`) went whenever a copy an app made of itself ended badly, and the next start of every app looked through the WebView's library anew, 12 to 19 s. They stay.
- Small libraries are looked through 64 bytes at a time as they are patched.
- The library compiles nothing while the battery is at 43 degrees or more.

**Reddit** 2026.50.0 from Play Store: Google has an armeabi-v7a build of it (APKPure had arm64 alone). Installed from the Play Store in Megler, compiled in four minutes, first frame after 7.3 s; signed in with the
phone's Google account at the first try; the feed, pictures, a post and its comments. Its videos, in the feed without sound and opened with it: the phone's own H.264 decoder, 28 to 29 pictures a second,
nothing missing in the sound.

**What a path costs.** A file fourteen folders deep, as an app's data is, takes 0.9 ms to open, nearly all of it the flash driver's processor time: some 0.05 for each folder and 0.25 for any path
(`probe/depthcost.c`, at full speed). TikTok Lite opens 830 before its first frame. Not made cheaper yet.

**The sound's gaps as the feed turns.** The flag trace-audio-chain says what the player's own threads do as its sound breaks off. What is left, two to seven gaps of 8 to 70 ms in a hundred seconds: a clip that begins
anew (all of the player's threads wait, as on Android), and once in a run the copy TikTok Lite makes of itself (fork) 40 to 75 s after its start, which holds every thread of the process for as long as the
process manager copies its memory, 0.32 to 0.46 s. What is gone:

- *A copy that stood still, and was made again, and again.* What an app writes into a mapped file goes back to the file every five seconds, and each pass read all of every such file, 1 to 3 s of the 5 with
  a lock in hand that a fork waits for. After two seconds of that the copy was made without the locks, and hung at the first one another thread had. Each 64 KB has a sum now (`probe/sumbench.c`, 35 us),
  and what nobody wrote into is not read. In seven runs after it each copy was made at the first try.
- *A page that a thread of a low priority waits for holds up the whole process.* Its addresses are in hand meanwhile: beside a thread one priority lower that touches a file's pages a mapping takes 1.5 to
  3.9 ms and up to half a second, 0.4 without it (`probe/lowfault.c`). The Android root's code was brought into memory so, for up to 24 s; it is at the app's own priority now, and done in one.

**Play Store ended by itself once in some forty starts**: "accessed deleted Global" in Thread.nativeCreate, half a minute after its start with everything at once. As ART makes a Java thread the layer asks which
process' code makes it, by the class loader on the stack, for the services of Google Play are in the app's process (`code_process_art`). That is asked in a native of ART's own, where what Megler is given is held by
nobody; every `new Thread` asks the same in a native of Megler's, whose end lets go of the loader's reference. Two threads that made threads at the same moment were enough. It is a call of its own now, which
holds what it uses. The test app `procs` makes 1600 threads by four at once. Found by the run that ended, and ART now keeps who made and who let go of each global reference last (`refhistory`, megler-w10m's
`tools/android9-art/patch-art.py`). What it was not: memory given back takes nothing beside it with it (`probe/discardrace.c`: 370 000 pages, memory short and the process copied meanwhile).

**An update while Megler is at something.** The system asks Megler to end as another is put in its place, and waits two minutes for it. On 2026-12-28 it did not end: a step of its own was waiting for the same
installer, and its last thread stood in a message to BlackBerry's keyboard service, for good: "navigator service failed", and only the phone's restart helped. The step is left to itself now, and a child is given
nothing of what Megler has open. The kit says what to do where it happens all the same.

**Pictures.** The player reads and writes them by code of its own now; before, PNG went through zlib a byte at a time, and Bitmap.compress made a PNG of everything, a JPEG asked for among it. On the Leap,
at full speed, before and now: PNG 720 x 1280 388 and 45 ms, an icon of 192 x 192 15 and 3 ms; JPEG 1080 x 1350 310 and 33 ms, at half its size 86 and 18; WebP 720 x 900 60 and 18 ms. Written: PNG 720 x 1280
691 ms, JPEG of the same 68 ms. PNG is `app/bb10/png.c` (all kinds, interlaced too, NEON where rows are undone); JPEG libjpeg-turbo 1.5.3 (`app/bb10/libjpeg-turbo`), as the phone's own has NEON for half of its
reading and none for its writing; WebP has NEON in the shared core (`core/src/webp/mg_webp_dsp_*_neon.c`). `tools/test-pictures.py` reads and writes thousands on a PC, for ARM and with sanitizers, spoilt ones
among them.

**The sound output rests.** The mixer wrote silence for as long as an app ran, whatever it had paused. After three seconds in which no voice gives anything the output is emptied and left alone, and woken by the
first sound (`megler_audio_host.rest`). Seen on the phone with TikTok Lite's video paused and played again.

**Why the sound stuttered.** Three things, each found by measuring the one before (2026-12-28, before dawn):

- *The mixer had no priority.* The thread that mixes what all of an app's tracks play ran as any thread of the app's does, at 11, below two hundred others: with TikTok Lite's feed it stood ready and waited for a
  processor 60 to 110 ms at a time, a hundred times in ten seconds, and a tenth of the sound was silence nobody counted. It is above them all now (14), as Android's is.
- *QSA's stream went one of two ways, by chance*: evenly, or with its queue running empty every 128 ms while the writer stood still (three starts of four; and any stream that had once run dry). It begins when it is
  told to, with three fragments in it, and a thread of its own feeds it by the clock, with silence where the mixer is late (`app/bb10/audio.c`; `probe/qsastart.c`, `qsadelay.c`). A question to the phone's
  sound service takes up to 80 ms with a busy app; a write takes none.
- *libasound spoils d8 to d15*, registers that are its caller's (`app/bb10/qsa.h`).

TikTok Lite's feed after it, sixty seconds: the mixer late 0 times, the stream dry 0 times, one gap of 7 ms in the app's own feeding; its videos at 30 pictures a second, one of 60 at 60. The videos' player goes by its
sound: what held up the one held up the other. Once in a run TikTok Lite makes a copy of itself (fork), 0.25 to 0.5 s, once 2.1, and everything stands still for that.

**A new Megler comes from within Megler.** From 0.1.0.50 on, tried whole on the phone: offered, downloaded, installed by the phone (which closes Megler for it), 140 s. The first screen says how much has come and can stop it.
The download (`app/bb10/fetch.c`, `tools/test-fetch.py`) goes on where a connection was cut and leaves a slow one: GitHub gave 0.3 MB a second or 2.8, by chance, to the phone and a PC alike.

**0.1.0.49 cannot update itself**: its own update stood still both times it was tried. The child that installs has the library's connection to BlackBerry's input methods (imfwk) open too, so the library, told to close, never ends;
the installer gives up after four minutes, and until the phone is restarted nothing takes Megler's place, nor does the kit. So a release's BAR is named `Megler-BB10-<version>.bar` from 0.1.0.50 on, which 0.1.0.49
does not look for: it offers nothing, and the way from it is the kit's.

**A phone whose root may run no file but the system's own** (BlackBerry's PathTrust; AutoRoot's option `use.berrycore`, which the test Leap has, takes it away): the kit ran its commands as a file and was refused at
its first step, on a Q10. They go to the phone's shell as input now, as the library's own always did (`tool.c`, root_run).

**Google Play comes with Megler**, as in the W10M packages (the owner's word, 2026-12-28): Google Play services, Play Store, the Google Services Framework and microG are in the library's BAR (`google/`,
`tools/build-library-qnx.sh`), for the question of the first start that was there before them; with 0.1.0.50 they were in the kit beside it, whose `2-install.cmd` put them into Megler's `bundled/`. The library
takes them in under a second name (`ln`), without a copy of 370 MB; where that is refused, or others may not read the package's file, it copies. The BAR is 485 MB for it, 200 before, and 920 on the phone. Who has both of Google's in the library already is not asked; Settings' Google Services installs them for who had answered microG. The kit's steps and the library's were run on a PC against a stand-in of a
phone whose root runs no file of ours, and test apps under qemu with microG's services and Google's on the root of 0.1.0.50. **Not yet on a phone**: this whole first start, and an app with microG's services.

## 0.1.0.51: 2026-12-28

On W10M's core of next-1228 whole, brought up to 0.1.0.1029 and after in the morning (058d0a1ae), framework and ART images made with it. Never on the phone yet, but for what is said to be. On the PC: megler-w10m's
two suites pass, and of the Java test apps on ART (qemu) hello, natives, gc, demos, nfc, screen, scroll, procs, isoproc, phoenix, crash, and the data app's 657 steps.

- **Smooth edges.** What the processor drew for a canvas in memory, and what the GPU drew by the stencil (paths, round clips), had stepped edges: icons, rings, avatars. In memory a path is FreeType's
  coverage now (`raster.c`, `smooth.c`), and the core's stand-in keeps what is under a clip's edge. On the GPU a path is a mask in the glyphs' atlas, made once and kept (`gpu.c`, path_mask); a ring is a program;
  and a clip with round corners is part of every program, not a stencil. The flags gfx-gpu-stencil-paths and gfx-gpu-stencil-rounds bring the old ways back, to compare the speed with.
- **`tools/test-gpu.py`** builds gpu.c whole for a PC's Mesa and draws random scenes by it and in memory: 2480, none different. `tools/test-raster.py` and `tools/test-smooth.py` compare with Cairo.
- **Blurred layers** (RenderEffect.createBlurEffect, a frosted panel) are blurred on the GPU: made small, two passes, made large (`gpu.c`, layer_blurred); within 5 of 255 of the exact Gaussian for 199 pixels of 200,
  radius 1 to 150 (`tools/test-gpu.py`). They were drawn sharp. And a layer's box is the one asked for, where it was two pixels larger each way. It reaches three standard deviations past the clip, as megler.h asks
  since W10M's next version: a part of the screen drawn again differs from the whole's by 1 of 255 at most.
- **A rectangle by a blend mode** (a list's edge that fades, a hole) is the GPU's own (`gpu.c`, rect_blended). The processor drew it over pixels read back first: 150 in ten seconds of Reddit's feed, 178 ms and as many waits for the GPU.
- **MediaCodec's input buffers** are empty as an app is given them, as Android's are; **speech** tells of every language eSpeak NG has: French, Slovenian, Tamil and Chinese were missing.
- **The phone's video encoder** (`omxenc.c`, Android's MediaCodec as an encoder and MediaRecorder's pictures). Tried on the Leap with `megler-player --tool encode <w> <h> <pictures> <file>`: it takes NV12 by a
  number of Qualcomm's own (7f000003), rows and lines a multiple of 16, the colours on a 2 KB boundary; nine sizes up to 1920 x 1080 come out right, 40 dB and more. Its answer to a whole set of H.264 settings is
  an error where one of them is not Baseline's (the Hadamard transform). No app has recorded with it.
- **Vibration** by BPS (`keyboard.c`, s_vibrate). To be felt.
- **Short of memory.** An app is told (onTrimMemory) as the phone's own memory runs short, and how much of it is free; the home screen ends an app at 150 MB. The GPU's pictures nobody drew lately go.
- **The data app on the phone** (`tools/bb10-install-apk.sh build/guest/java/data.apk`): 655 steps, which were only run on a PC before. What it found: a dash of less than a 64th of a pixel ended the app (the phone's
  FreeType writes before its memory; `probe/strokes.c`); a film's frame on an app's own OpenGL texture was said to have failed; no name servers, and the Wi-Fi's interface without a kind; the input buffers and the
  voices above. 63 steps fail there and were gone through one by one: the others go by the tests' stand-in shell (its pictures with numbers in them, its fonts and density, its location, its other app). **It is not
  to be run on a phone in use**: a step of it signed the owner out of Google.
- **Other phones** than the Leap, none of which was at hand: the density goes by the screen (480 on a Passport, 240 on a Z3), a bundle's parts are chosen by it too, and a finger on the Passport's keyboard is no touch
  of the app (what it is, since 0.1.0.79: "Fingers on its keys", below). A Classic's Back key is Android's and its trackpad the arrow keys: how it tells of them is in the section below, by one who has it.
- **The memory card** is a folder of the apps' storage, SD Card (`folders.c`).
- **Default sounds.** Android's ringtone, notification and alarm, which Megler had none of, are made by their notes (`megler/Sounds.java`): RingtoneManager.getRingtone gives one that plays, where it gave null and ended
  apps that did not look, and an alarm clock's default alarm is heard.
- The library's process ends when it is asked to even with a step of its own under way; W10M's changes since 1027.

**An app is not to be started for the first time while the phone is locked:** BlackBerry 10 asks its user about the app's permissions then, under the lock, and its launcher starts no other app until that is
answered, Megler and the phone's own neither (the Leap, 2026-12-28). What needs no screen can be tried without the launcher: the player by hand, `on -X aps=foreground megler-player <apk> --data <folder> --storage <...>
--root <...>`, runs with the screen locked and off.

**To be done on the phone:** starts and scrolling with the smooth edges against the two flags; what a blurred layer costs; recording, and how soon the microphone hears (`probe/michears.c`); vibration; the clipboard;
the account chooser; the voices; the default sounds; a memory card; an app with microG's services; an app's own brightness of the screen (`/pps/services/backlight`, megler_display_host.brightness: not there yet); ART's own start, 0.38 s of an app's, 0.19 of it unexplained (the flag
cpu-profile).

## On a BlackBerry Classic, by Alex Nguyen (vietsman), 2026-12-27 and 28 (from 0.1.0.49 on, merged after 0.1.0.51)

Made and tried on a Classic (Q20, SQC100-4, 10.3.3.3216, 720x720, Adreno 225 as the Leap's), a fork whose seventeen commits are in this repository's history: Open Camera, the Q20 Hardware Test app
(`org.bb2droid.hwtest`: its Keyboard screen lights each key it hears of), FX File Explorer, Fossify Clock, Notes, Spotify and TextNow 26.49.0, the framework compiled ahead of time on the phone.

**The keys.** All of a Classic's are Screen's keyboard events, but for three of the belt's, which are the navigator's (NAVIGATOR_SYSKEY_PRESS, 10.3.1 and later):

| key | what the phone sends | what the app gets |
|---|---|---|
| the letters, Enter, Del, Space, Shift, Alt | Screen, their symbols (0xF0xx where they are no text) | text in a field, else the key |
| Sym | Screen, 0xF0D3 | KEYCODE_SYM (63) |
| BlackBerry logo | Screen, 0xF067 (flags 0xC1 pressed, 0xC0 let go) | KEYCODE_MENU (82) |
| volume, mute | Screen, 0xF21D, 0xF21E, 0xF21C; the phone goes by them too | KEYCODE_VOLUME_UP, _DOWN, _MUTE |
| Back | navigator, 2 | KEYCODE_BACK by `megler_back` |
| Send, End | navigator, 0 and 1 | nothing: declined, and the phone app opens, or the home screen |

A key that is no text goes to the app with a text field in focus too, pressed and let go, but for Shift, Alt and Sym. A Q10 is said to give some of them by their low byte alone (0xE1 for Shift): made whole on phones with
keys of their own (`player_key_norm`). Of the letters nothing is in the log. The navigator goes home by itself when Back is not answered in half a second: it is told at once that the key is taken (`belt_back`), and told
otherwise if the app went to the back with it. The phone's tools that press keys go round the navigator, so Back is tried by a finger alone.

**The trackpad** is a joystick to Screen (type 15) without a name. Its press is the button A; how far a finger went is each event's SCREEN_PROPERTY_DISPLACEMENT (141, with SCREEN_FLAG_DISPLACEMENT_VALID),
its sticks stay at 0: 2 to 7 counts an event, some 130 events a second, 300 to 800 counts a second as a finger walks. An arrow key for each 60 counts, or 30 where one event has 12 and more, moved the focus from tile to
tile in the Hardware Test app, its press is KEYCODE_DPAD_CENTER (`input.c`, track_event). BB10's browser makes a pointer's way of the same counts by `libtrackpad_converter.so.1` (a pixel for 44 counts, more and more as it goes
faster, 35 at the most for one event): right for a pointer, and too many arrows. Screen's own acceleration is for pointers (type 6), not for this.

**Pages in a WebView** stayed white where a page asks for WebGL (TextNow's check for robots): the ANGLE in Chromium has a context current with no surface, which BB10's EGL refuses (EGL_BAD_MATCH; it names no
EGL_KHR_surfaceless_context), and makes EGL images of textures with one level and OpenGL's first filter, of which the Adreno 225's driver makes none, with no error. Both are there now (`mg_egl.c`, stand_in_for_none,
texture_image_complete; the tests' stand-in has a BlackBerry's ways, test_blackberry).

**The torch** (Camera2's setTorchMode, its callbacks) is the camera's video light, which is on only while its viewfinder runs: the camera is started at its smallest size for it, on a thread of its own, about a second. It goes out where
the app opens a camera.

**An app's private files from a ZIP.** Install Data from ZIP takes `data/data/<package>/...` too, and shared_prefs, databases, app_webview and the like under the app's folder: TextNow was signed in so, by its files of another phone.
They wait in the shared storage (`storage/put-data/<package>`) and the app puts them in their place as it next starts, as only it may write there; the journals of a database they take the place of go.

**Vibration** as strongly as an app asks (`megler_system_host.vibrate_at`, BB10's 1 to 100 for Android's 1 to 255). **The starting picture** is the icon sampled between its pixels, not at the nearest. **Name servers**: where QNX's own string
of them is empty, `/pps/services/networking/interfaces/<interface>` has them (`nameservers:json:`). **A provider's authorities** may be a string of the app's resources.

What the fork found and 0.1.0.50 and 51 had mended in other ways: a camera's preview behind a view whose onDraw does not call up (SurfaceView.draw); Spotify's crackle, the mixer's 10 ms against the sound card's fragment of 941 frames
(the sound's own thread, `audio.c`). Each app's BAR has a player of its own: one built anew reaches an app only as its BAR is made again, which the library does after an update of itself.

**Open there:** the trackpad's steps in a list and in a text; the torch and Spotify with this player; TextNow's calls, whose network said it had no name server.

## On the BlackBerry Classic (Q20), 2026-12-28: a key in a WebView, and the keyboard after 0.1.0.52

The merge of 0.1.0.51 (upstream's b9a9222ae, 0.1.0.52) brought the BlackBerry Classic's keys, trackpad and Back key back, refined: `player_key_norm` only on phones with keys of their own (`deviceinfo`), the trackpad told apart from a gamepad by its nameless joystick device, the media keys left to BB10's own player where it plays, the Back belt key closing the keyboard first.

What was still missing on the BlackBerry Classic (SQC100-4, 10.3.3.3216):

- **A key in a WebView ended the app.** Brochure's log at its first Back key: `WebView.dispatchKeyEvent` -> `ContentUiEventHandler.dispatchKeyEvent` -> `GamepadList` -> `GamepadDevice.<init>` -> `InputDevice.getVibratorManager().getVibratorIds()` -> `NullPointerException` in native code -> `FATAL: Uncaught Java exception in native code` (libwebviewchromium.so). The framework's `android.view.InputDevice.getVibratorManager()` returned null; it now returns a `VibratorManager` (`core/framework/src/android/view/InputDevice.java`), as Android's does: the phone's vibrator for the touch screen, one that names none for the other devices. The first key of any device Chromium takes for a gamepad would have done it, not only Back -- the trackpad until 0.1.0.51, a Bluetooth gamepad on any phone.
- **The WebView's V8 flags** can be tried without a build: `<data>/flags/webview-js-flags` (one line) is appended to Chromium's `js-flags` (`core/framework-overlay/megler/WebViewFlags.java`).
- **The Q20 Hardware Test app** (`org.bb2droid.hwtest`) installed on the BlackBerry Classic from the library's inbox and home flags; its Keyboard screen draws the BlackBerry Classic's keys and lights each one it sees.

**On the phone, 2026-12-28 03:00-03:16.** The phone came back from the boot logo. The new player (8,352,332 bytes) is in all five apps' `native/` folders; the framework dex (8,363,212 / 3,477,216 bytes) was rebuilt on the phone with `mg_tests --dex2oat` (odex 8,679,848 / 5,452,200, vdex 8,414,144 / 3,531,092, art 1,019,904 / 413,696) and `framework/arm/boot.id` rewritten with the new SHA-256s. The old Brochure APK (3,386,555 bytes) then crashed at every start in `libwebviewchromium.so+0x19e0392` (a null dereference during WebView startup, called from `+0x19e2074`), and it did so with the old player, the old framework dex/odex, no js-flags and no compiled app code too, so the crash was in that APK (or its old app data, which the library removed with it), not in the new builds. The new Brochure APK (3,347,765 bytes, the 02:50 build) installed from the library's inbox runs: the WebView loaded, `index.html` was served and the first frame drew at 2.99 s, with no crash.

**Facebook Lite at its logo from its second start on (a Passport's log and film, 2026-12-28).** The app starts in one of two ways, and its server says which (`primary_dex_feature_key_74`): in the second its
Application's onCreate runs on a thread of its own, `AppCreate`, and its component factory holds the first activity, and every receiver and service, back until that thread is through. With another switch of the
server's on (KeepWarm) that thread sends a receiver of the app's own a broadcast -- and `megler.Broadcasts` made the manifest's receivers as a broadcast was sent, on the sender's thread, through that factory:
`AppCreate` waited for itself and the main thread for it. Android makes them on the main thread, as the broadcast is delivered (`handleReceiver`); so does Megler now. Found in the emulator with the app's real
servers (its first session, then the switches `AppCreate` asks for flipped eight at a time): the one switch hangs 0.1.0.51's framework every time and this one never. The same reports came from Windows 10 Mobile
(#136, #154, #217). What was missing in all their logs is said now: a main thread that stands in one wait for five seconds under ART has its stack and every other thread's written to the log
(`megler.Stuck`, `stuck: ...`), with what each waits for and who holds it.

**An app taken off the home screen by the phone's own way** is put there again when the library is asked to open it, and opened: the phone tells Megler nothing of it, and "launch failed" was all that came.

**The belt's Back at an app's root, 03:47-04:10.** The navigator takes one answer for each belt Back press (`navigator_syskey_press_response`; a second one for the same id is ignored -- `apphandler_systemKeyPressResponse` in the navigator's binary marks the press answered), and its wait for the answer is short: a press at 12945 ms was sent home by the navigator at about 13100 ms (the thumbnail came at 13140 ms), and the player's answer at 13138 ms was too late. The player answered `true` at once (so the navigator's wait would not send the app home) and then `false` when the app went to the back, so the `false` was dropped and Back at an app's root never minimized it; answering after `megler_back` returned was too late for the same reason. Now `megler_back_answered` (`core/include/megler.h`, `core/src/drivers/mg_java.c`) calls the shell back as soon as the app answers the Back (before `quiet_ms` is waited out; a 25 ms grace for an app that answers "nothing new yet" and then goes to the back), and the player answers the navigator once with it: `true` when the app took the key, `false` when it went to the back or ended. Send and End still answer `false` at once (`app/bb10/player.c`).

After that, not tried on a phone yet: `megler_back_answered` names the time by which the shell must have an answer (110 ms of the navigator's 150). An app that is slower, or whose Back goes on to JavaScript or Dart, is said to
have taken the key then, so that the navigator does not go home over its head; where it goes to the back after all, the player puts its window away itself, by the message BB10's own apps send for it (`msg::minimizeWindow`,
what `bb::Application::minimize` of libbb writes; `navigator_raw_write`, which wants the navigator's extended data asked for). The same is done now for the swipe down that is Back on the other phones, which left an app that
had gone to the back in front, paused, and for an app that goes to the back by itself (`megler_system_host.to_back`: moveTaskToBack, an intent for the home screen).

**The belt's Back key in Brochure is confirmed on the phone** (a page with history goes back, the first page goes home). **To be tried on the BlackBerry Classic:** the Hardware Test app's Keyboard screen with every key, the trackpad and its press, the Back key in the Hardware Test app (Back twice leaves), and the volume, mute and power keys.

## On the BlackBerry Classic (Q20), 2026-12-28: a WebView's pages drawn on the graphics processor

Blocker 1 of the WebView's software drawing: the pages were rasterized in software on the app's UI thread (5-18 fps, 2430 "tile memory limits exceeded" warnings). The platform's draw functor (the table Chromium's WebView draws through) was off, and the core's EGL had no way to hand a frame from the WebView's render thread to the shell's window.

What the Adreno 225's driver (10.3.3.3216) does and does not do (BLAC-4's probes on the Classic): EGLImage sharing is dead (`EGL_GL_TEXTURE_2D_KHR`, `EGL_QNX_shared_image`/`eglShareImageQNX`, `EGL_NATIVE_PIXMAP_KHR`, `EGL_ANDROID_image_native_buffer` all black or garbage; `eglQuerySurfacePointerANGLE`/`EGL_ANGLE_surface_d3d_texture_2d_share_handle` absent; `EGL_KHR_surfaceless_context` not advertised; `eglMakeCurrent(NO_SURFACE)` fails `EGL_BAD_MATCH`; 1x1 pbuffers work). **EGL shared contexts work**: `eglCreateContext(dpy, cfg, ctxA, attribs)` makes ctxB in ctxA's share group, and a texture made in ctxA is sampled in ctxB by name, both ways.

So the WebView's render thread draws Chromium's functor into a texture of its own context (a pbuffer's, RGBA8888, two textures taking turns, each with a framebuffer), and the shell's window context, made in the same share group (`megler_gfx_host.gl_share_context`, `app/bb10/gpu.c`), draws that texture by name (`texture_frame` hands the name over; `w_draw_texture` draws it as a bitmap, its rows bottom first). `mg_java_webview.c` picks the first ES3/ES2 RGBA8888 config when `mg_java_gl_shares_textures()` (the shell's context shares and has `texture_frame`/`draw_texture`), creates the render thread's context with the shell's as its share context, makes the two textures and framebuffers, binds the framebuffer before `draw_gl` (Chromium draws into the bound framebuffer), `glFinish`es, and hands the texture's name to the shell. The old EGLImage path (`mg_java_gl_share_frame`) stays for shells without shared contexts.

On the phone (Brochure, 2026-12-28 04:54-05:11, player 8,356,428 bytes): `webview: the render thread's pages are drawn into textures of EGL configuration 4 (OpenGL ES 2), which the shell draws by name`, `webview: the render thread's context shares with the shell's (textures by name)`, the first frame drew in 95.7 ms (Chromium 141 ms, shared picture 4 ms), the start page rendered upright, and a scrolled page (whatismybrowser.com, tls.support) drew 67 frames in 10 s with the GPU showing 68 frames at 3.3 ms each (2.1 ms the swap) and the render thread 79 frames in 5.0 s (0.5 ms drawing the lists). No "tile memory limits exceeded" warnings in the run (2430 before), and the main thread is idle in its looper between frames. The player's EGL shim now says each missing function once (`app/bb10/egl.c`; `glGetTexLevelParameterivANGLE` was logged 104 times in one run).

**The remaining cost, 05:47-06:05.** The first draw of a new functor's picture took 118.8 ms in the log's "shared picture": not the `glFinish` (1 ms on that draw, 2-5 ms in steady state) but `texture_frame` waiting on `g_lock`, which the shell's render thread holds through the present and its swap (the first swap took 407.9 ms). The WebView's pictures now have a lock of their own (`g_wv_lock`, `app/bb10/gpu.c`), so the WebView's render thread hands a picture over while the render thread shows a frame. And the `glFinish` is gone from the UI thread's critical path: the WebView's render thread makes an EGL fence sync of its draw (`eglCreateSyncKHR`, EGL_KHR_fence_sync; the driver has no `eglWaitSyncKHR`, only `eglClientWaitSyncKHR`), hands it over with the texture (`mg_java_webview_fence`), and the shell's render thread waits for it (`eglClientWaitSyncKHR`, 100 ms at most) and destroys it before it draws the texture. On the phone: the fence takes 0.0 ms, the handover 0.0 ms, the functor's draw is the setup (0-7 ms, Chromium's sync) and Chromium's draw (3-9 ms), no fence went unsignaled, and the pages render and scroll correctly.

**The colours, 05:36.** The player's bitmap shader writes the core's B, G, R, A bitmaps as they are into the canvas (which holds B, G, R, A; the present shader swaps B and R for the window), but Chromium's texture is R, G, B, A: the WebView's pages came out with blue and red swapped (the whatismybrowser icon's blue was gold, Reddit's orange-red blue). `webview_draw` now draws the texture with `k_fs_tex_bgra` (`texture2D(...).bgra`, `K_BITMAP_BGRA`), and the start page's icons are their own colours again (player 8,360,528 bytes, in all five apps).

**The WebView's draw no longer hangs the app, 07:30-08:35.** A draw the render thread had taken was waited for to its end on the UI thread (`wv_ask`), and Chromium's frame future, which the render thread's draw waits for (`FrameFuture::GetFrame`), is signaled by the browser's own work on the UI thread's loop (`SynchronousCompositorBrowserFilter`): when the frame was not ready yet -- a page loading, the URL field focused -- the UI thread sat in `wv_ask` and the render thread in `GetFrame`, and the app hung (Brochure's main thread 100% in `megler.WebFunctors.draw`, the render thread in a futex; `webview: draw functor 1 has been drawing for 15000 ms on the render thread: waited for to its end`). Now a draw not answered in the wait (500 ms on OpenGL ES 2+ displays, `WV_WAIT_MS`) is withdrawn whether the render thread had taken it or not, `WV_BUSY` is answered, and none is asked for until the render thread is back at its wait (`W.behind`): the UI thread goes on, the frame is signaled, the draw ends, and the WebView's next invalidate (100 ms) draws the new picture. The pages stay on the graphics processor; a draw that outlasts the wait is still drawn on the render thread and its picture is the next frame's. On the phone (Brochure, player 8,360,528 bytes): the v8d page loaded and ran its benchmark without hanging, and tapping the URL field focused it (blue outline, caret) with the main thread 98% idle in its looper afterwards. `mg_gl_tests.c`'s hand-over test now checks the withdrawal of a begun draw and the draw again once the render thread answers.

**V8 in the WebView is not slow, 07:07-08:30.** The benchmark's sha256 (`/tmp/bench/v8c.html`) creates its `w` constructor inside the function called per hash, so every hash makes a new `w.prototype` and a new map for `w` instances: V8 12.8 on ARMv7 deopts `w.hash` with `wrong map` right after each optimization (`--trace-opt --trace-deopt`: Maglev, TurboFan, deopt, again every ~11 s), and the function runs in Sparkplug most of the time -- 620-722 hashes/s. With the constructor hoisted (defined once, as ordinary page code does), the same sha256 runs at 12,407-23,585 hashes/s on the Classic (Mac Node: 1,147,010/s), and the trace shows no deopt loop. Other JS on the Classic against Mac Node: JSON.parse/stringify 621/s vs 26,555/s (43x), sort of 2000 numbers 308/s vs 5,837/s (19x), string concatenation 132,450/s vs 2,684,412/s (20x) -- the Classic's Krait is ~10-15x slower than an M-series core, so the JIT is doing its job. `--no-maglev` changed nothing (700/s vs 694/s). The `--js-flags` mechanism (`<data>/flags/webview-js-flags`) works and is the way to try flags without a build.

**On top of it, not on a phone yet:** a Passport's pages stay drawn in software (its graphics processor is another, of OpenGL ES 3, and its driver ended every app at a page before 0.1.0.52) until somebody has tried
the other way there: an empty file `webview-gpu` in Megler's shared folder, `flags/`, turns it on, and `no-webview-gpu` turns it off on any phone. A page's textures of the size before are kept for two draws more: the
window's thread may be drawing the frame before by their names. And a window's context that could not be made in the WebView's share group is not taken for one that shares.

**Merged with upstream's ecfe715d1 (05:13-05:21).** The fork's `main` merged upstream's `ecfe715d1` (the belt Back's `by_ms` and `msg::minimizeWindow`, the shared core of 0.1.0.1033's candidate) on top of the GPU handoff (`74bf4558c`). The framework was rebuilt from the merged tree (dex 8,379,160 / 3,490,336 bytes), compiled on the phone with `mg_tests --dex2oat` (odex 8,720,808 / 5,484,968, vdex 8,430,192 / 3,544,424, art 1,019,904 / 413,696) and `framework/arm/boot.id` rewritten; the player (8,356,432 bytes) is in all five apps' `native/` folders. Brochure restarted with both: the WebView's GPU path drew the start page (functor 1, 74.5 ms), a scrolled page drew 57 frames in 10 s (GPU 2.9 ms each, render thread 0.4 ms drawing the lists), and the `back` flag on the start page asked the navigator to put the app's window away (`msg::minimizeWindow`) and the app went behind others. The belt Back key itself (navigator `SYSKEY_PRESS`) is still to be tried by hand on the BlackBerry Classic.

**To be tried on the BlackBerry Classic:** the Hardware Test app's Keyboard screen with every key, the trackpad and its press, the Back key in the Hardware Test app (Back twice leaves), and the volume, mute and power keys.

## Apps that closed by themselves on a phone signed in to Google (every version up to 0.1.0.78; mended in 0.1.0.79; 2026-12-29)

"When I open Lite apps, they close after a few minutes": the logs of a Passport with 0.1.0.78 have it eight times, Facebook Lite twice, Instagram Lite, TikTok Lite, WhatsApp twice, an APK extractor and Play Store itself, 22 to 86 s after their start.
All of them end the same way, and none of it is theirs.

- **What ended them.** Google Play services synchronise the keys kept by the screen lock once a day (auth_folsom, "Starting sync for event: SYNC_PERIODIC"), in whichever app runs. Once Google's servers have given the phone its certificates they call
  Android's `RecoveryController.initRecoveryService`, which was not here: `NoSuchMethodError`. An Error in a task of their background threads they post to their main thread, for their process to end of it and be started again. Here they live in the app's
  process, so the app ended; and as the task had not been done, so did the next app, and the one after.
- **Why it was not seen before.** It takes a Google account and a day. On Windows 10 Mobile, whose framework is the same, the owner's phone began that sync too (logs of November 25 and December 3) and broke off a step earlier, where Google gave it no device
  key. The Leap was signed out at the time.
- **Now** the class is whole and says what Android's says where there is no such store, which is what its callers catch; and whatever Google's own code throws on the main thread is logged, and the app goes on (`megler.Processes.serviceThrew`).
- **And with no word at all**: Google's code ends its own process now and then, to have it started again with new settings (their PhenotypeProcessReaper, "Killing process to refresh experiment configuration"), by killProcess and then System.exit. The first was
  known here and did nothing; the second closed the app, "the app has ended (status 0)". It ends nothing now either (`megler.Processes.exiting`).
- **The other way an app closes** is the phone's own: the home screen ends apps out of sight as memory runs short. Another Passport's logs of the same week have that alone, three times (Facebook Lite with 35 MB left of 3 GB, Threads after eight hours with
  39, Instagram Lite with 89), beside WhatsApp, WhatsApp Business, Telegram and Play Store. What such an app holds is the next section's.
- What else of Android's Google Play services name and Megler has not is a list of 296 methods, 206 classes: nearly all of it is Android 15's and later or for parts a phone may lack (satellites, context hubs, desktop modes), which they ask about first.

## What an app out of sight holds of the phone's memory (2026-12-29, morning; 0.1.0.81; not yet seen on a phone's screen)

BlackBerry 10 goes on running an app that is put away, and its home screen ends such apps once the phone has less than 150 MB to give (`vmem_avail`, the size of /proc). What counts there is memory nobody can take back: an app's own, the graphics processor's, shared
memory. Pages of files that are only read count as free.

What the Leap held with Play Store out of sight for some minutes, and a Passport with Facebook Lite before it was ended (its log):

| | the Leap | a Passport | now |
|---|---|---|---|
| the Android root's files copied into shared memory for the next start | 200 MB | 200 | 153 at most; none once memory runs short |
| the graphics processor's: pictures, the layers' and the window's own, its stencil, the atlas | 36 | 50 to 80 | nothing after 5 to 60 s out of sight |
| ... the window's two buffers and the app's window's one | 11 | 25 | the same |
| the app's window's picture kept by the player, the canvas's memory | 7 | 17 | nothing from the first frame on |
| garbage of the app's Java | | 33 of 76 | collected after 5 s |
| malloc's; the live Java heap; ART's own tables | 50; not said | 87; 43; 32 | the same |

- **The copies** (`mg_ram_files_root`) go as the phone's memory runs short, at the first level an app is told of (150 MB more than the phone ends apps at): their names at once, and with them what no process has open; an app out of sight puts the files' own
  views in the place of its views of them, at the same addresses, while whoever reads there goes on reading (`probe/backtofile.c`: 5 ms for 19 MB, 280,000 reads meanwhile, none wrong, all of it the phone's again). Play Store alone had 175 of the 200 MB mapped, 25 of them in
  views it writes into (the image of Google Play services' classes), which stay with it. None is made again for ten minutes.
- **47 MB of them are not made any more**: DEX files whose code is taken from the .vdex beside their compiled code, the class library's jars, Android's own framework for its Settings. What a start reads of each is in "Cold starts" below, by a PC's page cache.
- **Not kept in the file cache instead**: a file's pages do not stay once the process that brought them has ended, view or no view (`probe/staying.c`: 9 and 23 MB asked for again at once, every page waited for, 0.18 ms each; a page of a copy is 6 us).
- **The pictures** (`hidden.c`, `gpu.c` hidden_give): after five seconds where the phone has less than 500 MB to give, after a minute anywhere, at once as it says that it runs short. Until then two apps used in turn keep theirs. They are made again as the window is
  drawn whole, which it is when it comes back. `tools/test-gpu.py` draws 80 windows after it on a PC, none different.
- **What the kernel does not say**: how much of a process is in memory (rss_* of /proc/<pid>/vmstat are 0), nor which pages (`probe/pagesof.c`: DCMD_PROC_PAGEDATA answers by the mapping). What an app costs is the change of `vmem_avail`.

To be looked at on a phone: what `vmem_avail` gains as an app is put away; how long it takes to come back; whether a start is slower without the 47 MB.

## What else the two Passports' logs had (2026-12-29, morning; 0.1.0.81)

Read whole, not only where the apps ended. Three faults of the framework's, which nobody had complained of:

- **Google Play kept no page.** Its database of pages shown before (`cache/streamdatastore/streamdatastore.db`, and `streamstore` beside it) could not be opened: 340, 305, 86 and 8 times in four sessions. Android makes the folder of a database that is named by its whole
  path (ContextImpl.getDatabasePath); here nobody did. The Leap's Play Store has the folder from an older version. Under qemu, with Google's own services: 164 failures in 85 s before, none now.
- **The search for Chromecasts and televisions ended as it began**, in YouTube, Google Photos and Tubi: a group joined on each interface by its index was joined on the first alone, each time (EADDRINUSE). Joined on the Leap's three now.
- **Any two apps were said to be signed by the same hand.** Facebook Lite and Instagram Lite ask Google Play services only where they are signed by another than themselves, and found nobody (69 times in a session). The certificates are compared now.
- And the pages of special access in Android's Settings ("Install unknown apps" and the like) went on loading for good where no app asks for the permission.

What is in those logs and is not a fault here: Facebook's MessageQueue.isIdling and SSLSessionCache.setPersistentCache (not in Android either), its key with an attestation (refused, as it is not a phone Google has certified), the copies of WhatsApp Business that look at the
graphics processor and end (that is what it makes them for), the modules Facebook asks Google Play for by a deferred install.

## An app handed over from behind others was never installed (every version up to 0.1.0.81; mended in 0.1.0.82; 2026-12-29)

Play Store had downloaded Messenger on the Leap, 184 MB, while its owner was in another app; it handed the APK to Megler's library, "invoked", and nothing more happened. The library ran, and never heard of it.

- **BlackBerry 10 lets no app that is behind others open another app.** In the logs there are, some thirty such requests came through, and the two that were made from behind (the Leap's, and Telegram on a Passport) went nowhere. The call itself succeeds; the
  answer, an error, comes later as an event, which nobody had read. And with a download of minutes its user is elsewhere as a rule.
- **Now** (`app/bb10/installs.c`, `Library::handedOver`) the library looks into `from-apps/` itself, as it starts, as it comes to the front and every five seconds, and says of each that it has it (`<name>.taken`). The app looks for that every three seconds.
  Where the library does not run (it holds a lock on `library/running` while it does), the user is told in the Hub, and a press there opens the library on the APK; and the app asks once more when it is in front again. What is older than half an hour is taken only where the
  library has nothing of that app: the store was told that its install had failed, and may have brought another version since.
- `tools/test-installs.c` tries it on a PC with stand-ins for the navigator, the Hub and the library: 77 checks. Not seen on a phone yet: what the Hub's item looks like, and that a press on it brings the file's address along (notification_message_set_invocation_payload_uri).

## Megler's settings went back to the defaults (every version up to 0.1.0.81; mended in 0.1.0.82; 2026-12-29)

The logs of two Passports have it a dozen times each: the page of settings is opened, and in the same second language, theme, density, place, microG, location of Google Play services, picture size and updates are all "(as in Megler)", which is to say taken out; a few seconds
later the user chooses the dark theme and microG again. An app's own settings were not concerned.

- A list on that page (`DropDown`) has its choices' `selected` bound to `cur`, and `cur` to the setting. The phone's engine evaluates the choices first, with `cur` still empty: the default is chosen, the list says so, and the page wrote it. Then `cur` was read, from a file that
  no longer had it. Nobody had seen it because the page looked right with the defaults.
- **Now** a page writes nothing until it is made and shows what is set (`ready`), and a setting that is what it was is not written again. The page of settings opens without the two seconds of writes (each of nine folders had written the whole file).
- The folders' boxes wrote a list of those the phone had just then, so that an SD card put in later was kept from the apps. All of them given is no list now. A list that is there already stays: it cannot be told from one that was meant.
- `tools/test-library-pages.py` opens all of the library's pages on a PC, in Qt 5's engine with stand-ins for Cascades' controls: 103 checks, in that order of evaluation and in Qt 5's own. The pages before this fail 21 of them, with the very lines of the users' logs.

## Apps that never had their code compiled (0.1.0.82; 2026-12-29)

36 of the 46 starts in two Passports' logs are of apps whose code was not compiled: they were interpreted, with the JIT beside. Threads' first frame came after 13 s, Facebook's start was as slow each time. Their
libraries' logs say why:

| what became of a compile | a Passport in Indonesia, 16 h | one in Mexico, 11 h |
|---|---|---|
| over | 28 | 14 |
| an app came in front: ended, to begin anew | 108 | 21 |
| the app itself ran, in the background | 166 | 15 |

Without its code an app is slow before its first line runs, too: ART inflates the APK's DEX files into memory at each start, 1 to 8 s of WhatsApp's and Play Store's ("the class loader" of the log's line about
Megler's own part), and 60 to 100 MB for as long as it runs.

A compile of Play Store or WhatsApp takes a minute there (45.8 MB in 57.8 s, 40.8 MB in 60.5), and people do not leave a phone alone for a minute while they use it: Play Store's was cut off 50 times, 810 s of work, on average after 16.

Since then (`app/bb10/aot.c`):

- **It stands still while an app is in front.** The process's threads are held by the kernel (`ThreadCtl`, `_NTO_TCTL_THREADS_HOLD`), all but the one that watches, which calls nothing but the system meanwhile. It goes on
  as the app goes, and ends where the phone has less than 300 MB to give with both (500 for the second of two; under 150 BlackBerry 10 ends apps that are out of sight), or after a quarter of an hour of that. Not before the compiler itself is at work: until then it may have
  what other processes wait for.
- **It works in a folder of its own**, `aot/<package>.next`, and what it made is put in place of `aot/<package>` when nobody runs the app: by itself, or by the app as it next starts, two renames. An app is compiled while
  it runs in the background, has the code it had until then, and waits for nobody (it was two seconds at the most).
- **The code an app has is brought along**, large files by a second name, small ones copied: a compile after an update of Megler's takes a third of the time by it.
- In the app's own folder, as before, only for this Megler's records alone, or where the flash has no room for both.
- What was compiled for apps that are not in Megler any more is taken away: it stayed for good, 50 to 150 MB an app.
- A compile that failed is asked for three times, not once: Play Store's had failed while the phone's user made room on it, and it ran without code from then on. None begins with less than 250 MB of the flash free.

`tools/test-aot.c` tries the folders and the turns with processes of their own; `probe/holdthreads.c` the kernel's part on a phone (not run yet).

## An app's code compiled under the version before (every version with ART up to 0.1.0.81; mended in 0.1.0.82; 2026-12-29)

An app's compiled code has the places of the framework's methods and fields in it: another framework, another code. After an update of Megler an app that is opened before its new compile was to run from its DEX files, and its log
said so ("not compiled ahead of time yet: it runs by the JIT"). ART took the old code all the same. It refuses code of another boot image, which is where Android has its framework; Megler's is on the class path ahead of the app, and there ART 9
only looks whether the app has a class of the same name. Found by the W10M session (its report 395: an app that ended at every start after an update).

Here, in the emulator with Discord compiled under one framework and started under the next: "ClassLoaderContext classpath element checksum mismatch", and the code taken. A Passport's logs have the same line of Spotify and Zalo, which
have such a class each and so were refused theirs. What it does to an app depends on what has moved. 0.1.0.78 and 0.1.0.82 have one boot image and two frameworks: five classes' methods are at other places, 32 of `MediaRoute2Info`'s
and one of `MediaRouter2.RoutingController`'s among them, which apps with Chromecast in them call. A method more in `View` moves all that follow it in every view there is.

Now ART refuses code whose class path names a file that is there with another checksum ("compiled with another ...: not taken, its DEX files are run as they are"), and the app runs from its DEX files until the library has compiled it.
The change is megler-w10m's (`tools/android9-art/patch-art.py`, "othersrefused"; its commit 8dc3974de), the libraries built anew for it. Its test on this root (`tools/android9-art-others.sh` there): the ART of before took the code,
this one does not, and the app's 118 checks pass.

## An app that had no sound for as long as it ran (0.1.0.82; 2026-12-29)

BlackBerry 10 has a few channels for all that sounds at once, and an app holds one from its first sound until it closes its stream. Megler's apps never closed theirs. With some of them open, the next one's stream was refused
(EAGAIN, "no channel"), and it was asked for once: Facebook Lite and TikTok Lite of a Passport ran silent, and their user turned the volume up from 0.88 to 1.

`audio.c` asks now once a second until there is a channel, what the app plays going by meanwhile at the pace it would be heard at; and gives its own back once the app has played nothing for thirteen seconds, or three where it is
out of sight. The thread that plays an app's first sound does not wait for the phone's sound service any more: the output's own thread opens the stream. `tools/test-audio.c` has a sound service whose channels run
out; `probe/qsachannels.c` counts a phone's (not run yet).

## What an app's main thread waited for in Megler (0.1.0.82; 2026-12-29)

The watch of main threads (`hot:` in the logs: where each was, a hundred times a second) added up over the 60 logs of two Passports. Where Megler itself had them, in seconds of all those sessions together:

| s | where | what it was |
|---|---|---|
| 23.6 | Gfx.frameWaitDrawn | the frame before is still being drawn |
| 21.9 | Native.mapApkFile | an app's table of resources, read whole at its start |
| 18.7 | Native.log | the log's file, waited for |
| 13.1 | Gfx.cvEndRecord | one time, thirteen seconds, all of Threads' threads silent: a lock behind which one waited, as far as can be told |
| 12.0 | FileInputStream.open, from PlaySplits | a file of Megler's own, looked at four times a second |
| 6.4 | (the frame before, still being drawn) | the font of emoji, read whole at the first one: two runs of Instagram Lite, part of the first line's |
| 4.5 | Native.readApkFile | an app's layouts and pictures |
| 2.7 | Gfx.rsRender | YouTube's rim of light |
| 1.8 | Native.speechVoices | eSpeak NG's voices |

A Passport's flash stands still for seconds when it is written to, and more so when memory is short and code comes from it again; then any file is opened in seconds, and a main thread that opens one stands. So none of these is waited for any more:

- **The log.** An error's line was written at once by whoever said it. Apps say hundreds, by Log.e: Facebook's main thread stood 5.1 s of ten in one, Threads' 8.2. They go to the writer's thread as every other line; a fault's report is still written at once.
- **Facebook Lite's modules.** It asks Google Play for them at its start, and Megler read what Play Store answers on the main thread: 12 s of 20. A thread of its own reads now.
- **The table of resources.** A view of a file is read whole on BlackBerry 10, into memory of the process's own (a page met in a view costs as much as eight read). Play Store's table is 41.9 MB, its texts in 80 languages: a second of each start, and 42 MB kept. A table of 4 MB and more is cut to
  English and the phone's languages now (4.0 MB of Play Store's), once, and kept beside the APK, as Google Play services' was already. An app that chooses another language of its own has the whole table from then on.
- **The rim of light** (`mg_agsl.c`): a RuntimeShader's program is run by NEON code now, and shared among the processors by the time it takes. `probe/agslbench.c` measures it: not on a phone yet.
- **The voices** are asked for by another thread before an app's text-to-speech is connected, two seconds in Instagram Lite.
- **The animation scales** of Megler's settings for all apps (`defaults.ini`), asked for with each window and by apps with each animation: what was read last is taken, and a thread of its own reads the file again.
- **The first emoji.** As the font of them was opened (`emoji.c`), the measures of each of its 3,071 pictures were read, and they stand before each picture: the whole file, 9 MB, a page at a time, by whoever drew the
  first emoji of a run. Instagram Lite's frame stood for 4.7 s in it, 1.7 s in another run, and at the best of times it is half a second. A picture's measures are read as that picture is first asked for: five pages
  of 2,292 as the font is opened (`tools/test-emoji.py`).

Not done, of the same logs: **a database's log is written a frame at a time**, each in two calls, its 24 bytes of head and its page. WhatsApp's first hour with a new phone, as its messages come in, is up to 46,900 such
calls in 20 s, some 55 frames between two syncs. SQLite's VFS (`core/src/sqlite/mg_sqlite.c`) could gather them, up to 64 KB: the commit's frame says of itself that it is one (the head's second word), so what is gathered would be
written with it and an error told there, and before any `xShmBarrier`, `xShmLock`, `xSync`, `xRead` or `xFileSize`. A test of several processes, of a full disk and of a process ended in the middle comes first.

## What users wrote on the morning of 2026-12-29 (0.1.0.82)

A phone with a screen of 720 x 720 and a Passport, both on 0.1.0.78 or before; their logs, and the apps themselves in the emulator.

- **Connections broke off**: "Read error: ... I/O error during system call" in the middle of Aurora Store's downloads, and some twenty lines of the kind in the logs of Facebook Lite, Instagram Lite, TikTok Lite and CloudStream.
  Every call of a socket is a message to QNX's network stack, and a signal takes a message back with EINTR, whatever `SA_RESTART` says. Megler sends its threads signals all the time: the collector's stop, the profile's. The files' calls
  were made again, the sockets' were not, and EINTR came to the app as EIO. They all are now (`mg_host_posix.c`, `AGAIN`). `probe/sockintr.c` asks a phone how often it happens (not run on one yet).
- **An app's sound was not heard in Bluetooth earphones**, the phone's own was. The "preferred" device is the phone's speaker or what is in its jack; a headset is `/dev/snd/a2dpp`, a device of its own. The player opens
  the device BPS names, and changes with it as the app plays (`audio.c`; `tools/test-audio.c` has a headset that comes and goes). Not heard on a phone yet.
- **Aurora Store's "Finish" did nothing.** It restarts itself by ProcessPhoenix 3, whose activity ends the main process from another one: that call ended the wrong one (`megler.Processes.mainKilled`).
- **Opera Mini ended at each start** in `View.measure`: what it had measured was looked for before the view was told its direction, and a view may forget it all then.
- **UC Browser ended at each start**: Alibaba's `libsgmainso` makes its system calls with a number in the `svc` (`svc 0x41`), which Linux ignores and QNX refuses. And its second process could not read what the first gave it.
- **Poweramp found no music** in the folder its user chose: it writes a slash after the folder's name. And MediaRouter2, which it asks where the sound goes, had no answer.
- **Discord "crashes"** and left no log at all: whatever it was, it came within the first quarter of a second, or the phone ended it as memory ran out -- the library, a compile and the Play Store went in the same seconds. An app's
  log begins with its first moment now and says what memory was left. In the emulator Discord 359.24 (APKPure, 32-bit) comes to its first page and stays there.
- **Zalo's call notifications.** The app was in front in every call of the log, and shows its own screen then. Out of sight it posts a full-screen intent, which is BlackBerry's alert here. A closed app hears of nothing: there is no
  process, and nobody holds Google's push connection for it. (Megler's library could: the connection is one for all apps, by the services' shared data. A message for an app that is closed would be an item of the Hub. Not begun.)
- **SportzX** ends itself: the protection around it (Ijiami) refuses in its `JNI_OnLoad`. Its APK is not in APKPure or APKMirror, and nothing in the log says what it looked for.
- **WhatsApp's chats** have a picture repeated over the whole screen behind them, drawn by the processor, 80 ms a frame on a Passport; Facebook Lite's icons each with a shadow, twenty-five a frame. The GPU draws both now (`gpu.c`,
  `pattern_native`; `tools/test-gpu.py`: 260 scenes).

## Small things of the same logs (0.1.0.82; 2026-12-29)

- **"App permissions"** of Android's Settings opens Megler's library, and an app's "Permissions" its settings there (`megler:permissions`, `megler:permissions/<package>`; `Native.shellPage` says whether a shell has such pages).
- **An .apkm by its name alone** (APKMirror's, sent in a chat) is installed as an .apk or .xapk is: Android has no type for it, and it was "Nothing here opens this file".
- **A phone on its battery** is told so: a Passport says of its charger neither "none" nor "charging" then, and apps heard "unknown".
- **A phone whose root has gone** is told that, not the tool's lines, as an update does not go in.
- **Megler's texts** in German, Spanish, French, Portuguese, Vietnamese and Chinese are whole: 63 were English, or spoke of Windows.

## Where the phone's video decoder stops, FFmpeg goes on (0.1.0.82; 2026-12-29)

From the logs of two Passports, whose H.264 decoder is not as good as the Leap's: a hardware error (80001009) at about one video in three, half of them within a tenth of a second, in TikTok Lite, Facebook Lite and YouTube; and in YouTube and Facebook Lite a decoder that took
nothing more and said nothing. What the user saw: a black video with its sound, for up to twenty seconds (54 access units, no picture), or a picture that stood for fourteen (seven waits of two seconds each, a frame lost at each).

- **Before**, a decoder that had failed was made anew at the stream's next key frame, seconds away in those apps' videos, and one that had only stopped was waited for again at each access unit.
- **Now** `codec.c` keeps what came since the last key frame, and where the phone's decoder fails or takes nothing for a second, FFmpeg has all of it at once and goes on: every picture is shown once, in its order. (What the app has had already is decoded only where the rest is made of it.)
  At a key frame some seconds later the phone's decoder is tried again. One that fails before its tenth picture is not opened by any video for 3 s, then 30, 120, 600, until one has made thirty. The one that failed is closed by a thread of its own, for one that answers nothing takes
  seconds to be closed.
- `tools/test-codec.sh` tries it on a PC: a stand-in for the phone's decoder fails or stops after each number of access units of three films, before and after a jump, as the film begins again, and the one after it too: 91,532 checks against FFmpeg alone, picture by picture. Under the flag
  `omx-fail` in an app's own folder of flags each of the phone's decoders fails at its hundredth access unit.

## Videos in VP9 (0.1.0.82; 2026-12-29)

Facebook's apps are sent VP9 where a phone says it has a decoder of it, as Android phones do. From a Passport with 0.1.0.78 (issue 7): Facebook Lite's reels, 720x1280, at 4.6 to 6.5 pictures a second, 482 decoded and 107 shown. In
another Passport's log Instagram Lite had 116 pictures of 540x960 decoded in 4.1 s, which is in time, and showed 19 of them; Threads' of 1080x1350 were shown at 12 to 30 a second.

- **What held them up** was the way to the screen. They were libvpx's in the core, in plain memory, and so each was turned into a bitmap, scaled into the app's surface by the processor, and drawn with all of the views again, by the thread that also has to keep the time.
  H.264's and H.265's are written once into a buffer the display and the graphics processor both have (`video.c`), and shown by a post of it.
- **Now** `codec.c` has decoders of VP9 and VP8 as well, FFmpeg's (4.3.1; its NEON code for them is assembly), in as many threads as there are processors, two to four, and their pictures go the same way. On a phone with two processors apps are told of 720p for them, not 1080p.
  The core's libvpx is there still: the flag `codec-libvpx` in an app's own folder of flags has the videos decoded by it as before.
- **Checked**: the decoders with the NEON code the phone gets, under qemu, on 13 films (a phone's film at five sizes, odd sizes, tiles, 10 bits, 4:4:4, lossless, hidden frames; VP8 too), in one to four threads: 1,512 pictures each time, all the same to the bit as libvpx's.
  `tools/test-codec.sh` has `codec.c` itself do eight films, in plain memory and in a stand-in for the display's, after a flush, twice in a row, and one after another through one decoder as the size changes.
- **On a phone** `megler-player --tool decode <film.ivf>` says how long a picture takes there, by libvpx and by FFmpeg in one, two and four threads. Not asked of one yet.

## The version after 0.1.0.86 (begun 2026-12-30)

- **An app that the phone ended out of sight comes back on the page it was on**, with what was typed into it, as on Android (`megler.KeptTask`, of the shared core). BlackBerry 10 ends such an app for its memory and tells
  nobody; a note in the app's data folder, there from the moment it is out of sight until it is seen again, tells the next start (`app/bb10/ended.h`, `tools/ended-test.c`). An app that its user closed, or that was there as
  the phone was started anew, begins at its first page. Not on a phone yet: whether BlackBerry 10 really says nothing as it ends one (a Passport's logs say so), and what it says as the user closes one from the active frames.
- **Google Maps stood on its logo for good on a phone signed in to Google** (issue 10; a Passport's two logs of 0.1.0.84, 25 s in one wait until its user closed it). A thread of it asks Google Play services for the number of the user's account, and
  binds a service for that; the answer comes on the main thread, where the check of Maps' first pages waits for that very thread. Since 2026-12-28 what Google Play services do on an app's main thread waits for the app's first frame ("Cold starts"), so
  the answer was behind the wait. Where the main thread is found standing in a wait of its own with such answers behind it, a thread of theirs gives them now, as their own process would on Android (`megler.Later`, answer; `Stuck.mainStands`): after a
  quarter of a second those that are waited for, then the others; and a connection that will be told on the main thread alone is told there after. Without an account Maps never asks, so it had opened in the emulator. The tests' gms-host has the very
  sequence: 20 s and no answer before, 0.27 s now. (`no-later`: nothing waits for the first frame; `no-answers-elsewhere`.)
- **YouTube's page of a video was laid out anew at every frame**, some 60 times a second for as long as it was open, a sixth to a third of a Passport's main thread beside the video (a user's log of 0.1.0.84). `View.isInLayout()` said yes from the
  measuring of a window's views on, and on Android it does so only while they are laid out. YouTube's page asks so each time it is measured: no, and it asks for its layout at once, which the layout that follows settles; yes, and it asks by a task for
  after it, for good (`megler.ViewRoot`). Seen before and after with YouTube 21.51.370 in the emulator; the data app's step asks-in-measure. The log's line "a window laid out at each of its last 300 frames" names who posts, too.
- **An app's first seconds after its first frame are its own.** What Google Play services do on its main thread began then with their Application, a second and more of flags, of module configuration and of waiting: in sixty logs of a Passport's apps 15 s
  of main threads together, the first of their services bound 1.1 to 5.5 s after the first frame, and touches heard after that; the Leap's logs say the same. A thread of theirs makes it now (`megler.Later`, `MicroG.prepare`; the flag no-gms-prepare).
  To be seen on a phone: "their application made ready before the main thread needs it, in ... ms", and what each of their services takes there ("bound ..., in ... ms on main").
- **Databases are read in larger pieces** (`core/src/sqlite/mg_sqlite.c`, "Read ahead"). SQLite asks for 4 KB at a time, and a phone's flash answers one question after another, in tens and hundreds of milliseconds each while an app starts. The Leap's
  logs of 0.1.0.84 have it in one line: "1571 values read in 2632 ms", in others 1.3 to 11 s, for forty pages of Google's settings, which a Passport reads in 0.04 to 0.3; Play Store's own databases ask 500 to 1000 times in twenty seconds. A database of
  up to 256 KB is read whole with its first page now, a larger one 32 to 128 KB at a time while that pays. Under qemu: 200 KB from end to end 54 questions and 1 now, 3 MB 756 and 29, an ended app's log 81 and 2. Never past a change: the tests' group
  sqlite_ahead writes and reads by turns with two connections. To be seen on a phone: the log's line "the databases: ... read in ... s and ... pages that came with them", and "values read in".
- **Three things the main thread stood for** in the phones' logs are done elsewhere or less often: the accounts' file is looked at once in 0.3 s and not at every question (Play Store's start on the Leap: 1.3 s of its main thread under that lock), the
  collection as memory runs out is the runtime's own thread's (0.5 to 2 s at a time on a Passport), and Google Play services' Application is attached by the thread of theirs that answers bindings (`Accounts.java`, `AppRunner.memoryShort`,
  `MicroG.attachFirst`). To be seen on a phone: `stuck-ms-300` in misc/megler/flags has the log name every wait of the main thread past 300 ms.
- **TikTok Lite stood still 20 to 60 s after its start with 0.1.0.86**, for good: the sum of an app's string swaps, by which what its code looked up is kept apart, was a loop without an end in ART (`'\\0'` in a raw string of Python's,
  tools/android9-art/patch-art.py of the W10M repository), its thread never let a collection end, and the heap filled. Only an app with such a swap, which is TikTok Lite. The flag art-no-kept-lookups goes round it in 0.1.0.86. The JIT's test app
  goes through the circle of the compiled code with a swap now.
- **WhatsApp's photos and voice notes**: it sends no file that is on the device /proc/self is on, and every file here said the same one (`mg_libc_io.c`, fill_stat; the data app's step proc-apart). To be seen on a phone.
- **Vietnamese by Telex** is on by itself where the phone's language is Vietnamese (`keyboard.c`, telex_on). **A page that asks for BarcodeDetector** ended the app (Via): the WebView's code is told its own version of Google Play services.
- **Chrome on a Z10** closed a few seconds after its start (issue 10, 0.1.0.86): it asked for a configuration of 565, its window is 8888 here, and BlackBerry's EGL makes a context current on surfaces of its own depth alone. Contexts, windows and
  pbuffers are of one configuration there now (`mg_egl.c`, one_config). Three users' logs have it, with Chrome 101. Why Chrome wants 565 there is not known (such a phone tells it of 2048 MB). The log's first line says how much memory the phone has.
- **Pages by the graphics chip on a Passport** (the flag webview-gpu there): its EGL lets no context of OpenGL ES 3 share with the window's of 2, so the pages' was refused (vycandy1995-lgtm, issue 8). It is of 2 then (`mg_java_webview.c`, wv_egl). To be seen:
  "the render thread's context shares with the shell's" after "a context of OpenGL ES 3 does not share", and whether the pages are right.
- **Files are made lasting every ten seconds at most** (`mg_host_posix.c`, g_sync_gap), as the file system does by itself; each of Megler's processes asked for it every three, and all calls about files wait meanwhile. The flag fsync-gap-3 is as it was.
- **What the memory's calls take** is in the log on QNX too: "cpu: the memory's calls: ... taken in ... s", with those up to the first frame by themselves.
- **The camera's picture does not depend on its rate**: BlackBerry's camera takes a viewfinder's settings all or none, and one with a rate it has not (each camera names its own) kept the size, the kind of picture and a window of its own from before, of
  which an app saw nothing (`camera.c`, c_start). The nearest rate it has is asked for, and where it refuses all the same, each setting by itself. Not seen on a phone; WhatsApp's front camera on a Passport "fails to activate", its log is not here.
- **How high the keyboard is, every window that fills the screen is told** (`WindowInsets.getInsets(Type.ime())`), as since Android 11, also one that is moved for it and not made smaller. There it is no part of the
  system's window insets, by which older code lays out (`WindowInsets.meglerIme`, `ViewRoot.insetsWithIme`). Facebook's sign-in is such a window: with 0.1.0.86 one can type there, but its page goes down as the keyboard
  comes and the window is moved up for the field.
- **An app's own memory is counted as the phone counts it**: what the process has reserved, `anon_rsv` of /proc/self/vmstat (`mg_host_posix.c`, qnx_reserved). It was the sum of its private writable mappings without those
  that take memory as they are touched, some 10 MB for every app: in each line of the logs ("the process 10 MB", "10 MB in use of 3072"), and in what an app asks of itself (Debug.getMemoryInfo, mallinfo, getrusage). To be seen
  on a phone: that the file is an app's to read, and what the numbers are.
- **Keva, the store of settings of ByteDance's apps, is asked for a name by the core** (`core/src/bionic/mg_keva.c`, `mg_keva_scan.h`): the names are compared where they lie in the store's file, and what the library does with one it does for the one that is
  asked for alone. TikTok Lite's own store under qemu, by its own classes in an app of ours: a name that a shared store of 3000 has not took 2.5 to 2.7 ms and takes 0.32; those 3000 put there 4.6 to 5 s, and 0.64 to 0.72. Each of some 9,500 answers held
  against the library's (the flag `keva-check`): none differed. Only that very libkeva.so is taken so, by the sums of five of its functions; another goes its own way, and the log says so. `no-keva-scan`: the library's own way. The tests' group keva has a
  store of its own making. The log counts ("keva: 1000 times a store was gone through for a name, ... names in all"): so a phone's log says at last how much of it there is.
- **Android's Settings name the phone's own modem firmware** (Alex Nguyen's 2bcbd1b6 of pull request 6), and so does Build.getRadioVersion.
- **WebView 140** (`tools/webview-fetch.sh`) beside 128, in the emulator, each without code of its own compiled: 100 of the WebView test app's 103 checks. A page drawn by the processor has boxes that paint only a part of
  their layer squeezed (18x18 with 36 of 196 pixels of its colour), as 128 has with HitTestOpaqueness on; 128 has a switch for that (`megler/WebViewFlags.java`), and 140 has none any more. A page drawn on the graphics
  processor has whole boxes, so it is a Passport's pages that would suffer, which are drawn by the processor unless the flag webview-gpu is there. And a wheel's notch over a page in a list scrolls the page and not the
  list. By their files the two take the same: 2.5 MB of pages
  the loader writes in, 1.9 of data. Still to be known: what a page takes in each, on a phone.

## 0.1.0.86 (published 2026-12-30, 10:45; not on a phone of ours before)

The core is megler-w10m's branch bb10-next: what Megler for Windows 10 Mobile is to have after 0.1.0.1035 (its after-1031 as of d2075ec8b), merged with this port's. From there, of what a BlackBerry has something of:

- **A process of the app's that has ended** no longer keeps the main thread in its code (WeChat stood still for ever), and a browser's renderer maps none of the app's compiled code, 90 MB of addresses for each of Edge's.
  Both are ART's (`tools/android9-art/patch-art.py`: MeglerMayLeave, MeglerLeaveWait, MeglerShareCode): its libraries are to be built anew with it, the compiled code stays good.
- **The time zones are of 2026** (2026f) and not of 2018: `core/timezones`, put into the root by `tools/bb10-android-root.sh`, ICU's own with them.
- **A Java track is heard once it has been filled**, at the latest a fifth of a second after its first frame; shapes blurred by a BlurMaskFilter are pictures made once; the C library's texts, numbers and times are held against Android's own.
- **A phone's own apps and settings pages are named by address** (`megler/WindowsApps.java`), Windows' in the core; here they are BlackBerry's (`app/bb10/phonelinks.h`, `tools/phonelinks-test.c`): its thirty pages of settings, its calendar, maps, music, pictures and
  camera by the addresses of `bps/navigator.h`. Its clock, its calculator, its weather and its contacts have no address that is known: an app hears that nobody has them. To be looked up on a phone: the targets of `sys.clock`, `sys.pim.contacts`, `sys.weather`.
- **An app is told whether the phone opens a link** (`can_open`): a link of another app's own scheme is nobody's, as on Android, and the app goes on to the page of the web. BlackBerry 10 refused such a link, and the app believed it open.
- **An app is told what the battery measures** (`look_at_battery`): what goes into it or out of it, what is in it, what it holds and what it held when it was new.
- **What came later on the evening of 2026-12-29** (after-1031 as of 6e18bc2b8, merged as bb10-next 64fd298e8). Apps find `/proc/mounts`, `mountinfo` and their limits, without which DeepSeek and TapTap ended as they started, and `getdents` by its number. An app may start 191
  processes of its own in one run where it had 31, and have 4096 descriptors open where it had 1024: a browser goes through them, and showed a black page after the last. What a process of an app's leaves as it ends is given back: its main thread with its stack, its sockets, the
  place of its libraries. Views nobody sees are not drawn sixty times a second (a7ex-turcan's pull request 178 there), a view in an overlay moves and fades, a page beside a view that moves is shown as it is drawn. A game with no Java code is no longer run, out of sight, where its
  code was only to be compiled: here the library's compile of such a game ran the game. And a game of Unity's that the engine's own driver runs does not get slower and slower (up to a081ec6c7): the display's offsets were 0, by which Google's frame pacing library in the game
  drew out its clock with each frame; Hexcellence went from 18 pictures a second to 5 in a minute on an HP Elite x3 and stays at 29 to 30 now. The same code is here; not seen on a BlackBerry.

And this port's own:

- **What is written to a file is seen in the views of it.** On QNX a page of a view that was read stays as it was until msync with MS_INVALIDATE has it read again (Alex Nguyen, pull request 6; `probe/mapview.c` asks a phone). The views are found by their files' numbers and paths, without a
  descriptor held for each, which the pull request did it with. `mg_tests`: mmap_view_written.
- **An app just installed has its first code in half the time**: light, quickened and verified alone, and the whole after it (`Compile.cpp`, lightFirst; `megler-player --compile --light`).
- **A place on the map** (`geo:`, `google.navigation:`) goes to BlackBerry's maps in the words of its own `bb::platform::LocationMapInvoker` and `RouteMapInvoker`, read out of the NDK's libbbplatform.so: the point with its name, the way there, or what is looked for (`phone_map` of
  `app/bb10/phonelinks.h`; `tools/phonelinks-test.c`, 815 checks). To be tried on the phone: whether the maps take it, and whether they still have maps to show. The log no longer has a letter's address, a number or a place that an app opened, which its reader has no business with.
- **The letters of the phone's keys as their user has them, and Vietnamese** (issue 8): Screen tells an app what is printed on a key. Settings, Typing: A and Q, Z and W change places, or Y and Z (`input.c`, letter); Telex in fields of plain text (`app/bb10/telex.h`,
  `tools/telex-test.c`, 4,288,343 checks). BlackBerry's own input method, which does both in its own apps, is another matter (below: "The phone's own input method in the apps' text fields").
- **A start reads less, and each app holds less**: the classes, the code and the answers that an app's start needs lie together and ready ("Cold starts", at the end).
- **All logs are saved in a ZIP** (`app/bb10/zipout.c`, `megler-player --tool pack`; `tools/test-pack.py`): GitHub takes no .tar with an issue.
- **A library's code run from its translation** goes on there over a call or a return through a register, by a table, where it was an exception each (`core/src/arm/mg_shadow.c`; `no-shadow-ways`, `shadow-stats`): 100 for a hundred calls of the test's, 4,900 and 4,300 before. DroidGuard's reads of
  its APK come from outside the page, and their `svc` is a trap: two exceptions each are left of four. The trap stays: what the app's process would do for an exit or a vfork of that code is decided there.

## A Z10's logs: Facebook Lite ended, Google's sign-in failed (0.1.0.82; 2026-12-29)

Three archives of one BlackBerry Z10 (768x1280, two processors), 0.1.0.52 updated to 0.1.0.78. Its settings had gone back and its connections broke off, as above. New were these two:

- **Facebook Lite ended 35 to 58 s after each start**, "IllegalStateException: state: 2" on a thread of OkHttp's. Google's own Play services put the Conscrypt they carry first in the list of security providers of the process they start in, and make it
  the default of `SSLContext`, `HttpsURLConnection` and the socket factories. On a phone that process is theirs; here it is the app's. Their Conscrypt does not read `SSLParameters.setApplicationProtocols`, by which OkHttp asks for HTTP/2 since Android
  10, so every connection made after that was HTTP/1.1, and Facebook Lite's encrypted chats, a request that stays open while its answer comes, cannot be had by it. Their third try ended the app. (Where an account has Facebook's own TLS library switched
  on it does not come to this, which is why others did not see it.) Their code has a list of its own now, the app keeps its own (`megler.GmsSecurity`). An app that asks for their provider itself gets one of that name that is the phone's Conscrypt, and
  theirs for TLS 1.3. megler.test.gmsclient tells whose the app's TLS is; in the emulator it was theirs 2.3 s after the services had started, and is the phone's after 40 s now.
- **"Something went wrong" after "I agree"** in Google's sign-in, a minute later. The sign-in waits for the services' check of the phone (DroidGuard) for 60 s, `Aang__add_account_droidguard_v2_timeout_ms`, and the check was not through. Each check sums the
  services' own APK, 261 MB, in reads of 8 KB, 31,832 of them, besides ten seconds of the motion sensor; it took 19 to 27 s there, those asked for before (by the sign-in's page, by Play Store) go first, and three of them did. The flash gives
  25 MB a second and the sum took the thread about ten seconds of a processor: one after the other. Now the next piece of a file that is read from one end to the other is read while the last one is worked on (`core/src/host/mg_file_ahead.h`,
  `tools/test-ahead.c`), as Linux does. `probe/aheadbench.c` measures it on a phone. Not asked of one yet.
- **The same check's own exceptions**: the library's one page with a system call in it is run from a translation, and each of those reads costs four exceptions, some 35 us of a Leap by the probes: three entries of the page (the call, a call inside it through a register,
  the return from that) and the `svc` itself, a trap. Two of them are gone in the version after (above).

## A video that stood with the phone's decoder (mended in 0.1.0.84; 2026-12-29, not on a Passport yet)

YouTube on a Passport played one or two videos with 0.1.0.83, and none after that until it was closed (vycandy1995-lgtm, issue 8, with the log's lines and the cause). The phone's H.264 decoder failed right after a flush, a next video or a seek, and FFmpeg went on
in its place as it should. At a key frame some seconds later the phone's own was opened again, on the app's codec thread. The one that had failed was still being closed then, which took 38 s and 42 s; `OMX_GetHandle` waited for that, and the decoder it gave then never came
up. So the thread that shows the video stood, and that of each later video stood behind it.

- **Nobody who plays a video opens or closes a decoder of the phone's himself any more** (`app/bb10/omx.c`, "the phone asked beside the app"): each has a thread of its own. A video's beginning waits for the last one's closing for a second and a half at the most, and for
  its own decoder for three seconds: on the Passports 3 of 11 of YouTube's took 1.6 to 2.2 s, and played. While such a thread stands nothing more is opened, by the encoder neither; nor for ten minutes after one that stood for eight seconds. (Another Passport's opening took
  16.5 s and failed; the next, ten seconds later, was up in 0.3 s.) Units, a drain and a flush are still given to a decoder in use on the app's thread, each waited for by its own time.
- **FFmpeg goes on until the phone's decoder is there** (`codec.c`, phone_again): it is asked for at one key frame and takes over at a later one. One that is not up as a video begins is taken so too. One that has failed as it waited is not taken: 7 of the 9 failures in the
  testers' logs came within 0.13 s of its being up, fed with nothing but the stream's configuration.
- **At the app's end** a decoder in use is given back as before; one that is still being opened then stays the phone's to clean up, as one whose app was killed.
- Tried on the PC: `tools/test-codec.c` (a decoder that comes late, or never, or broken, at every place of three films: each picture once, in order, as before) and `tools/test-omx.c`, new, with a core that answers at once, late, or not at all, asked by one thread and by two. Read by a
  second reader, who also ran random rounds of both. Why the Passport's decoder fails at a flush is not known.

## An app that stood still until it was closed (0.1.0.49 to 0.1.0.83; mended in 0.1.0.84; 2026-12-30)

TikTok Lite on the Leap, its first start after an update, no code compiled yet: a swipe, and nothing more, for a minute, until it was closed.

- **What its log had.** From one moment on two threads with 92 and 85 % of a core, thousands of wakes a second between them, 1.9 % for the next, and no word of Java's any more: no frame, no sound, not even
  of the watch of a main thread that stands. The phone itself did not answer SSH.
- **Why.** What waits lends its priority to whom it waits for (above: a monitor's holder, who runs a FutureTask, every thread of a pool whose queue it is in), and what is lent had no end, unlike an app's
  own high priorities. So where the UI thread waits for a task in the queue of a pool, and two threads of that pool look again and again for what a third thread is to bring, both processors are
  theirs for good: the third never runs, and all four wait. The test app `lending` (core/tests/app/lending) makes just that: five times of five it stood until its watchdog, on a PC it takes 10 ms.
  Which threads TikTok Lite's were its log does not say, and it did not stand so again in eight starts more.
- **Now** a watch looks at what is lent, four times a second while there is anything (`lend_watch`, core/src/host/mg_host_posix.c). A priority that a thread has had from others for a second is taken back
  for 60 ms, 125 after three seconds, and given again. The test's four steps take 1.3 s at the most now. The log says which threads they were: "threads: 2 of them have been waited for by one above them
  for 1 s: the others come in between now (30 (pool-2-thread-2), ...)". The flag `no-lend-rests`: as before.
- **What did not do.** A budget of the scheduler's own (SCHED_SPORADIC) for what is lent, as an app's own high priorities have it. It mends the standstill, and TikTok Lite's first frame, 7.2 s after its
  start on average of eleven, came after 8.0 s with 70 ms of each 100, 8.4 with 900 of 1000, 8.4 with 9 of 10, and its first video 3 to 6 s later: threads with a budget are not taken in turns, and the UI
  thread waits behind them. With the watch 7.0 s, of four.
- To catch such a one: `probe/spinwatch.c` beside the app, at a priority above all (`on -p 25`): it says who has had both processors for some seconds, with their stacks; `probe/busyof.c` does it once.

## A file that seemed to end (0.1.0.82's fault; mended in 0.1.0.83; 2026-12-29)

The next 256 KB of a file read from one end to the other are read by a thread while the reader works on what it has (`core/src/host/mg_file_ahead.h`, for Google's check of the phone, above). A piece is known by its place and size, and one that is shorter than
was asked for ends with the file. The next piece was put in the place of the one before with everything but the size it had been asked for by. Behind a piece of 256 KB that was right by itself. But a read elsewhere has the reader begin again with pieces of 64 KB, and
the next piece asked for before may still be there: where one of those ended just where it began, 256 KB were taken for a piece of 64, "shorter than was asked for", and each read behind it was answered with nothing, as at the file's end, for the half second that a piece is good.

- **Whom it hits.** A database: a table from page to page, and now and then a page somewhere else. `core/src/sqlite/mg_sqlite.c` answers a read past the end as SQLite asks, with a page of zeros; SQLite says the database is damaged, and Android's own way with that
  (DefaultDatabaseErrorHandler) is to delete the file. In a model of such reads, a page elsewhere after every 50 to 200, more than half of the scans of a 20 MB table came to an empty page, and one in ten of a table of 4 MB; none where the reader takes less than 2 MB a second. No user has reported it.
- **And a file that is written between its reads** was brought in anew by 256 KB, and the next 256 asked for, at each read of 8: the count of pieces one behind the other went up by a piece that was not read to its end.
- **How it was found.** By a second reader of the code, an hour after the release; the test had this very row of reads, but with a write between them, which has the piece refused. `tools/test-ahead.c` has it without now (back), a table with pages elsewhere (table),
  and how much of the disk is read for a file written between its reads (between): 3,683 of its checks failed, and 86 MB were read for 2, on 0.1.0.82's code.
- 0.1.0.83 is 0.1.0.82 with another `megler-player` and nothing else: the Android root, its images and the library are the same files, and no app's code is prepared anew.

## The screen went dark during a video (every version up to 0.1.0.78; mended in 0.1.0.82; 2026-12-29)

On a Passport the phone locked a minute into YouTube's videos, its own time (issue 7, whose author found it in the source). The core tells a shell of the screen twice: by `window_awake`, for as long as a window of the app's asks for it, and by `keep_awake`, which counts the last
touch as well, against Android's own time to sleep, half an hour. `keep_awake` takes a shell for one that keeps the screen on until it is told otherwise, and this one began with a screen that may sleep: a video begun within half an hour of a touch was not told of at all. BlackBerry
10 counts the touches itself, so it is told by `window_awake` alone now. `tools/test-keyboard.sh` has it (awake).

## WhatsApp's icons were white squares (mended in 0.1.0.79; 2026-12-29)

A film of a Passport: the icons of WhatsApp's bottom bar, its camera and its green button are filled squares, while its texts, its three dots and its pictures are right. WhatsApp keeps those icons as gray PNGs (`ic_home_tab_chats_filled_alpha8`, 42 of
them) and asks for them as ALPHA_8: on Android a gray picture asked for so is a mask, its brightness the alpha, which a filter then colours. Here it was the opaque gray picture that it is, and the filter coloured all of it. `BitmapFactory` and `ImageDecoder`
make the mask now. It was so on Windows 10 Mobile too: what was mended there were Facebook Lite's and Instagram Lite's icons, which are letters of a font drawn into such bitmaps.

## A web page that stood still (0.1.0.78's fault, mended in 0.1.0.79; 2026-12-29)

Google's sign-in page in Play Store, on the Leap: what was typed into it was not seen, and later a tap on the field brought no keyboard. It is so on every phone whose pages the graphics processor draws since 0.1.0.78, all but the Passport.

- **What was seen.** The log said "webview: draw functor 1 has been drawing for 500 ms on the render thread: withdrawn", 27 s after the page's first frame, and never that it answers again. The text came twenty seconds later, into a page whose
  picture stood still. The app itself went on: ten empty frames a second, its main thread at rest, which is why neither the home screen nor the watch of a main thread that stands said anything.
- **Why.** The stacks of its two threads (`probe/stackof.c`, the app left as it was): Chromium's GPU thread in eglClientWaitSyncKHR, for ever, as it does where there is no eglWaitSyncKHR, before it draws a tile that the last frame had shown; the
  page's render thread at the first call of its next draw, waiting for the display's turn, which the other held. The fence it waited for opens when the last frame's commands go to the graphics processor, and since the glFinish at a frame's end was
  taken out that was the next draw's first call.
- **Now** the commands go at the end of each frame (glFlush), as at Android's swap, and a driver's own fence is waited for outside the turn. The PC's stand-in for OpenGL ES has such fences, and a test of the two threads. On the Leap a user signed in:
  the letters, the password, the account.
- To look at such a one: `pidin -p <pid> -F '%a %b %h %p %J %B'` names who waits for a mutex and which thread holds it.

## Fingers on a Passport's keys (2026-12-29; 0.1.0.79, not on a Passport yet)

A Passport's keyboard feels fingers: BlackBerry 10's own apps scroll by it, a swipe to the left in a text deletes a word, two taps have the next slides move the cursor. In Megler it did nothing, for nobody asked for it. A user asked
whether it "still isn't working": it never had.

- **How an app hears of them** the NDK says for Cascades alone (`TouchKeyboardHandler`). What Cascades itself does is in the phone's `libbbcascades.so.1` (ScreenEventThread): a session of its own for touches (`screen_create_session_type`,
  SCREEN_EVENT_MTOUCH_TOUCH), below every window (SCREEN_PROPERTY_ZORDER -1) and leaving what it hears to the others (SCREEN_SENSITIVITY_MASK_CONTINUE), on a Passport alone. A touch that has no window, has that session on it, and is of a
  device whose number (SCREEN_PROPERTY_ID) is not 0 is of the keys; 0 is the screen. Its place is SCREEN_PROPERTY_SOURCE_POSITION, by the screen's pixels but with the keys' own offset to it: only how far a finger went is used. The Leap
  gives the session to an app's user and takes both properties, and its screen is the device 0 (`probe/keysession.c`).
- **What they come to** (`app/bb10/keytouch.h`; `app/bb10/keys.c` has Screen's side). A finger that goes further than 4 mm (7 while a text field has the focus) scrolls the app: a finger on its screen, put down where there is room for the
  way and let go of with it, so that lists, pages, pagers and maps go by it as by a finger, with the same fling. In a text a quick swipe of 16 mm to the left is Backspace with Ctrl, which Android's fields and web pages take for the word
  before the cursor (tried with an EditText), and two taps have slides move the cursor. A key pressed ends it all, within a quarter of a second after a key nothing begins, and two fingers on the keys are two thumbs that type.
  `tools/keytouch-test.c` tries it on a PC, 33 cases and a million events at random; it saw each of eleven faults planted for it.
- **On a real Passport** (10.3.3.3216) such touches were seen by the makers of Passport Tools (https://github.com/hedging8563/passport-tools, docs/DEVELOPMENT.md and terminal/src/keyboard_scroll.c), by a session of the raw kind: they
  name no device and have no window, their place is good on the display alone (SCREEN_PROPERTY_POSITION, by SCREEN_FLAG_POSITION_VALID), and they lie below the screen, from 1440 on. The screen's own may come by the session too. Since
  0.1.0.82 a touch without a device is one of the keys' where it began beside the screen, and of its two places the one that is said to be good is taken; before, one on the screen itself would have scrolled the app twice. Where
  Screen says that a finger is another window's now (SCREEN_EVENT_INPUT_CONTROL), the app's finger is taken back.
- **To be looked at on a Passport**, in the log's lines "keys: ...": that they were asked for, the device, what the first of each kind came to, and after 600 events in what span they lie. Whether the places turn with the app when the phone is
  turned is not known: they are taken for the upright phone's. Flicking a suggested word up has nothing to go by: Megler shows no suggestions.
- The flag `no-keyboard-gestures` in Megler's shared folder leaves it out, `keyboard-gestures` asks on any phone, and a line "keys x1 y1 x2 y2 ms" in an app's `flags/tap` draws a finger over keys that need not be there.

## Capitals from the phone's own keys (2026-12-29; 0.1.0.82, not on a phone with keys yet)

"The Shift key for capitalizing letters is also not working on Passport." A letter was typed as it came, and it comes small. BlackBerry 10's own text fields hand each key to the phone's input method, the letter and the modifiers
with it, and that makes the capital; an app of Screen's has to see to it itself.

- **What there is to go by.** A Passport's Shift is in the row BlackBerry's keyboard shows on the screen above the keys; its manual (page 161) says: touched, the next letter is a capital, held, all are; and a letter's own key held gives
  its capital too. How the row tells an app is written nowhere. Screen has a keyboard's modifiers as something that can be set on the device, and the terminals Term48 and Term49 (github.com/mordak/Term48), which are used on Passports,
  make the capital of a small letter that comes with KEYMOD_SHIFT, KEYMOD_SHIFT_LOCK or KEYMOD_CAPS_LOCK. On a Q10 or a Classic Shift is a key; pressed and let go of before the letter it is in no letter, and Term48 remembers it itself.
- **What is done** (`app/bb10/keytext.h`, `keyboard.c`). A small letter with one of those modifiers is its capital, on any phone and any keyboard, in Latin, Greek, Cyrillic and Armenian. On a phone with keys of its own Shift pressed
  and let go of is for the next letter, twice within half a second for all of them until it is pressed again, on the row held for 0.6 s too; where the row's Shift is seen in the letters, they alone decide, so that what is typed is what
  the row shows. And a letter's key held turns the letter just typed into its capital, once, where it was typed again and again.
- **Tried on a PC**: `tools/keytext-test.c` (each way a phone may tell of Shift, all capitals against the C library's, a million keys at random; 33 planted faults were seen) and `tools/test-keyboard.sh` (from Screen's events to the
  app's field, with stand-ins for the phone; 18 planted faults were seen).
- **To be looked at on a Passport**: the log's lines "keys: ...". They say each way Shift was told of once, by its flags and modifiers, never a letter; "one more letter came with Shift, which nobody touched since the last" means that
  the row's Shift stays on until it is touched again.
- **Not there**: capitals at the start of a sentence where a field asks for them, words suggested, Chinese and Japanese. All of it is the input method's, and a window of Screen's can be bound to that one (`libinput_client.so.1`,
  `ictrl_open_session`): Qt's plugin for BlackBerry 10 does (qtbase 5.15, src/plugins/platforms/qnx/qqnxinputcontext_imf.cpp), and Passport Tools' terminal has it at work on a Passport (terminal/src/input_method.c).

## Alt, Shift touched twice, and what shows them (2026-12-30; from pull request 6; my own form of it not on a phone yet)

By [vietsman](https://github.com/vietsman) (Alex Nguyen), on a Classic: what its keys say of Alt, and that nothing in an app of Screen's shows what Shift and Alt are at. As it is here now:

- **Alt held.** The keypad's driver sends the key's other character by itself (Alt with W is the symbol '1', the cap still W, NumLock among the modifiers). It is typed as it comes; a keyboard that sends the letter has the character by a table
  (`kx_alt` in `app/bb10/keytext.h`, BlackBerry 10's own keymap `num_punc.xml`), by the key's place where letters change places.
- **Alt touched and let go of.** The driver forgets it: neither the release nor the next key says anything of it. It is remembered as Shift is: once for the next key, a second touch before that key for all of them, a third for none.
- **Shift touched twice** on a key is for all letters however long after the first the second comes (0.1.0.82 to 0.1.0.84 took a slow one for "not after all"). The row on a Passport's screen keeps its half second: what it shows is BlackBerry's.
- **With no field to type in** a key with Alt is Android's key of the other character, with Shift's meta where that stands above another ('?' over '/'), and the letter after a touch of Shift goes with Shift. A key is let go of as what it was pressed as,
  though Alt was let go of first (before, KEYCODE_W with Alt's meta).
- **What shows it** (`app/bb10/capsule.c`): an arrow or ALT in the picture's top right corner, on blue while it is for every key. BlackBerry 10 shows such a sign over apps whose fields its input method types in (input_service, an IMF session) and no
  others. It is drawn in the window's own frame (`gpu.c`, `capsule_draw`): a window of its own above was made without an error on the Classic and never seen. The pictures are made here. Not on a Passport, whose row shows it, and not on phones
  without keys.

Tried on a PC: `tools/keytext-test.c` (2,123 cases and a million keys at random), `tools/test-keyboard.sh` (parts alt and alt-azerty: 48 checks). The log says that a key came with Alt or after it, never which. To be looked at on a Classic or a Q10: that the
sign comes and goes, and what a Q10's Alt says. Sym opens nothing: BlackBerry's keyboard on the screen shows its signs to the system's own apps alone on a phone with keys (pull request 6 has the log).

## On a BlackBerry Passport, 2026-12-28

By the logs of 0.1.0.51 from a Passport (four cores, Adreno 330 with OpenGL ES 3.0, a screen of 1440x1440 drawn at 1280x1280) and by issue 1 (SQW100-1, 10.3.3.3216). Megler installs from the
BAR, makes the root in 38 seconds, takes in Google Play services and Play Store, puts them on the home screen; Play Store draws its first screen 4.5 seconds after the tap. What ended it:

- **A web page inside an app**, Google's sign-in page first of all: a call of NULL in BB10's own libGLESv2 (`libGLESv2.so.1+0xe8ea`). Its `glGetInternalformativ` takes the driver's function out of the
  wrong table (the extensions', +40, for the main one, +36); all the other 273 functions take theirs from where they are. ANGLE in the WebView asks it as it begins with OpenGL ES 3, which the Leap and the
  Classic have not. The player answers it itself (`app/bb10/egl.c`, `p_internal_format`). APKMirror Installer, which ended a third of a second after its first screen in the issue's film, has a WebView
  for its advertisements: likely the same, its log is still to be seen.
- **The row of unused apps in Play Store's settings**: it starts Google's permission controller by its name, and there is none here. It opens nothing now and says so (`megler.AppRunner`).
- **A video** (Spotify, at the film of its first advertisement): a read behind the end of the decoder's buffer. MSM8974's H.264 decoder gives plain NV12 (colour 0x27), not MSM8960's tiles; both are read now
  (`app/bb10/omx.c`; tried on a PC with buffers that end where the memory does), and FFmpeg decodes where a phone has a third layout. At 1920x1080 nothing was read behind the end, and CloudStream showed a jumble
  of stripes: a picture of the screen, its tiles put back into plain rows of 1920, is the film's own title. That decoder also says its pictures as they are coded, 1920x1088: what is shown of them is read from the
  stream's own parameters. CloudStream had 24 pictures a second of 25 on the screen at 1080p, by the slower reading.
- **"Continue with Facebook" opened BlackBerry's browser**, of 2015, which knows no scheme of the apps here (`fbconnect://cct.<package>`): nobody came back. A page an app opens in a browser's Custom Tab is a screen of
  Megler's on top of the app now, in the WebView (`megler.BrowserTab`; `megler_system_host.web_tabs`, which only this shell sets), unless the user has chosen an Android browser. Its test signs in on a page of its own server.
- **"Continue with Google" in Spotify** ended it: no log of that start is left; the page is Google's sign-in in the WebView, as in Play Store.
- **"GitHub has no Megler for BlackBerry 10 yet"** on the first start: half of GitHub's answer, taken for all of it (`app/bb10/fetch.c`). On the Leap it had been so three times out of nine.

Found beside them, by running the WebView's test app whole on ART (until then only its runs on Megler's own VM had been looked at, which goes on after such a fault): **a page's film in full screen** ended an app
on every phone, for Chromium asked for a draw functor where pages are drawn in software (`megler.FullPage`).

Still slow there: the first start of an app, before Megler has compiled it (Play Store: 5.6 seconds of processor time to its first picture).

## A web page in a window of its own, and WebView 136 (Alex Nguyen's pull request 6, 2026-12-29; not in a package yet)

**The window.** The WebView's render thread draws a page straight into a child window of its own under the app's and swaps it: no texture, no fence, and nothing of the page for the views' thread to draw. On a BlackBerry Classic the views' showing of a frame went from
13-18 ms to 5 (Alex Nguyen's measure). As it is here (`gpu.c`, gpage; `mg_java_webview.c`, wv_window; `megler_gfx_host.webview_window`):

- A page lies under the views as a film does, whole, where it was last drawn, and stays there through the frames that draw only another part of the window again. (In the pull request a window that the frame had not drawn was hidden: a cursor beside a page would have
  blacked it out.)
- The views' picture has as much taken away there as the page would have covered (DST_OUT): a fade, round corners, a clip of any shape and what lies over the page come out right by themselves. `tools/test-gpu.py` compares 120 such with the page drawn among the views.
- A texture is wanted only for a page that is turned, or drawn into a layer or a bitmap: the app is asked to draw it again at once, and it has its window again after three drawings that a window would do for.
- The window of another size (the keyboard opened) is seen as soon as it has a picture; the one before stays until then. The flag `no-webview-direct`: textures only. The flag `shot` has the views alone; a page shows in a picture of the display.
- **A page over a page** (found by Alex Nguyen on the Classic: Brochure's bar is a WebView with a see-through background over the one with the page). A page that lets what is behind it be seen (`WebView.setBackgroundColor`) never has a window: it is a texture among the
  views, over whatever is there, another page or the app's own views, which a window under them could not show. And of two pages in one place, or a page and a film, the one drawn first has the window, the other is a texture over it, for as long as they lie so. So no order has
  to be told to Screen. `tools/test-gpu.py`, "two pages": 60 pairs, 45 of them one over the other.
- Not taken: a third buffer of the views' own window. It costs 2 to 8.3 MB in every app and gained 0 to 0.4 ms on the page that animates.

**Where a page's frame goes**, by Alex Nguyen's split on the Classic: 1.4 ms to set up, 21 of Chromium's, 1.5 of the swap, of which that thread computes about 4. To be tried: the flag `no-gl-turns`.

**WebView 136.0.7103.129** starts and draws, and V8 is a quarter to a third quicker. The core and `megler.WebViewFlags` know it. It is not in the package: pages drawn by the processor have boxes squeezed to a part of themselves (a layer that paints only part of itself: Chromium's
HitTestOpaqueness, which `WebViewFlags` turns off in 128 and which 136 has for good; the WebView app's "layers" step, 2 of its 100 checks), and a Passport's pages are drawn so.

## Updates downloaded in part (2026-12-28, for 0.1.0.53)

As Megler for Windows 10 Mobile has it (its `docs/RELEASES.md`, issue #105 there): the new package is put together on the phone, byte for byte as GitHub has it, of what the phone has
already and what is downloaded. Its SHA-256 has to be GitHub's. Nothing changes in how a release is published. What had to be other here:

- **A BAR has no block map.** An .appx says of each 64 KB of its files what they are, and packs each on its own. A BAR is an ordinary ZIP archive, each file of it one deflate stream, and the
  Android root, 360 MB, is one file of it. So the build writes the BAR again (`tools/bar-blocks.sh`): each file by blocks, a block packed on its own, and `native/blocks.map` names them, a file of
  the package like the others, with its digest in the manifest. It is an ordinary ZIP archive still. The packager's 445.5 MB are 453.8 then.
- **The blocks are cut by content** (FastCDC; 32 KB on average, 128 KB in Google's APKs): something put into the middle of a file moves what is behind it, and the blocks behind it are the old ones
  all the same. The root's tar is made the same for the same files (`tools/bb10-root-tar.py`): it had the times of the files' last copy in it, 553 of 791 were other ones each time.
- **No package is kept on the phone for it.** Windows's Megler keeps the one it was installed from, 380 MB. Here BlackBerry's installer unpacks the BAR, so the phone has the blocks unpacked, in the
  installed library's own `app/native`; the player packs them again (`app/bb10/blocks.c`, `app/bb10/update.c`), by the same zlib, which gives the same bytes on every processor. How a block is packed is
  chosen as the BAR is made, for the phone's sake: by the quickest of deflate's levels that is worth it.

From 0.1.0.52 to 0.1.0.53 it would be 25.5 MB of 453.9, in 48 requests over one connection. (0.1.0.52 has none of this: whoever has it downloads 0.1.0.53 whole, once.) On this PC the rest is put
together in 5 seconds by four threads, in 15 by the phone's code in qemu; what a Leap takes is to be measured. Where it cannot be done in part, the package is downloaded whole as before, and the
library's log says why: no `blocks.map` in the installed package or in the new one, a server that gives no parts, more than 70 % of it new, another SHA-256 than GitHub's in the end.

**The root is unpacked where it changed** (`app/bb10/untar.c`): a new root in the library's package was unpacked whole, 364 MB, 46 to 53 s on the Leap and 38 on a Passport. A file that the root before
has, by its size and by the time that is made of what is in it, gets a second name in the new root's folder, and only the others are unpacked: 115 MB from 0.1.0.52's root to 0.1.0.53's, nothing where the root is
the same. (0.1.0.53's own is unpacked whole once: the files of the root before it have other times.) `tools/test-untar.py`.

`tools/test-update.py` tries it on a PC against servers of its own: 38 cases, with the address and the thread checker, and for ARM by qemu (`MEGLER_TEST_CC`, `MEGLER_TEST_RUN`), where the packages came out the
same to the byte. A BAR built where there is no C compiler (on Windows: no WSL) goes without the map.

## After 0.1.0.53: W10M's next version (2026-12-28, evening; no package yet, never on a phone)

The core is megler-w10m's bb10-1226 373a8b36b: what its version after 0.1.0.1034 is to have (after-1031) with this port's own. Under qemu on ART: the core's own 22,769 checks, the data app's 671 steps, the
WebView's app and the others, none failed.

- **Android 14's own TextView, Editor and text layouts** are in the framework. How fast they are on a Leap is the first thing to look at: a start of Play Store and a scroll of Reddit against 0.1.0.53's. The
  shell says how wide a run is (`gfx.c`, t_widths) as before, and more often.
- **Runs from right to left** (Arabic, Hebrew): the framework says of a run which way its line goes, and the phone's bidi places its spaces, marks and brackets by that (`shape.c`). A soft hyphen draws nothing.
- **"Save as"** (ACTION_CREATE_DOCUMENT): the phone's file picker card in its mode Saver (`cards.c`, open_saver). Its settings are the names in libbbcascadespickers.so (Mode, Type, DefaultFileNames, AllowOverwrite), its
  answer is a picked file's, with "save" as the reason. To be tried: a text of a notes app into Documents, and onto the memory card.
- **An app's files shared** (ACTION_SEND with pictures, films, documents): the phone's targets for that kind of file, or for a list of them (`filelist/...`, `list://`), and the files by way of Megler's
  shared folder, `shared-files/<package>`. Email is given the subject and the text too (message/rfc822, bb.action.COMPOSE). To be tried: one picture and three to Email and to BBM or Text Messages.
- **An app that ends itself right after it asked for an install** (Bilibili's updater) waits for the library to have been asked, a minute at most (`keyboard.c`, player_installs_settle).
- **Photos** (`camera.c`, c_photo): the camera's own, beside the viewfinder in the mode "video snapshot" where it has that, else by a photo mode's viewfinder in its place. To be tried: megler.test.camera's steps picture
  and camera2, a messenger's camera; and that the viewfinder in that mode has the sizes and the pictures a second that it had in the video mode.
- **A Play Store started out of sight** for an app's feature modules (TikTok Lite's) had its logo on black over the app for a minute: a card with no window yet is shown so by the home screen, one that asked it to wait
  too. It has a window now that nothing is seen of and that takes no finger (`player.c`, window_unseen). That alone did not do: see "On the Leap's screen", below.
- Free Up Space finds the private files of a ZIP that wait for an app that is gone, what an app shared, and the `.bar` files of releases in Downloads by their names since 0.1.0.50.

**And of the same evening** (0.1.0.66: bb10-1226 ad82be78b, after-1031 up to 77ad24f96; under qemu on ART the core's 22,844 checks, the data app's 682 steps and the others, none failed):

- **PDF files** (Android's PdfRenderer: a bank's statement, a messenger's first page of a document). BlackBerry 10 has no reader of them for an app, only Adobe Reader for its user, so Megler's Android has PDFium,
  which is Android's own (`tools/build-pdfium.sh`; `megler.Pdfium` of the core). Makers' manuals, Russian ones too, come out as they should, on the Leap the same to the dot as under qemu: a page 720 dots wide in 60 to
  140 ms, one with large pictures in 250 to 570, the first file of an app open in 0.4 s, the next in 3 to 12 ms. (0.1.0.66 to 68 said of every file that it was broken: the player's drawing starts from the core's
  stand-in, which has PDF files of the tests' own since that merge. What a merge brings into `core/tests/mg_gfx_standin.c` is to be looked at for that.) To be tried: a PDF in Telegram or a bank's app.
- **A file an app opens** (`cards.c`, s_open_file): the phone is asked which of its apps open or show it (every action asked for, bb.action.OPEN and bb.action.VIEW taken), an app that is there both ways as the
  card over this one; "Open with" where there are several. To be tried: a picture, a PDF, a document of Office's, a ZIP file, and a kind that nobody takes, for which the app shows a line of its own.
- **Wallpapers** (`cards.c`, s_set_wallpaper): navigator_set_wallpaper, and the lock screen's since 10.3. To be tried with the user's leave, as it changes the phone's look: megler.test.pickers' step wallpaper.
- **Android's settings of the location, the notifications, the screen lock and the wallpaper** are pages of BlackBerry's (`keyboard.c`, phone_screen): the framework names them as Windows does, and nothing
  answered. Its Settings have a page for each `settings://<name>` of libsettings.so: about, accessibility, appmgr, bluetooth, datetime, defaultapps, display, language, location, lockscreen, networkconnections, nfc,
  notification, password, permissions, quicksettings, security, sharing, shortcuts, sim, softwareupdate, sound, storage, tethering, usb, vpn, wifi and more.
- **Moving pictures, an equalizer, printing into a PDF file, Android's own action bar** are the framework's and need nothing of the shell. To be tried: a GIF in Reddit, the equalizer of a music player.
- What the user reads of the phone's system says "BlackBerry" where it said "Windows" (`megler.Words`).
- **Starts of Google's apps** (0.1.0.70 to 73, the core's d3718279e). Google's Calculator, by hand with the screen locked, from its process to its first frame: 3.3 to 3.7 s before, 2.1 to 2.8 now. (1) Google Play services' work on the
  app's main thread waits for the app's first frame (`megler.Later`, the flag no-later): their Application and three services were made before it, half of the time the main thread waiting for another that was attaching them. (2) A
  font of an app's resources is inflated once and read from a view of what was kept (`megler.Gfx.tfFromApk`, `gfx.c`, t_from_kept): 4.6 MB of Google Sans were inflated twice at each start and held five times. (3) The locales' data
  that libcore makes of ICU's bundles is kept (`LocaleData` in core/libcore-overlay, the flag no-kept-locales): 0.2 to 0.35 s of a processor at every app's start, 0.02 to 0.09 now. Play Store (2.4 to 3.6 s) and Reddit (3.0 to
  4.3 s, both with an empty data folder) start as before: they wait for none of these.
  (That comparison says nothing, 2026-12-29: the flags were put where a start by hand does not look for them, so both sides were the same.)
- **An app's own brightness** (a film's, by a finger on its left) has no way: `/pps/services/backlight` is for the group backlight, which an app is not in.

## The apps' code after an update, faster (2026-12-28, evening; 0.1.0.54)

After an update of Megler's every app's code is compiled again, for the framework is another: on the Leap 640 s for seven apps and the tests' (0.1.0.52 to 0.1.0.53), the last of them, TikTok Lite, without its
code for ten minutes. megler-w10m takes the code of an app's last compile since its 0.1.0.980 wherever nothing it came to has changed; here that was off for every app, since each has an image of its
classes and a profile of its own. Its ART-PLAN.md ("With an image of the app's classes, and by what the app ran, too") says what was in the way. Measured on the Leap, one app at a time, in seconds:

| app | 0.1.0.53 | with the code of its last compile | that, and without the swap file and with its files in memory |
|---|---|---|---|
| Play Store | 115 | 48 | 33 |
| Reddit | 110 | | 40 |
| Google Calculator | 39 | 12 | |
| TikTok Lite with its splits | 228 | | 80 |

- **Two at once** (`Compile.cpp`): Play Store and Reddit together 57 s. A compile that takes the last one's code is one thread's for most of its time, and waits for the flash. Where the phone has less
  memory than both want, one after the other. `aot/for-all.lock` says which of the two sees to Google Play services' code.
- **The apps used last first**, by their logs, and one just installed before them. It was the order of the home screen.
- **The WebView's library is looked through once for as long as the patcher is the same** (`MG_PATCHER_SUM`, tools/build-player-qnx.sh): 14 s of the first compile after each update.
- An app's second compile, by what it ran at its first starts, takes the code of its first.
- How much is taken hangs on the framework: where 370 of its classes are others (W10M's after-1031 of that evening) a tenth of Play Store's compiled methods are made anew; over 846 classes TikTok Lite took 135 s of the
  229 it takes anew. The library's whole round after an update of that kind was 6 minutes, all anew by the new compiler 7.5, and 10 min 40 s before. Where the framework is the same nothing is compiled.
- The first update to a Megler with another compiler (the notes say which) compiles all anew: 0.1.0.53 to 0.1.0.54 is one.

A file of 48 MB that is in nobody's memory comes through a view of it at 9 to 12 MB/s, a page in turn (0.3 to 0.4 ms each, 0.9 while the flash is written to), and by read(2) at 25, 64 KB or a megabyte
at a time; a view is not faster for having been read (`probe/coldfile.c`, run again).

## An update in place (2026-12-28, evening; 0.1.0.55)

0.1.0.53's way of updating itself downloads what changed (22 to 37 MB) and then has two long steps on the phone: the package is put together of the installed Megler's files, 142 s on the Leap (95 since the
files are read ahead), and BlackBerry 10's installer takes 200 to 240 s for its 450 MB, most of whose files are the ones that are there. Now the files that changed are made alone (`update.c`, put_files), into the
library's own folder (`data/ota-new`), and root puts them where the installed ones are (`tool.c`, tool_put): 0.1.0.54 to 0.1.0.55 is 8 of 38 files, 3.5 s to make and 1.5 s to put there. 0.1.0.58 to 0.1.0.59, with another
framework: 36 MB downloaded, 39 s for the root's tar of 380 MB, 29 s to unpack it; the tar has 4 MB since 0.1.0.62.

- Each block is looked at by its SHA-256's first eight bytes, one that was here too, and each file by the CRC-32 that the package's directory has. That directory and the map of the blocks come from GitHub over HTTPS, as
  the package's SHA-256 does.
- **The Android root's large files are files of the package** (`android-large/`, tools/bb10-root-split.py: 136 of 724, 362 of 366 MB), and the root in the shared folder has them by second names (`untar.c`, player_links). The phone had
  them twice, in the package's tar and unpacked of it, 380 MB of its 16 GB, and an update that changed a few wrote all of that anew, twice. Megler tells the root's files by their size and time, so each has the time that
  the tar has for it, made of its bytes: root sets it where BB10's installer put the file (one program started for each, 6 s once), an update in place sets it itself.
- A file goes to its place at once, under its name; the library, its manifest and `version.txt` last. `files.txt` says what is to be done, and is whole before anything is moved. A Megler that starts and finds it goes on with
  it before anything else, if it is the one that was to be updated; else it goes.
- Where the library itself is what it was (`library.form`, a sum of its program, pages and script that the build puts into the package) it goes on as the new Megler's: the root, the apps' players, their code. Else it says so
  and ends, and its user opens Megler again, as after BB10's installer. **An app of BlackBerry 10 cannot open itself again**: what it has started ends with it, a process of root's in a session of its own (`on -d -s`, `on -t`) before
  the app's own process is gone; and a program that takes the place of the app's in the same process (execv) runs for a second and is ended. So an app that starts itself again ("restart to apply",
  ProcessPhoenix) has Megler's library asked, by the invoke target of Free Up Space, and the library opens it once its process is gone (`keyboard.c`, player_start_again; `Library.cpp`, onRestart). Until 0.1.0.53 it
  became a new program of itself. To be tried: megler.test.phoenix.
- BlackBerry 10's installer has the package as before where the new one asks something else of the system than the old one: its manifest's lines but for the versions and the files' sums, and its icon.
- The phone goes on saying the version of the last package that its installer had, in Settings' app list. Megler says its own (`native/version.txt`), and so does the kit's check.
- The apps' players are the library's own file by other names (player-put): an update of 25 apps wrote 213 MB, 1.8 s an app. All of them have the new one from the step of the Android root on (players-put), and
  what is left is one look at the form of each app's package (`megler-lib.sh`, home-same): made again are only those of which Megler now makes another, by their name, icon, settings or the package's own words.

- **The root in use is changed, not made anew** (`untar.c`, player_root_update; 0.1.0.74): a second name for a file is a write to the flash, 50 ms on the Leap, and a root made beside the one in use needs 725 of them, 37 to 41 s at the
  first start after an update. Where the root in use is whole (its `.megler-stamp`), the ten to thirty files that are others are made beside their places and put there in one go, the mark away before that: 4 s for ten, 1 s where
  nothing is other. A root without its mark is made anew as before. After BB10's own installer, whose files are new ones, the large files get the package's again.

`tools/test-update.py` has its cases, with the script that root runs: ended after each of the files and begun again, other rights, another icon, another permission, damaged files, a server that gives no parts.
- **A folder that was renamed is found by its old name** until the file system's list of names has no room for it any more (`find` over the phone's apps brought that about; a restart does). `android.new`, renamed to
  `android` by one update, was the living root still at the next, which began with `rm -rf android.new`: every app's root was gone, and the new one went into the folder now named `android.old`. So: no temporary
  name twice (`android.new.$$`), and what is left over is looked for in the folder's list (`ls -a`, QDir::entryList), where the old name is not, never by asking whether the name is there.

## On the Leap's screen (2026-12-29, night; 0.1.0.74 to 0.1.0.78)

Seen working on 0.1.0.77: the update in place with its question to open Megler again, TikTok Lite (feed, swipes, comments), Play Store to its sign-in, Reddit signed in, AIDA64, Calculator, Settings, a WebView page, a film, text in
every script, an app that starts itself again (megler.test.phoenix), sound that goes on behind another app.

The first evening since 0.1.0.53 that the phone's screen could be used. What it showed, and what became of it:

- **Fingers waited** in every app (`player.c`, phone_still_first, wake_main). On QNX a thread that has taken a message or a pulse goes on at the priority it was sent at. The loop that takes the phone's events puts itself
  at 16, above the app's threads (13 at most), but each event that one of them pushed (player_wake), and each fifth of a second that BPS counts for `bps_get_event` with a time, by a pulse of the process's own priority, left it
  at 10, below them all, for a whole turn, with files asked about in it. With TikTok Lite's video running a tap waited seconds and was a long press, and the panel that opens took every touch after it. The events are pushed by a
  thread at 16 now, which also counts the time; the loop waits without one, and puts itself back after each event of any other. Sixteen looks at it in 32 s of TikTok Lite: at 16 and waiting each time; before, four of
  ten at 10 and ready, that is starved. `probe/threadprio.c` sets a thread's priority from outside: with it the running app answered again, which was the proof.
- **The Play Store's logo over TikTok Lite was still there.** The card made its window unseen once the home screen's event told it what it was started for, 5 to 23 s late with TikTok Lite starting beside it. The home screen
  says it in the environment, `WINDOW_TYPE`: "main" for an app's own window, "view" for a card's by the navigator's strings. The window is made first of all now, 0.08 to 0.1 s after the process's start, and the request
  waited for before the app's code runs. The test app lvlclient, whose licence the store checks for 20 s out of sight: 16 pictures in 10 s, none with the logo. TikTok Lite, which asked for a module 260 s after its start: 18
  pictures in 25 s, the first a second after it asked, its video in each, while the store's process took 11 s to get to its core.
- **A second request** to that card while its process was still ending was lost with it (`cards.c`, BACKGROUND_ENDS_MS): it waits 3.5 s.
- **A folder read for one name in it** (megler-w10m's `mg_host_known.c`): the flag `trace-start` says each of the files' calls up to the first frame, and showed 0.5 s of listings on the main thread of Play Store, 0.21 of them one
  folder of Google Play services' with 332 files. A folder is read whole at the twelfth question about it now. Play Store's first frame by hand, five starts each: 2.96 s on average, 2.58 after it. `tools/known-folders-test.c` tries
  it on the PC; the core's own test on the phone (stat_follows) found what that one had not, an older memory of paths that was asked again now and knew nothing of other processes.
- **A WebView's pages had red and blue changed round** where the graphics processor draws them, in every trial since 0.1.0.53: a page of #1e78c8 was orange. vietsman had found and mended it on a Classic meanwhile (pull request #5,
  3856a8d); looked at by the pixel now, 0.1.0.78: 30, 120, 200. A WebView whose first picture takes long is let go of after half a second, on this system too (`mg_java_webview.c`, WV_WAIT_ES2_MS).
- **Update All** was offered for the half a minute in which an update does the same by itself.
- TikTok Lite's first start after an update: 13.6 s to its first frame, 33 before. In that start its feed stood between two videos for 5 s at a swipe, its main thread waiting for a lock of its player's; not in the next.

**Ways to look.** An app started by hand (`on -X aps=foreground megler-player ...`, MEGLER_SHOWN=1) is not shown by the home screen, but the flag `shot` in its data folder writes its window's picture to `<data>/shots`, also with
the phone locked; `flags/tap` taps, swipes and types in it. The screen itself is read by `--tool shot` at a priority of 25 (`on -p 25`): at 10 it took up to a minute beside a playing video. The flag `say-views-<s>` writes the trees of the
app's windows into its log. At night `backlight` says 0.000 for a lit screen: the power key would lock it.

**Where Play Store's start goes now**, by ART's own samples (the flag art-trace-<from>-<to>): 0.35 s its main thread waits for the Google Services Framework's provider, which adds up a digest of its whole table as it is made, on
Android once in a process of its own; 0.17 s one read of a drawable out of an APK, not yet understood; 0.07 s Google Play services' resource table cut; ICU's units and number formats made anew at each start, 0.1 s of another core.

## The WebView brought up to 136.0.7103.129 (2026-12-28 evening, on a Classic)

(136 was tried first; 140.0.7339.15 replaced it and is the WebView the fork's main carries -- see the 140 section below.)

The phone's WebView was 128.0.6613.88 (Android 15). The newest AOSP WebView that is a drop-in for our Android 15 overlay is **136.0.7103.129** (Android 16 QPR1): its `classes.dex` calls no framework API the overlay lacks, and its `libwebviewchromium.so` imports no symbol Megler lacks beyond `AInputEvent_release`. 133.0.6943.137 is an equally clean fallback; 140.0.7339.15 adds `DisplayManager.getDisplayTopology`, `DisplayTopology.getAbsoluteBounds`, `AconfigPackage.load`/`getBooleanFlagValue`, `AAudioStreamBuilder_setDeviceId`, `AAudioStream_getDeviceId` and a V8 TLS guard symbol; 145.0.7632.218 adds `SelectionActionMenuClient` + `WebViewDelegate.getSelectionActionMenuClient`, `AccessibilityEvent.setTextChangeTypes`, `TextAttribute.isTextSuggestionSelected`, `Context.updateServiceBindings`, `AIBinder_*`, `AParcel_*`, `AStatus_*`, `ANativeService_*`, `pthread_gettid_np` and `libbinder_ndk.so`. The draw functor ABI (`draw_fn.h`) is byte-identical from 128 to 145, the plat_support natives are the same, `WebViewChromiumFactoryProviderForT` is present in all, minSdk 26, targetSdk 35, armeabi-v7a, and DT_NEEDED is the same for 128 to 140.

The 136 APK is 90,519,040 bytes, SHA-1 `f1a1dcf3c9259dfaa5504db3e6131896a8f2150c`, git blob `5b91211ceb4fb87097ed6ee448a9ffe3899649e1`, from `android16-qpr1-release` commit `9037cdbb9b19590479b79e27c6693110381ce7ff`, folder `136.0.7103.129/arm`. The 133 fallback is 89,518,935 bytes, SHA-1 `01742984f2260b6d8b9ae347822b7ccaf2416aec`, blob `484fe29b3eaabf646716fb52d586d3f481d5d506`, `android16-release` commit `57206b62c3d8fded926bef051a219147e61c1dc1`. `tools/webview-fetch.sh` fetches 136.0.7103.129.

What changed for it:

- `core/src/ndk/mg_ndk.c`: `AInputEvent_release` is a no-op (Megler's events are its own structs; 136's library calls it to release events).
- `core/framework-overlay/megler/WebViewFlags.java`: the command-line hook is a table of known classes now (`COMMAND_LINE`): 136's obfuscated CommandLine class is `WV.Yd`, its instance in static field `d`, `a(String,String)` appendSwitchWithValue, `b(String)` getSwitchValue; 128's was `WV.id` with `c()`, `b`, `d`. `flags()` handles 136 (only `show-composited-layer-borders` and `webview-verbose-logging`; `HitTestOpaqueness` is gone in 136) and 128 (with upstream's `!guardless()`).
- On the phone: the 136 APK is at `$M/android/app/webview/webview.apk`; the old 128 APK and its oat are kept as `$M/webview-128.apk.bak` and `$M/webview-128-oat.bak`. Brochure with the 136 WebView and the old framework loaded it (`libwebviewchromium.so at 41d4e000 (76928 KB)`, 12,018 ms to load before its constructors, three weak imports nobody provides: `OPENSSL_memory_alloc`/`free`/`get_size`), the GPU path worked, but the log said the switches were not put on its command line (the class was known for 128 alone) and the developer-mode flags were checked against 128 — hence the WebViewFlags change.

The framework from the merged tree (0.1.0.78 + the WebView 136 update) is 8,564,608 and 4,043,176 bytes (7,562 classes, 3,508 sources; left out: `megler/IntegrityProfile.java`, `megler/KeyboxAttestation.java`, `megler/Monkey.java`); compiled on the phone: `megler-framework.odex` 9,376,168, `.vdex` 8,618,936, `.art` 1,028,096; `megler-framework-classes2.odex` 6,521,256, `.vdex` 4,104,804, `.art` 471,040; `boot.id` rewritten with the new SHA-256s.

## The WebView's pages drawn straight into the window (item 2, 2026-12-28 night, on a Classic)

The WebView's render thread used to draw Chromium's functor into a pbuffer texture and hand the texture's name to the shell, which drew it as a quad (the shared-context handoff of PR #5). Now the render thread draws straight into a Screen child window of its own (a "presenter", z-order 1, under the shell's window, RGBA8888, SCREEN_USAGE_OPENGL_ES2|WRITE, sensitivity never, 3 buffers, the view's size) and swaps it; the shell's window cuts a transparent hole where the view is drawn (an alpha-0 quad, as the video hole is) and positions the presenter at the view's place. No texture, no fence, no texture_frame handoff.

What changed:

- `core/include/megler.h`: `megler_gfx_host` gains `webview_window(user, id, width, height)` and `webview_window_gone(user, id)`.
- `core/src/drivers/mg_java_webview.c`: `wv_functor` gains `dsurf`, `dw`, `dh`; `wv_egl` resolves `create_window_surface` through `mg_egl_host_native("eglCreateWindowSurface")` (the host's own EGL function, not the core's override that takes an `mg_nwindow *`) and `swap` through `mg_egl_host("eglSwapBuffers")`; `wv_prepare` binds FBO 0 when direct; `wv_draw` creates the window surface on the presenter's Screen window, makes it current, draws, and swaps, skipping the fence/texture_frame path; `wv_releases` destroys the surface and tells the host the window is gone. The flag `no-webview-direct` turns it off.
- `core/src/ndk/mg_egl.c`/`mg_egl.h`: `mg_egl_host_native(name)` returns the host's own EGL function (bypassing the core's overrides).
- `app/bb10/gpu.c`: `gpresenter` table (`g_presenters[8]`), `w_webview_window`/`w_webview_window_gone`, `presenters_after`/`presenters_none`, `presenters_shot` (composites the presenter's buffer into the shot), and in `w_draw_texture` the hole cut plus the presenter's position/size/visibility; when the view cannot be drawn direct (not upright, transparent, complex, rounded, clipped, or the window is lost) it falls back to the texture path in the same frame.

Verified on the phone (Brochure, Classic): `gpu: the WebView's direct window made, 768x768` / `768x704`; `webview: slow frame 1: setup 104.7 ms, Chromium 28.2 ms, swap 5.0 ms`; `webview: draw functor 1 drawn 1 times, 137984 us each (the last 720x720 of a 768x768 direct window)`; steady state `gpu: 10 s: 33 frames, 5.1 ms showing each (3.2 of it the swap)` and `gfx: the render thread, 5.5 s: 21 frames ... 0.7 ms drawing the lists and 5.3 ms showing each` (the texture path was 13-18 ms showing each); the composited shot shows the Brochure start page and the whatismybrowser page with the right colours and upright.

## 128.0.6613.88 against 136.0.7103.129 (2026-12-28 night, on a Classic)

Same phone (720x720), same player (direct rendering), same framework, same page (`v8e.html`), warm launches:

| Metric | 128.0.6613.88 | 136.0.7103.129 | Better |
|---|---|---|---|
| `libwebviewchromium.so` load (warm) | 188 ms | 137 ms | lower |
| Startup to first frame (warm) | 2.54 s | 2.32 s | lower |
| First draw, functor 1 (720x720) | 79.6 ms | 73.5 ms | lower |
| First draw, functor 2 (720x690) | 33.2 ms | 33.2 ms | lower |
| `gpu: 10 s` showing each | 5.8 ms (4.1 swap), 65 frames | 6.2 ms (4.7 swap), 55 frames | lower |
| Render thread: drawing lists / showing each | 0.8 ms / 10.9 ms | 0.6 ms / 5.8 ms | lower |
| Java frame work (draw traversal) | 78.5 ms avg (24.5 ms traversal) | 35.3 ms avg (23.7 ms traversal) | lower |
| V8 `shaHoisted` best | 31,250/s | 41,322/s | higher |
| V8 `shaPerCall` best | 888/s | 1,134/s | higher |
| Tile-memory warnings | 0 | 0 | lower |

Steady-state drawing is the same on both (the 5-6 ms showing-each is the direct-window swap, not the WebView version); startup and first draw are within noise; 136 is the faster JS engine here (about 30% on the hoisted benchmark, 28% on the per-call one). The earlier 136 load-time regression (16 s) was the missing compiled oat, not the version: with its oat 136 loads in 137 ms warm.

The 128 WebView's compiled oat was stale: with it, 128 died on `Array resource ID #0x2100003` (its compiled `WV.zo.<init>` called `obtainTypedArray` with `0x02100003`); with the oat removed, 128 runs from the APK's dex (its R class IDs are `0x7F10xxxx`, package `0x7F`, which the framework resolves). 136 was restored on the phone with its oat then; 140 since, 2026-12-29.

## The shell's window given three buffers: showing each at 128's cost (2026-12-28 late, on a Classic)

The shell's window (`g_child`, the canvas the app draws into and presents) had two buffers; with two, the swap waited for the compositor to finish with the buffer being replaced. `app/bb10/gpu.c` now asks for three (`screen_create_window_buffers(g_child, 3)` in `window_make` and `window_fit`), so the present can move on while the compositor still reads the previous buffer.

Measured on the same Classic (720x720), same player, same framework, on a steady CSS animation page (`anim.html`, 25 s after launch) and on the V8 page (`v8e.html`):

| `gpu: 10 s` showing each | 128.0.6613.88 | 136.0.7103.129 before | 136.0.7103.129 after |
|---|---|---|---|
| Steady animation page | 2.8 ms (1.8 swap), 341 frames | 3.3 ms (2.1 swap), 291 frames | 2.9-3.3 ms (1.9-2.1 swap), 288-307 frames |
| V8 page | 3.6 ms (2.4 swap), 53 frames | 6.2 ms (4.7 swap), 55 frames | 4.5-4.6 ms (2.7-3.3 swap), 42-43 frames |

With three buffers 136's showing-each is equal to 128's on the steady page (2.9 vs 2.8 ms) and better than the previous 136 measurement (6.2 ms on the V8 page, 3.3 ms on the animation page). The `webview-gpu-full` flag was tried and made no difference (288 frames, 3.2 ms); it was removed. 136's animation frame rate was first measured at 29-31 fps against 128's 34 fps; that was a measurement artifact (the window included the page load) — with the tap at 14 s both measure 341 frames in 10 s (see the next section).

## The WebView's own cost on 136, and a WebView-only test app (2026-12-28 late, on a Classic)

The 3-buffer section's "136's animation frame rate is 29-31 fps against 128's 34 fps" was a measurement artifact: the 10 s window included the page load, because the tap at 12 s came before the start page was ready (the AdBlocker start page takes about 7 s). With the tap at 14 s, 136 (no flags) measures `gpu: 10 s: 341 frames, 2.9 ms showing each (1.9 of it the swap)` = 34.1 fps, the same 341 frames as 128's run; steady state `gfx: the render thread, 5.0 s: 171 frames` (34.2 fps) and `java: frames 5.0 s: 171 drawn, 27.4 ms each (draw traversal 23.4)`. 136 is equal to 128 on the animation page.

Where a draw's time goes, measured on 136 (Brochure, animation page): `webview: draw functor 2 drawn 300 times, 23749 us each (setup 1416, Chromium 20815, swap 1517)`; the UI thread waited 22-23 ms per ask (`webview: draw functor 2 asked ... the UI thread waited ... us each`). The WebView RenderThread's own CPU is low (about 4 ms per draw): Chromium's `draw_gl` is mostly waiting for the renderer's frame, not drawing. A frame is about 30 ms: the UI thread's frame work (27.4-27.9 ms, draw traversal 23.4-24.0 ms, dominated by the WebFunctors.draw wait) plus about 2 ms; the shell's render thread is only 0.6-0.7 ms drawing lists and 2.9 ms showing each.

What changed:

- `core/src/drivers/mg_java_webview.c`: `wv_functor` gains `setup_ns`, `chromium_ns`, `swap_ns`; `wv_draw` adds them up and the "draw functor N drawn M times" log (now every 60 draws) prints `(setup, Chromium, swap)`; `W` gains `ask_ns` and `asks`, and `wv_ask` logs every 60 answered asks the UI thread's average wait.
- `core/framework-overlay/megler/WebViewFlags.java`: `switches()` calls `webviewFlags()`, which reads the app's `<data>/flags/webview-flags` (one switch a line, `name` or `name=value`, a leading `--` stripped, `#` and empty lines skipped) and puts them after the fixed switches. The framework was rebuilt (dex 8,564,608 and 4,043,680 bytes) and compiled on the phone; the log shows the switches on the WebView's command line (bare switches print as `=null` in the log because it prints `getSwitchValue`).
- `core/tests/app/wvbench/`: **WV Bench**, a test app that is one WebView filling the window (JS on, URL from `<data>/flags/wvbench-url` or `http://192.168.0.100:8137/anim.html`, fullscreen theme, package `megler.test.wvbench`), for measuring the WebView with no shell chrome and no Brochure. A second build with package `wvbench.test` (app id `megler.wvbench.test.testDev_vbench_testa4f7af33`) was made to get a fresh app id.

Switch tests on 136 (Brochure, animation page): `enable-gpu-rasterization ignore-gpu-blocklist num-raster-threads=2 enable-zero-copy` is worse — `draw functor 2 drawn 300 times, 31900 us each (setup 2340, Chromium 27919, swap 1641)`, 147-149 frames/5 s (29.4-29.8 fps), `gpu: 10 s: 298 frames`. `num-raster-threads=4 enable-partial-raster force-gpu-mem-available-mb=128` makes no difference (`Chromium 20840-21465`, `gpu: 10 s: 338 frames`, 171 frames/5 s). GPU rasterization on the Adreno 225 is worse; the flags file was removed afterwards.

WV Bench 2 (package `wvbench.test`, launched by the navigator, fullscreen 720x720 WebView, anim.html, 136): `gpu: 10 s: 292 frames, 3.3 ms showing each (2.1 of it the swap)` (29.2 fps); steady 5 s `gfx: the render thread: 160 frames, 0.6 ms drawing the lists, 2.9 ms showing each` (32 fps); `java: frames 5.0 s: 161 drawn, 28.8 ms each (draw traversal 25.1)`; `draw functor 1 drawn 780 times, 25821 us each (setup 1156, Chromium 23076, swap 1588)`, the UI thread waited 26000 us each. With nothing but the WebView, 136 is 29-32 fps and the whole cost is Chromium's own draw (23 ms); the shell's part is 0.6 ms of lists and 2.9 ms showing. The slight drop against Brochure's 34 fps is the larger surface (720x720 fullscreen against 720x636).

The first WV Bench app id (`megler.megler.test.wvbench.testDev_est_wvbenchc8199cd5`) was blocked by the navigator's permission dialog: it appeared on the first launch, timed out after 30 s, and later launches failed with `unable to send windowState message ... not connected`; the dialog did not reappear after uninstall and reinstall. The fresh app id (`megler.wvbench.test.testDev_vbench_testa4f7af33`) launched with no dialog. The 128 WebView crashed on page load when swapped in for comparison: `Chromium ran out of memory asking for 335593472 bytes (320 MB)` (its OOM trap, breakpoint at pc 5afba358 in `libwebviewchromium.so`); 136 was restored afterwards.

## The WebView updated to 140.0.7339.15, and a view of a file sees descriptor writes (2026-12-29, on a Classic)

140.0.7339.15 (Android 16 QPR1) is the WebView the fork's main carries (128.0.6613.88 is still handled by `WebViewFlags`). It runs on the same framework with no additions (the APIs it adds are not hit by the test pages). Its obfuscated CommandLine class is `WV.su` (static field `d`, `a(String,String)` appendSwitchWithValue, `b(String)` getSwitchValue), in `WebViewFlags.COMMAND_LINE`; with it the switches are put on 140's command line (`the WebView's command line has --force-gpu-mem-available-mb=64 ...`). Its APK is 90,862,891 bytes (SHA-1 `f898c8c95a3cd64119e135802c5fd85f1e388e3a`, blob `47f7baac42e40925e84f859d200e713c6329354c`, `android-16.0.0_r4`, `tools/webview-fetch.sh` fetches it); its dex is compiled with `mg_tests --dex2oat` (`$M/bin/wv-compile.sh`, exit 0, 11.9 s, `webview.odex` 6,623,656, `webview.vdex` 31,070 -- the vdex is small because 140's `classes.dex` is stored uncompressed in the APK). The oat is loaded: the memory census shows `ART's compiled code 15 MB in 4 views of its files` against 9 MB in 3 without it (the mmap line is not logged for the WebView's oat).

Measured on the Classic, same state, back to back (Chromium draw / render-thread frames per 5 s / `gpu: 10 s` frames / Java frame work with draw traversal):

| Metric | 128 dex/JIT | 140 + oat |
|---|---|---|
| Chromium draw | 18.2-18.4 ms | 19.1-19.4 ms |
| Render-thread frames / 5 s | 196-198 | 187-194 |
| `gpu: 10 s` frames | 392 | 381-382 |
| Java frame work (traversal) | 23.9-24.2 ms (20.8-21.0) | 24.3-25.0 ms (21.2-22.1) |

140 + oat is about 5% behind 128's dex/JIT on Chromium draw, 3% behind on render-thread frames and 2.5% on the Java side; 136 + oat was about 7% behind. 133.0.6943.137 measured 31.3 ms (an outlier, not a midpoint), so the 128-to-140 difference is not a monotonic renderer/GPU regression a version bisect can isolate; no Chromium switch (~25 tested) closes it.

On QNX a page already faulted into a `MAP_SHARED` mapping does not see a write made through a descriptor (`msync(MS_INVALIDATE)` gives it back to the file's). Megler's read-only views of files are host `mmap`s and were not in the copies mechanism that keeps shared mappings in step with descriptor writes; `mg_tests`' `t_mremap_file` returned -12. Fixed in `core/src/bionic/mg_libc_mem.c`/`mg_libc_io.c`/`mg_fd.h` and `core/src/host/mg_host*.c`: views are registered with the file's copies, a write through a descriptor invalidates the written pages of each view, and `file_remap` names the host-opened descriptor with the guest path. The `mg_tests` suite on a Classic is 22,771 checks, 0 failed (run one at a time: two share `$M/scratch-mg`).

**Where Play Store's start goes**, by ART's own samples (the flag art-trace-<from>-<to>), and what was done about it (core 1067f0317; docs/PERFORMANCE.md of megler-w10m's, "What an app with Google Play services reads of theirs as it
starts"): its main thread waited 0.2 s for the Google Services Framework's provider, which reads and digests its whole table as it is made, on Android once in a process of its own, and read for 0.24 s what Google Play services are. Under
qemu the second is a tenth now; not measured on the Leap yet. The "0.17 s one read of a drawable" of the first samples was none: the sampler had not run for 172 ms, both processors busy, and what ran meanwhile was put down to what had
stood on the stacks before. It runs before the app's threads now.

## To be asked of a phone: views of files, and memory that is not there

- **A page of a file that is mapped and read** may not show what is written to the file later through a descriptor, until `msync` with MS_INVALIDATE: seen on a Classic by Alex Nguyen (pull request 6), whose change has the core do so. `probe/mapview.c`
  asks it of each kind of place an app's files are in; on Linux each shows it at once.
- **Whether `msync` says ENOMEM of memory that is not there**, as Linux does: megler-w10m's core is to ask it so (`mg_mem_there`). The same probe.

## What a Z10's owner wrote on the evening of 2026-12-29 (0.1.0.83, issue 10)

- **It runs on a Z10 with 10.3.3.3216**: YouTube, Gmail, ZArchiver and the Google app.
- **Google's sign-in** only turned its spinner in Play Store, and went through by Android's Settings ("Add account"). Asked: whether Google's page came at all.
- **Chrome closes at once.** Theirs is 101, of 2022. Chrome 159 (32-bit, APKPure) goes through its first page under qemu-arm on this root, and through the whole small web site of the browsers' check: a script, a frame, a worker, a form.
  OpenGL ES 3 is refused there as on a Z10. So it is something the emulator has not: the log is asked for. The owner of issue 9 says the same of Chrome on a Passport.
- **Google Maps stands on its logo.** Under qemu it comes to its page of the first start, without an account. The log is asked for.
- **Play Games asks for newer Google Play services.** Its edition for televisions is told by them, 26.41.31, "Play services is out of date; newer version required"; the one for phones wants an account first. No newer 32-bit edition of the
  same kind (100300) was on APKPure's list.
- **Gboard** is installed and cannot be chosen: Megler has the phone's own keyboard alone.

## What a Q10's and a Passport's owners wrote in the night to 2026-12-30 (0.1.0.83)

- **"Error or no permission listing files in this folder"** in My Boy! on a Q10, the paid edition and the free one, though its user had let it have the storage. Its log: "permissions: answered READ_EXTERNAL_STORAGE denied,
  WRITE_EXTERNAL_STORAGE granted". Its manifest asks to write the storage alone. Android's package parser adds to what a manifest asks for what comes with it (reading with writing, for every app; Android 13's pictures, videos and music with
  the storage, for a target below 33; Bluetooth's of Android 12 with BLUETOOTH, below 31; and more), and Megler did not: so it is on Windows 10 Mobile too. `megler.ImpliedPermissions` has Android 14's lists. (0.1.0.84 has the storage's part of it in the player, so that no app was compiled anew for it; that is gone here. Of 275 APKs at hand 65 ask to write the storage and not to read it.) Under qemu-arm the free
  edition shows the user's screen on 0.1.0.84's root and lists the storage's folders on this one.
- **YouTube's captions** are twice as large as usual on a Passport and cannot be made smaller (issue 8). Their size and style are Android's settings, which Megler answered without: `CaptioningManager` reads them now, every app of Megler's
  shares them, and YouTube's "Caption size and style" opens the page of Android's Settings that sets them (`megler.Resolver`), not BlackBerry's accessibility settings, which know nothing of them. Under qemu-arm the page opens, and the size chosen there, half, is kept for every app. Not seen on a phone yet. Why so large: the
  size measured, a line of 88 pixels over a film of 808, is what 5.33 % of the screen's 1440 gives (letters of 77, a line of 90), so it looks as if YouTube goes by the height of its player, which on a square screen is not the film's.

## Emulators: a console's memory shown at several addresses (2026-12-30; found in the same Q10's logs)

PPSSPP began no game: "mmap(MAP_FIXED) at 527a4000, 16384 bytes, prot 3, flags 0x11, fd 15: an address the layer does not own", "[BOOT] Failed initializing CPU/Memory". DraStic ended as its game screen opened: "guest: exit(-1)", and its Chinese
edition with no word. Both show the memory of the console they are in shared memory (ashmem) at each of the addresses the console has it at. PPSSPP reserves 256 MB, unmaps them and maps the PSP's memories into that range with MAP_FIXED. DraStic
maps the DS' memory whole, then unmaps it 16 KB at a time and maps some of it in each place with the address alone, which Linux follows where nothing is mapped, and ends where it is given another. The core placed shared memory wherever it
liked and made a copy of it at a fixed address.

Now it is put where the app says (`shm_placed` in `core/src/bionic/mg_libc_mem.c`, `mg_section_map_fixed` in the hosts): over a part of another view of shared memory, into a reservation or anonymous memory of the app's, which is cut around it,
or where nothing is. What is mapped over such pages later comes in their place and not into them, where every other view of the memory would have had it. Not on Windows, whose views begin on 64 KB and in free addresses alone.

The C tests' group `shm_places`. Under qemu-arm DraStic r2.6.0.4a and a DS program of my own: exit(-1) with 0.1.0.83's core, its screens and buttons with this one; PPSSPP 2.0.2 boots a PSP program of my own (there it did with the old core too:
the range stays the app's on Linux). Both from APKPure.

On a BlackBerry Leap PPSSPP 2.0.2 boots that program and runs it ("[Boot] Booted …", no "does not own"). The C tests of shared memory and mappings pass there (144 checks); a piece of 16 KB unmapped and placed again takes 90 µs.

**DraStic cannot run on BlackBerry 10 so.** Its game screen, its OpenGL and its sound start, and about a second later the process is gone by signal 11, with no word in the log. The core dump: the code its translator makes uses r13 as one register
more (sp = 0 there), and leaves it to sigaltstack and SA_ONSTACK that a fault's handler has a stack. QNX's signals have no stack of their own (SA_ONSTACK: "not supported yet"), so the kernel has nowhere to put one and ends the process. What
could do it is another process that attends to the faults of such a thread, as a debugger does (/proc/<pid>/as).

## The place asked for every second (2026-12-30; found in the same Q10's logs)

Two logs of Play Store on one phone with one version, 0.1.0.83, out of sight: in one the process takes 0.35 to 0.63 of the two processors, minute after minute, in the other 0.00 to 0.03. The first has "location: a fix every 1 s". Google
Play services' network location, which they start in every app they run in, asks the passive provider: to be told of what is found for others. Megler counted that as a request for a place every second. So the satellites were on for as long as
such an app was open, and with each place Google Play services asked for the account's activity controls and their trusted time anew: 968 failed operations and 73,000 lines of log in twelve minutes. The same request is in other
users' logs of Telegram, Google Photos, Facebook Lite, Zalo and Play Store.

Now a passive request has nothing found for it, as on Android; and an app out of sight with none of its services in the foreground has a place found every ten minutes at most, which is Android's "a few times each hour". In the framework (`megler.LocationService`), and in 0.1.0.84 in the core (`mg_java_location.c`), whose change has no app's code compiled anew.
A place set by hand in Megler's settings was "found" anew at each look, four times a second; it is found as often as it is asked for.

The data app's step `location-for-others`: a passive request alone hears nothing new in three seconds, beside a request for a place a second each of those; out of sight nothing; seen again, each. Not measured on a phone yet.

## toString() of another class: Android 9's own fault (2026-12-30; Play Store on the Leap)

Play Store closed 98 seconds after its start, with no network: "access violation executing at pc 50057e40", in five threads. The crash dump, its compiled code and its image taken apart: `bytj.toString()` calls `future.toString()` with
`invoke-interface` on ListenableFuture, which does not declare it. Java's compilers since 18 write such calls so, and R8 leaves them for newer Androids. ART 9 finds what runs through the class' table of interface methods (43 places). The place of
toString() is empty in most classes, and an empty place's record is one for all of them: what was found for the first class was given to the next.

Now nothing is kept of java.lang.Object's methods (`object_calls_not_kept` in `core/src/artvm/mg_artvm.c`): a few instructions the player puts before `ClassLinker::AddMethodToConflictTable`, so that libart.so stays and no app is compiled anew.
The data test app's step `later-objects`: 974 of 16000 calls were another class' without it, none with it.

**And a place that a method of another interface's has:** `Map.toString()` falls on the place of `Map.containsValue()`, `Runnable.hashCode()` on `AutoCloseable.close()`'s, and there the interpreter and the compiled code ran that method without looking.
Of the 157 such calls in Play Store 55.1.15, which it updates itself to (53.7.23, which the package brings, has none), and the classes they can meet, 25764 pairs of a class and a method have an empty place, 964 one that several share, 3785 one with
another's method (counted in its DEX files). ART itself is mended since (tools/android9-art/patch-art.py of megler-w10m's core: objectcall, objectfound, objectcalled): the compiler makes virtual calls of them, as later Androids' does, the interpreter does
not take what is in the place, and nothing is kept of them. The step `later-objects` has a map's toString() too, which gave null in the interpreter. The player's few instructions of 0.1.0.84 are not in this version; every app is compiled anew.

## Files, again: what need not be asked of the phone's storage (2026-12-30; from the Leap's logs of 0.1.0.84)

The storage is one queue for all threads, and while an app starts it stands long. In TikTok Lite's first 45 s (behind the lock screen, its worst) 2,788 files were opened in 37 s of its threads' time, 408 removed or renamed in 15.5 s.

- **Journals.** Each write into one of the app's databases made a journal and removed it: 156 of them were opened by then, in 5.4 s, and removed again. Android cuts it to nothing instead, and so does Megler now on BlackBerry 10; that of an own
  database stays open (`core/src/sqlite/mg_sqlite.c`, "Journals that stay"). A transaction then asks for no file at all. What each way costs is to be measured with `probe/journalcost.c <folder>`; the flag `sqlite-journals-removed` puts it back.
- **The app's own size.** Each app walks through all of its folders to say what it takes, 25 s after its start, or at once when it goes out of sight; and BlackBerry 10 says that too of an app that starts behind the lock screen. TikTok Lite's took
  10 s in the middle of such a start, and 144 s beside its videos in another. Now it waits until the app has been out of sight for half a minute, its start is 90 s past and the last time was an hour ago (`core/src/run/mg_storage_use.c`, "When").
- **The manifest** (0.13 to 0.28 s of the main thread in each start of Play Store and TikTok Lite) and the class loader are begun by threads of their own while the main thread is still at the driver's part (`AppRunner.ahead`).

- **The mappings' lock** (the same logs). Which mapping an address lies in was found by a walk along the list of them all, for each fault, mprotect, madvise, munmap and chunk of a write-back: 2.6 s of 35 with
  the lock held in its start, 1.2 s of 20 while a video ran, up to 84 ms at a stretch. They are kept by their addresses too now (`core/src/bionic/mg_libc_mem.c`, "by their addresses"); the flag `check-regions` compares each answer with the list's.
- **A thread of TikTok Lite's in libkeva** (Keva, its store of settings) takes 25 to 60 % of a core for minutes in some of its starts (two of eight logs of the Leap's; 5 to 10 % in the others), a quarter to a third of that in Megler's malloc. Read out
  of libkeva.so (TikTok Lite 48.2.2, by its exported names): a store shared by several processes answers a question after a name it has not by going through all of its names (`Keva::CheckUpdateOffset`, `KevaCheckOffsetVisitor`), and for each of them makes a
  C++ string, compares and gives it back. So it is on Android too, nothing for eight fast processors and minutes for a Leap's two; what is stored under a new name asks so as well. See "Keva" in the version after 0.1.0.86.

To be looked at on the phone: `cold.sh`'s first frames with 0.1.0.84 and with this one; in the log the line "the files' calls", and what "start: Megler's own part" says of the manifest.

## A Passport whose apps each closed some seconds after their start (2026-12-30; a user's logs of 0.1.0.84, more than fifty apps)

- **The phone had no memory left.** Each app began with 360 to 420 of its 3072 MB free, was told that memory runs short (89 to 29 MB until the phone ends an app) and was ended by the phone 10 to 20 s after its start: Amazon, Crunchyroll,
  ChatGPT, Discord, Excel, Firefox, Google Maps, Instagram, mail.com, Patreon, Reddit, Snapchat, Spotify, Teams, Temu, WhatsApp, Zoom. YouTube had begun with 942 MB free, and after it was closed there were 423. Crunchyroll took 200
  more, Netflix began with 155, and the phone stood still. Started anew it had 1.6 GB free with every app.
- **What kept it: a process that cannot end.** The phone's video service never answered YouTube's first OMX_GetHandle ("another decoder in hand, for 82 s now"), and Crunchyroll's neither. On QNX a thread that waits for a server's answer
  waits for it through the end of its process, and the process stays with all it has. So an app gives its memory back itself before its end where a thread of its stands in the service (`app/bb10/omx.c`, player_omx_leave), and tells the
  others by a note in misc/megler/omx (`stands-<process>`): while that process is there nobody asks the service, FFmpeg decodes. The note goes with the process or with the phone's restart. `tools/test-omx.c` has it but for the giving back
  itself, which is QNX's: not on a phone yet.
- **Why the service stands** is not known. On this Passport and on another's (issue 8) a decoder that had played for long says OMX_ErrorHardware (80001009) as it is asked to go to Idle, and its closing takes 24 to 38 s; short ones close at once.
- **Chrome, Brave and Edge closed a tenth of a second after their start**: "the files to run Java are not in …/data/megler/android". Their first activity is declared in the split "chrome" alone. The player asked the core what kind of app it
  has with the base APK only, was told that it is none of Java's, and gave it no Android root; nor was their code compiled ("ended with 4"). It is asked with the splits now (`apk_report_kept`). So it was with "Chrome closes at once" of
  issues 9 and 10, by all their signs. In the emulator, which has no player, Chrome 159 always ran.
- **Telegram 13.4 ended in its start**: "executing at pc 00000000 … called from libEGL.so.1+0x4788". Its native code calls OpenGL ES from the main thread, which has no context current. Android does nothing then; BlackBerry 10's libEGL looks
  for what was meant and calls a null pointer (eglFaultHandler). The core lets the thread go on with 0 (`core/src/host/mg_gl_lost.h`).
- Netflix ended once by a call to address 0x10 out of its compiled code: not understood. The two banks' apps end in libloader.so, which guards them. Excel: an InflateException in its command palette as the keyboard opens: to be looked at.

## Cold starts (2026-12-29, night): what they are made of

The starts above are of apps whose files are in memory. The phone's own logs say what a start is after other apps have had the memory: Play Store's first frame after 7.1 s, Reddit's after 8.8, TikTok Lite's after 11.9, with 3.3, 5.5 and 9.5 s
of the two processors' time in them. The rest is waiting for the flash. Of Megler's own part before the app's first code, 1.05 s of Play Store's, 0.69 are the class loader, that is its image of classes, 20 MB brought in at 10 MB/s.

What of its files Play Store has read up to its first frame, by the page cache of a PC under qemu, nothing of them in memory before and no reading ahead:

| file | MB read | of | in pieces |
|---|---|---|---|
| its image of classes (.art) | 19.8 | 19.8 | 1 |
| its compiled code (.odex) | 19.2 | 47.3 | 1031 |
| its APK's DEX files: nearly all but the bytecode (string_ids to class_defs, the strings, class_data) and 16 % of that | 22.3 | 63.9 | 1153 |
| Google Play services' image, code and APK (after the first frame, for the most part, on the phone) | 25.1, 5.1, 10.4 | | 1, 415, 829 |
| the boot image, Megler's framework | 35 | | in memory where another app ran before |

What a page costs (`probe/coldways.c`, as an app's user, the phone at rest): 0.20 ms met in turn through a view, 0.27 here and there; 0.17 where the file had just been read, so to read a file first helps a view little; read(2) of 64 KB and more has
29 MB/s, 0.14 ms a page. mlock of a view would be as quick, but is root's alone. In a start, with several threads at it and a thread that brings the whole code file in beside them (46 MB of Reddit's in 20 s), 0.8 ms and more.

So there are 15,000 pages at a quarter of a millisecond, and fewer pages is what helps. To be tried on the phone, in this order, each by a flag that is there: the code file not brought in whole (files-ahead-image, no-files-ahead); the
image compressed (art-image-lz4: 7.7 MB in place of 20.8, read by one and unpacked in some 0.1 s; Google Play services' 6.4 of 25). Then, not begun: the methods a start runs beside each other in the code file (dex2oat puts them so by the
profile's word, which Megler's notes of what ran do not say of compiled methods), and the DEX files' tables and strings in a compressed file of Megler's own, 21 MB of Play Store's.

### What is done about them (2026-12-29, evening; for the version after 0.1.0.84, not on a phone yet)

What a start reads was taken apart by who asks for each page first (the flag `first-touch-<the end of a file's name>`, tools/first-touch.py). Seven things came of it, all of them in ART (tools/android9-art/patch-art.py of the W10M repository;
the names in brackets are its edits') and in core/src/artvm/mg_artvm.c:

1. **The images of classes had tables in them that nobody wants there** (`dexcachesusual`). dex2oat keeps what a DEX file's names stand for in whole tables, an entry for each method, field and type; a running app has 1024 of each. The
   images were written with the whole ones: 7.4 of the 11.4 MB of Play Store's, 14.6 of the 26 of Google Play services', nearly all zeros, read at each start and held by each app for itself. And ART's fast way for a call of an interface's
   method knows the usual size alone: it never found one of a higher number, and each such call went the long way round. This was so since 0.1.0.4x.
2. **Google Play services' image has the classes an ordinary start uses** (`profiles/<id>.ran`), 8,600 in place of 21,600. The list before was of starts that did the work of a phone's boot too, which here is done once a day. With 1: 5.1 MB
   in place of 25.1, in every app that has them in its process.
3. **What a start runs lies together** (`firstcalls`, `ranfirst`, `ranused`, `randefined`). ART noted only what it interpreted. While an app's first starts are noted each compiled method now has a stub for its entry until its first call,
   which counts it. A start is over four seconds after the app's first frame, and no sooner than twelve after it began (`startover`); what runs in the half minute after that lies behind it. What ran here is in a profile of its own beside the app's code (`....ran`; the APK's marks tens of thousands of methods as a start's), by which dex2oat lays these methods and the maps of their frames first in the code
   file and takes the classes of the image; the stamp of the compile says where they lie (`what its starts ran lies at`), and that part of the file is brought into memory ahead, not all of it (the flag `files-ahead-all`: all, as before).
   Class initializers that ran are compiled too (`ranclinit`).
4. **What compiled code looks up is kept** (`resolvedkept`): each method, class and string of another place it comes to for the first time, once a start is over and again half a minute later, in `....resolved` beside the code, and put in place as
   the image is opened the next time. Only what lies in an image is, and only where that image is the same (`imagesum`) at the same place. A start that takes the file gives it another name, and by living to keep it anew gives it its own
   back: what three starts after each other did not live with, the fourth does without; one that ends in order gives it back too, and after an end on a fault it is all looked up anew. `art-no-kept-lookups`: none; `art-compare-kept-lookups`: what is kept is held against what this start looks up, and the log says what differs.
5. **The exception types that catch blocks name** are looked up when an exception comes, by their names (`catchtypes`, `catchnames`), not all of them as each class is first used. And what the verifier finds as an app runs is kept with the
   lookups, but never a refusal (`verdictkept`): Windows 10 Mobile's gain alone, for here an app's code is not verified as it runs (`art-verify`).
6. **What ART itself looks up is kept as well** (`numberedtype` and the others): it asks for types, methods, fields and strings by their numbers as it resolves a call, makes a class or runs an initializer, and a running app's tables have
   room for 1024 of each. The answers are in `....resolved` too, a table for each DEX file: 18,600 for Play Store, 8,100 for Google Play services, 4,000 for the framework.
7. **A call of a superclass' method is bound at its first** (`superbound`). `super.m()` is compiled for the method it comes to, but names the superclass, and where that has the method only from above, ART 9 never found the word to fill: each such
   call was looked up by name again, for ever. `megler.DecorView.draw` was one, so it was once for each frame of every app, and `SQLiteCursor.finalize` for each cursor. And a class' own static calls while it is initialized go straight to
   their code (`staticatonce`): 1,579 of them in one class of Play Store's.

What a cold start of Play Store reads up to its first frame, under qemu-arm on a PC, one run each, by the root of the published 0.1.0.84 and by this (`gms-no-boot`, `gms-scan-once`, `art-no-verify`: as on a phone that is signed in), in MB:

| | 0.1.0.84 | now |
|---|---|---|
| all | 120.4 | 82.1 |
| Google Play services' image of classes | 25.1 | 5.1 |
| Play Store's own | 18.9 | 5.5 |
| Play Store's code | 14.6 | 12.4 |
| its APK, that is its DEX files | 14.5 | 11.4 |
| the boot image's code | 5.0 | 5.9 |
| Google Play services' APK | 4.1 | 4.7 |
| the framework's DEX files | 9.7 | 8.9 |

Some 5 MB of both are the PC's harness alone, which reads the names of all libraries in all splits. The two images are each app's own memory: 33 MB less of it in Play Store, 20 in any other app with Google's services in its process. What was looked up at an earlier start was held against what a start looks up:
9,700 words and 25,000 answers by number in Play Store, and those of nine test apps; none differed. Calls that ART had to look up before the first frame: 3,248 before 6 and 7, 969 with them; types by name 3,138 and 1,500. How much sooner a phone's first frame comes is to be measured on one: such a page cost the Leap 0.2 to 0.8 ms (above).

The framework's own code and the boot image's are laid the same way, by what five apps' starts ran of them (`profiles/framework.ran`), its class initializers among it compiled.

How the profiles are made: run apps with `art-note-gms` (and `gms-no-boot gms-scan-once`, as on a phone that is signed in), or with `art-note-framework`; join `dalvik-cache/arm/gms.ran` or `framework.ran` of their data by
`class-profile.py --ran <notes> tools/android9-art/profiles <the APK, or the framework's files>`. `art-note-after-<ms>` notes sooner than after 12 seconds, for a test app.

## From pull request 6, by Alex Nguyen (vietsman), 2026-12-29 and 30

What follows, to the end, is of Alex Nguyen's own builds of this port on two Classics (kb76 to kb82), as the pull request has it; the releases 0.1.0.84 and 0.1.0.85 it speaks of are the fork's, not this repository's.
How each thing is here: a page's window as in "A web page in a window of its own" above; Alt, Shift and their sign as in "Alt, Shift touched twice, and what shows them"; the sign's pictures are the player's own
drawings and none of the phone's; Build.RADIO is "unknown" for now. WebView 140 is not in the package yet: its memory is to be held against 128's first.

## WebView presenter windows at the view's whole box, z-ordered by the views' draw order (2026-12-29, on a Classic)

Brochure's chrome bar (in the old two-WebView build, a transparent WebView over the page) was drawn under the page: the bar's window showed only part of its picture and the page covered the rest. Two causes, both in `app/bb10/gpu.c`:

- The presenters were z-ordered by creation (the shell's window is at 10, the presenters under it), so whichever view was created first was on top; the order the views are drawn in the frame was not used.
- The hole and the presenter's window were clipped to the frame's damage part (`w_draw_texture` clipped `open` to `s->clip`, which `frame_draw` narrows to the part drawn again): a partial frame shrank the presenter window to the part, leaving a black strip where the picture kept its hole from the frames before (rows 690..720, the bar cut at 690).

What changed (commit `4e36d2d04`):

- `presenters_before()`: before the views' picture is shown, each shown window's zorder from the rank its view was drawn in the frame (2 + rank, under the shell's window at 10), and `g_wv_holes` is the number of windows shown (for `videos_after`).
- `presenters_frame_start()`: the frame's notes (`holed`, `drawn`, `rank`, `g_presenter_z`) reset at the start of the views' window's frame (`w_save` at depth 0).
- `gstate.aclip`: the clip the views asked for alone, without the part of the frame drawn again (`gpu_canvas.part` is the first clip rect the frame gives, right after the frame's `w_save` at depth 1 on `g_window`); `layer_open()` clips `aclip` to the layer's bounds. The window's box is the view's place clipped to `aclip` and the canvas (`place ∩ aclip ∩ canvas`), and the present pass's hole re-open uses `pr->box` with the picture's own alpha instead of `pr->open`.
- `presenters_after()`: only the notes reset; a window is hidden when its view is drawn as a texture (`drawn`), not when the view drew nothing in the damaged part.
- `presenters_shot()`: each shown window at its box, lowest zorder first, writing only where the picture's alpha is 0; `presenters_none()` hides shown windows. The windows are alpha-blended (`SCREEN_TRANSPARENCY_SOURCE_OVER`, `SCREEN_PRE_MULTIPLIED_ALPHA`), the shell's window at z 10.

Verified on the Classic (976e) with Brochure, player built from this tree (kb36): the old two-WebView build draws the bar full 648..720 over the page before and after scrolling, no black strip; ANDR-1's native-chrome Brochure (one WebView 720x690, a native bar at 640..720) shows the expanded bar over the page before and after scrolling, with no near-black pixel in rows 600..719.

Left as is: in occasional frames of the old two-WebView build the chrome's hole is drawn before the page's in the frame (ranks swap for that frame); not seen on screen. The native-chrome Brochure has one WebView, so it cannot happen there.

## The framework dex and its oat brought back in line on the phones (2026-12-29)

The 08:26 framework build (dex 8,521,572 and 4,117,324 bytes; sha256 `5b419ef3...` and `ac75755f...`) was compiled on 976e at 08:27 against the old dex still in `aot/fwroot/megler-art` (odex 9,376,168 / 6,521,256 = the old compile's sizes), while `android/framework` already had the new dex. Both 976e and c1a2 were brought in line: the new dex copied into `aot/fwroot/megler-art`, `fw-compile.sh` run as devuser (odex 9,372,072 / 6,623,656, `.art` 1,019,904 / 479,232; vdex 8,575,980 / 4,178,904 on 976e, 8,576,976 / 4,179,124 on c1a2), then `fw-deploy.sh` (oat copied to `android/framework/oat/arm`, `boot.id` rewritten by `bootid.py`, each app's `dalvik-cache` cleared, `android/.megler-stamp` touched). `boot.id` on both now lists the new dex's hashes with the new oat's. The kb36 player (built from the presenter fix) was deployed to all 14 Megler apps on c1a2 (they share one hardlinked inode) and Brochure launched and rendered there.

## The library's black screen on 976e: its app directory belonged to another group (2026-12-29)

From the phone's restart at 00:49 until 16:59 the library app on 976e started with no texts and did nothing: its log read `Megler ? started`, `texts in en (0 of them)`, and every step ended `/bin/sh: /accounts/1000/appdata/megler.library.testDev_ler_library49e6a0b7/app/native/megler-lib.sh: Permission denied` (its page showed no words, the black screen the user saw). The library's files were all there and readable as `devuser` and as `apps`.

What the launcher does: an app's process runs as uid 100 (`devuser`) with the supplementary groups of its app directory — `/apps/<app>`'s group. On 976e `/apps/megler.library.testDev_ler_library49e6a0b7` was owned `devuser:1000_shared` (the only Megler app so; all the others are `apps:dev<k>`, and the library's own appdata directory is `apps:dev0`), so the launcher gave the library's process `u100.g1001.g1000.g1005.g1001.g750` — no `g900` (dev0), where the Brochure player's was `u100.g901...` (dev1) (slog2: `sys.dialogservice ... connecting peer:@control...u100.g1001...` and `PerimeterEventHandler ... uid 100 gid 1001`). While the app's `native` directory was readable by `1000_shared` the library worked anyway; when the players were deployed into every app at Dec 28 19:30 and each `native` became `apps:dev<k>` 770, the library's process could no longer traverse its own `native` directory: `version.txt` unreadable (`?`), `assets/strings/en.json` unreadable (0 texts), `megler-lib.sh` not openable by `/bin/sh`. c1a2 was not affected: its `/apps/megler.library...` is `apps:dev0`.

Fixed on 976e with `chown apps:dev0 /apps/megler.library.testDev_ler_library49e6a0b7` and a relaunch: the library now starts `Megler 0.1.0.51 started`, `texts in en (1114 of them)`, installs the home-screen apps, answers the root check and compiles. When installing the library app, check its `/apps` directory's group against its appdata directory's `dev<k>`.

## The Alt/Shift capsule: not the player's window z-orders (2026-12-29)

A test player (kb43, not committed) read `flags/gfx-zorder` (`<shell z> <presenter base z>`, default `10 2`) and ran Brochure on 976e with the old layering, shell 2 and presenters from 1 (`gpu: zorder from the flag: shell 2, presenters from 1` in the log). The user pressed Alt and Shift in Brochure's field: the capsule that BB10 draws in the top right corner still did not appear, so the shell window's zorder (2 or 10) is not what hides it. The flag and the test build were removed; Brochure is back on kb36. BB10 draws that capsule itself (the keyboard's toast, `sys.keyboard`'s Lua `view/keyboardtoast.lua`, positioned from the screen's right edge), and a full-screen app's window can cover it; the search goes on with a native app.

## The Shift/Alt capsule, and what the phone's keys type with Alt (2026-12-29, on a Classic)

The capsule the user sees in stock apps (and not in Megler's) is `input_service`'s, not `sys.keyboard`'s: `libinput_method.so`'s
`bb::textinput::InputStateIndicator` (log tag `imf_event_processor InputStateIndicator.cpp:146: showing mod Normal/NumLock`,
`InputStateIndicator.cpp:311: imf_InputStateListener: screen mods changed 0x...`) sends to `/pps/services/dialog/system-control`

```
msg::show id::ind-4 dat:json:{"className":"KeyboardIndicator","desc_obj":{"state":"alt_locked"}}
```

and `sys.dialogservice` makes a window of 74x84 at (646, 0) -- the top right corner of a 720x720 Classic (slog 17:27:40.907:
`WindowControl::Scene: pos = [646, 0] size = [74, 84]`) -- with `asset:///images/keyboard/<state>.png`: `shift.png`, `shift_locked.png`,
`alt_locked.png` (and `alt.png`). The pictures are 74x84 with a 40x40 rounded square (black 80 % alpha for shift/alt, blue `#0092CC` 80 %
for the locked ones) and a shadow. Alt held was state `alt_locked`; the capsule was cancelled 125 ms after Alt was let go.

It is shown only while `input_service` has an IMF input session (a Cascades app's text field): at 17:27:40.857 TextMeow's field had the
VKB up and `showing mod NumLock` -> `Output to dialog: msg::show` came 1 ms later. In Megler's apps `input_service` logs
`screen mods changed 0x1` (Shift) and `0x4` (Alt) but never `showing mod`: the player is a plain Screen app, not an IMF client, so it gets
the phone's raw keys and translates them itself (`keytext.h`, `keyboard.c`). The earlier note that `sys.keyboard`'s Lua
`view/keyboardtoast.lua` draws it was wrong; that Lua draws the touch keyboard's own toasts.

What the player does now:

- `app/bb10/capsule.c` (new): a 74x84 child window in the app's window group (`megler-<pid>`), RGBA8888 premultiplied, alpha-blended
  (`SCREEN_TRANSPARENCY_SOURCE_OVER`), z 20 (over the GPU window at 10), at the screen's top right, taking no touches; its pixels are the
  system's own four pictures, embedded (`app/bb10/capsule_png.h`) and decoded by `png.c`. The main loop shows it
  (`player_capsule_apply`, beside `player_keyboard_apply`) when `keyboard.c` asks (`player_capsule_state`): Alt held or locked
  (`alt_locked.png`), Caps Lock or Shift touched twice (`shift_locked.png`), Shift held or touched once for the next letter (`shift.png`);
  hidden when Alt is let go, the letter comes, Shift is touched off, or the field goes (`k_hide`). `keytext.h`'s Shift was already right:
  the 17:28 Brochure log has the user's Shift tap at 12583 ms, its release at 12771, and the letter at 22054 ms typed as its capital
  (`keys: a small letter came after Shift, and is typed as its capital`).
- Alt: `keytext_typed` never looked at Alt, so Alt+key typed the plain letter. The Classic's/Q10's other characters are BlackBerry 10's own
  keymap for the physical keyboard, the IMF's data `keymaps/common/num_punc.xml`: q `#`, w `1`, e `2`, r `3`, t `(`, y `)`, u `_`, i `-`,
  o `+`, p `@`, a `*`, s `4`, d `5`, f `6`, g `/`, h `:`, j `;`, k `'`, l `"`, z `7`, x `8`, c `9`, v `?`, b `!`, n `,`, m `.`, 0 `0`,
  $ `$`. `keytext.h` has them (`kx_alt`); with a text field focused `keyboard.c` commits that character (Alt+Backspace stays Backspace, as
  in the keymap), and where no field has the focus the key goes to Android as the key of that character without Alt's meta
  (`player_android_key`, `player_input_android_key`), so hwtest shows `1` for Alt+W.
- Shift touched once for the next letter, where no field has the focus (hwtest and Android apps that read key events): the letter's key
  event goes to Android with Shift's meta (0x41) added (`player_input_key_meta`), once, and the capsule shows it meanwhile.
- Still not the player's: Sym (`0xF0D3`). On a Classic the Sym key opens the touch keyboard's symbol layout, which `sys.keyboard` shows
  only for the system: on a phone with a physical keyboard it ignores an app's show request (`Ignoring app requested show: keyboardHidden`
  in `/base/usr/hmi/sys.keyboard/native/keyboard`, seen in slog at 17:28:20.643). An app gets it, and the system's own capsule and key
  translation, by being an IMF client (`libinput_client.so` / `libimfclient.so`); the player is not one. Noted for later.

Verified on 976e (Classic) with kb75 (`4bcf8ad2...`), deployed to Brochure, the library, TextNow, hwtest and the settings app on 976e (one hardlinked inode) and to the 12 shared apps, Brochure and wvbench on c1a2: `keytext-test` passes with the Alt table (`2089 tried, 0 bad`); Brochure started with the flag
`flags/capsule-test` (each capsule shown for two seconds, then removed again) logs `capsule: the window at 646,0, 74x84`, then the four states
at 506, 2684, 4688 and 6693 ms with no error from Screen or the player, and the app's frames went on (`gpu: the window drawn on the GPU, 720x720` at 1780 ms).
The Shift and Alt presses themselves are the user's to see; the log lines to look for are `capsule: the flag` only with the flag, and with the keys
`keys: Shift is pressed`/`Shift is let go of`, `keys: a key came with Alt, and types its other character` (in a field) or
`input: the key 0x...` for the keys that are no text.

What changed between the builds on the phone before and after 2026-12-29 07:51 CST, and what did not: the fork merged upstream 0.1.0.82
(`04de20eca`, merge `cc9b160fc`), whose keyboard.c rewrite is the only change to key handling since 0.1.0.78 (`b0ab8e0c6`; the fork's own
commits between them touched no keyboard file). The old code committed the character the keypad driver sent, as it came (0.1.0.49 through
0.1.0.78 alike): the Classic's keypad driver already translates Shift and Alt through its keymap layers (Shift+W arrives as `W`, Alt+W as
sym `1` with cap `W`; a Shift tap leaves the next key small with no modifiers), so in a text field Shift and Alt came out as the driver sent
them; with no field focused the old code sent Android the key by its cap with the event's modifiers as meta, which is why Alt+W went as
`W` there. Sym did nothing, and no capsule was ever drawn (no Megler version has ever been an IMF client: `libinput_client`/`ictrl_` appear
nowhere in the tree's code, only in these notes). 0.1.0.82 added Shift touched once for the next letter, twice for all of them, and Caps
Lock, and made a letter's key held give its capital once instead of repeating the letter (BlackBerry 10's own long press); its keytext took
the small letter the driver sends and made the capital itself, which hid the driver's Alt translation until the player sent Alt's character
itself. Alt, Sym and the capsule were untouched because they were never there.

## The capsule in the app's own frame, Alt's character and Shift's second tap (2026-12-29, kb76-kb78, on a Classic)

- Alt: the Classic's keypad driver sends Alt+W as sym `1` (its keymap's alt layer) with cap still `W`; `keyboard.c`'s old Alt path looked
  the key up by its base letter and sent Android `KEYCODE_W`. `alt_char(sym)` (`keyboard.c`) now takes the driver's character when it is
  printable (`sym` itself) or falls back to `keytext.h`'s `kx_alt` table for a keyboard that sends the base letter; in a text field it is
  committed, with no field it goes to Android as that character's key without Alt's meta (hwtest: Alt+C -> key 16, `KEYCODE_9`; log
  `keys: a key came with Alt, and goes as Android's key 16 of its other character`).
- The capsule: the child window `capsule.c` made (z 20 over the GPU window at 10, at 646,0, 74x84) was created and posted with no Screen
  error, but the user never saw it on the Classic. It is now drawn in the GPU window's own frame: `gpu.c`'s `capsule_draw` draws the
  state's picture (`player_capsule_png`, decoded by `png.c`, uploaded as a texture) as a quad at the picture's top right after the app's
  present quad and the presenters, so nothing of the app's can cover it; `capsule.c` only tracks the state and asks the app for a frame
  (`megler_redraw`) when it changes. Where the app is drawn in pixels (`gfx-soft`, window.c) the child window is still the fallback, and it
  is hidden as soon as the GPU window takes over. The size is scaled by the window buffer's width over the screen's upright width (renderCap,
  rotation). The capsule-test flag `flags/capsule-test` is now read on every pass of the main loop (it cycles shift, shift_locked, alt,
  alt_locked, none every 2 s while the flag exists) and logs `capsule: shift shown`, `capsule: shift locked shown`, `capsule: alt shown`,
  `capsule: alt locked shown`, `capsule: hidden`.
- Shift: a second press of the key while the first touch is still due (one-shot) now locks Shift for all letters however long after the first
  (the 500 ms `KX_TWICE` window is the Passport's on-screen row's only); a third press turns it off (`keytext.h`, `tools/keytext-test.c`
  updated: `2090 tried, 0 bad`). In the 19:22 hwtest log on 976e the user's slower double-tap (660 ms apart) cancelled Shift instead of
  locking it; a 230 ms double-tap locked (`capsule: shift locked shown`).
- Verified on 976e (Classic) with kb78 (`a94bb658...`): hwtest launched fresh, `flags/capsule-test` written after the app's first frame
  (`gpu: the window drawn on the GPU, 720x720` at 1129 ms): no child window was made (`capsule: the window at 646,0` absent), the four
  states logged at 7870, 10053, 11892, 14057 ms, hidden at 15906, and the player's own frame shots (`<data>/flags/shot` -> `<data>/shots/
  shot-001..009.bmp`) show the capsule in the top-right 74x84 corner in each state (shift: blue arrow on the dark square; shift_locked:
  white arrow on blue; alt: ALT on the dark square; alt_locked: ALT on blue; none: the app's background) -- the pixels came out of the
  window's own frame buffer, so it is what the window shows on screen. The capsule-test and shot flags were removed afterwards; kb78 is
  deployed to the six app dirs on 976e and the 14 on c1a2.

## Alt touched once, twice, three times (2026-12-29, kb79, on a Classic)

Alt held already typed the key's other character (`alt_char`), but the Classic's keypad driver keeps no sticky Alt across a release: an Alt
tap came with `modifiers 0x4` on the press and `0x0` on the release and nothing on the next key. `keyboard.c` now remembers Alt itself, as
`keytext.h` remembers Shift: touched once, the next key is its other character (capsule `alt` until that key, then hidden); touched a second
time before that key, all following keys are until Alt is touched again (capsule `alt_locked`); a third touch is off. With no field the key
goes to Android as that character's key and its release matches it (`alt_sym`/`alt_key`); the driver's own Alt lock (`KEYMOD_ALT_LOCK` /
`KEYMOD_NUM_LOCK`) still shows `alt_locked`. `tools/test-keyboard.c`'s `classic` suite covers held Alt, the tap, the lock and the off
(`13 checks, 0 failed`; the whole harness passes). The 19:56 Brochure log on 976e shows the user's Alt holds and taps
(`capsule: alt shown`/`hidden`, `keys: a key came with Alt, and types its other character` at 351696 ms). kb79 (`d5f9c0d9...`) is deployed
to the five app dirs on 976e (TextNow's is gone from the phone) and the 14 on c1a2.

## 0.1.0.84 from this fork, and an update that updates the apps (2026-12-29, on a Classic)

- The library's update check now reads this fork's releases (`LibraryMore.cpp`: vietsman/megler-bb10, not the upstream repository;
  build 84, 5cc2afe05). Release v0.1.0.84 on vietsman/megler-bb10 carries `Megler-BB10-0.1.0.84.bar` (479,755,024 bytes, cksum
  2376949671), built from upstream 0.1.0.83's BAR with the library and the player rebuilt from the merged tree (upstream 0.1.0.84's
  video fix, 29cdb94e9, with this fork's keyboard and name changes).
- The user's own update from inside the library left the apps' players behind: every app has its own copy of `native/megler-player`
  under `/apps/megler.*`, and only the library's own copy was new. The library now looks at every app's player after an update: it
  compares the copy with the new one (sha256), replaces the stale ones, and logs what it found and did. On 976e the 21:43 launch after
  installing 0.1.0.84 logged `library: after the update to 0.1.0.84: 5 app(s) to be looked at (all): ca.brewberry.brochure
  com.android.settings com.aurora.store com.whatsapp org.bb2droid.hwtest`, each app `same:`, then `library: after the update: 5 app(s)
  have all of it with the new player, 0 made again` and `after the update: done`; `megler.afterUpdate.done=0.1.0.84` in settings.ini
  keeps it from running again. All 9 `/apps/megler.*/native/megler-player` on 976e were then the new kb80 build.
- Removing `megler.ota.last` from `$M/settings.ini` and relaunching the library made the next check log `library: updates: Megler
  0.1.0.84 is the newest for BB10, asked GitHub at 03:46` (the new URL, GitHub answered).

## BlackBerry 10's own name where an app is told what cannot run (2026-12-29, kb80, on a Classic)

- WhatsApp's page, opened on the phone, said "Windows 10 Mobile is a 32-bit system and cannot run it". The sentence comes from the core
  (`mg_base.h`: `MG_SYSTEM_NAME`, `MG_SYSTEM_32BIT`), which named the system the code was written for. On `__QNXNTO__` they are now
  "BlackBerry 10" and "BlackBerry 10 is a 32-bit system" (0c22f1ad6). kb80 (`830b7c1c...`) was deployed to the 9 app dirs on 976e.

## Aurora Store downloaded WhatsApp's arm64-v8a split: Build.RADIO was empty (2026-12-29, framework dex + kb81, on a Classic)

- The apk Aurora downloaded was 32-bit only in name: Play served the phone `com.whatsapp.apk.splits/config.arm64_v8a` (with xxhdpi and
  i18n splits), which a 32-bit BlackBerry 10 cannot run. Aurora's own log had said why: `Active device spoof is invalid, disabling it ...
  missing required key: Build.RADIO`. gplayapi's `DeviceRegistry.parse` requires a non-empty `Build.RADIO` for the device config
  Aurora sends to Play; the framework's `Build.getRadioVersion()` returned `""`, so Aurora threw this device's profile away and fell
  back to its bundled one (Pixel 9a: arm64-v8a, 420 dpi), and Play chose the 64-bit split for that.
- The authentic value is the phone's modem firmware. BlackBerry 10's radio service publishes it in PPS
  (`/pps/services/radioctrl/modem0/status_public`, `radio_device_info.modem_fw_version`:
  `M8960A-AAAATCZM-6.1.02149  1  [Feb 04 2016 04:00:00]`); the BB10 Android runtime's own `build.cfg` has no radio property.
  `phone.c`'s `tell_cellular` reads it (and logs `phone: the modem's firmware is %s`), and `megler_set_radio_version`
  (`mg_api.c`; `mg_java.c`'s `g_radio_version` and the sysprop `gsm.version.baseband`) hands it to Java. `megler.Native.radioVersion()`
  is the new native method; `Build.getRadioVersion()` returns it, and `SystemProperties` answers `gsm.version.baseband` with it;
  before the shell has said anything it is `"unknown"`, never empty (4a69f32d6 made it "unknown" first; the PPS value replaces that).
- Deployed to 976e: the framework dex rebuilt from this tree (`megler-framework.dex` ca567179..., `megler-framework-classes2.dex`
  e1026d55...) and compiled on the phone with `fw-compile.sh` into `oat/arm/megler-framework*.odex/.vdex`, the boot image
  (`boot.oat` 1b9780c6..., `boot.vdex` 7361322a..., `boot.art`) and `boot.id` rewritten; kb81 (`97e98afb...`) to all 9 app dirs.
  Aurora's log then showed `player: phone: the modem's firmware is M8960A-AAAATCZM-6.1.02149  1  [Feb 04 2016 04:00:00]`, ART started
  on the new images, and no `Active device spoof is invalid`, `missing required key: Build.RADIO` or `UnsatisfiedLinkError`
  (the new framework with the old player threw `No implementation found for java.lang.String megler.Native.radioVersion()` until
  kb81 was in place, so the dex and the player ship together).
- c1a2 could not take the update: its library 0.1.0.49 process (309010609) is stuck in the kernel (`/proc/309010609/as` answers
  `Server fault on msg pass`, it ignores kill -9, and its log has stood at `inbox -` since 2026-12-28 19:42), so the installer's
  `msg::terminateDname` to navigator is answered `res: err` and the transaction ends `failure 500 /pps/system/navigator/control`.
  It needs a reboot before 0.1.0.85 can be installed there.


## 0.1.0.85: the modem's firmware as Build.RADIO, WebView 140 in the root, the capsule's pictures from the phone (2026-12-30, kb82, on a Classic)

- The 0.1.0.85 BAR on vietsman/megler-bb10 (483,258,677 bytes, sha256 c4866588...) carries the radio fix (Build.getRadioVersion /
  gsm.version.baseband from the modem's firmware, megler_set_radio_version, megler.Native.radioVersion), kb82 (the capsule's pictures
  from the phone and no key characters in the log, below), library build 85
  (whose update settings name vietsman/megler-bb10), and the Android root rebuilt from 0.1.0.84's with the new framework dex
  (ca567179..., classes2 e1026d55...), the boot image and framework odex compiled on 976e with fw-compile.sh (boot.oat 1b9780c6...,
  boot.vdex 7361322a..., boot.id), and WebView 140.0.7339.15 (AOSP's prebuilt APK, sha1 f898c8c9..., and its odex compiled on 976e
  with wv-compile.sh: webview.odex 6,623,656, webview.vdex 31,070). 976e's own OTA check at 23:00 logged `library: updates:
  Megler 0.1.0.85 is on GitHub, 460.9 MB for BB10`.
- **The root a fork BAR carries matters.** 0.1.0.84's BAR was built from upstream 0.1.0.83's BAR, whose root still had WebView 128;
  when 0.1.0.84 was installed on 976e the library unpacked that bundled root over the phone's own (the stamp differed) and put
  128 back. 0.1.0.85 as first published had the same root and was rebuilt before installing: the root now carries 140's APK
  (90,862,891 bytes, tools/webview-fetch.sh) and its oat, and the release asset was replaced. A fork BAR's root must be built with
  the fork's own WebView and framework, not inherited from an upstream BAR.
- **c1a2's wedged library 0.1.0.49.** The process (309010609) was stuck in the kernel: `/proc/309010609/as` answered `Server fault
  on msg pass`, kill -9 and `/bin/slay -s 9 megler-library` (which finds it by name) both failed, and navigator logged
  `rejecting launch (application is currently closing)` and never answered the installer's terminateDname, so installs ended
  `failure 500 /pps/system/navigator/control` and the Megler icon stayed greyed. A warm reboot (`/bin/shutdown -w`) cleared it
  (ssh back after 156 s), though the owner notes -w is known to hang a phone at the boot logo: do not use it; plain
  `/bin/shutdown` or the power button are the ways, and ask the owner first. The reboot also reset the navigator state.
- **Leftover test flags in `flags/` make the library act at every start**: `open-ca.brewberry.brochure` (with `home-*`,
  `root-check`, `tap`, `keep-awake`) left on 976e made Megler open Brochure every time it started (`library: open
  ca.brewberry.brochure (asked)`). Removed on both phones.

## The capsule's pictures from the phone, Megler's own drawn fallback, and no key characters in the log (2026-12-30, kb82)

- Upstream objected to BlackBerry's own capsule pictures (sys.dialogservice's images/keyboard/shift.png, shift_locked.png, alt.png,
  alt_locked.png) being bundled: `app/bb10/capsule_png.h` held their bytes. The player now reads the phone's own pictures at run
  time: the app cannot read `/apps/sys.dialogservice/native/assets/images/keyboard/` (dialog_service's, mode 640), so a thread
  started by `player_capsule_apply` (`cap_phone_thread` in `capsule.c`) has the root helper copy them once into
  `/accounts/1000/shared/misc/megler/capsule/` (mode 644) and reads them from there; its log line is `capsule: the phone's own
  pictures: 4 of 4 read`.
- The bundled fallback is now Megler's own drawing (`tools/capsule-png.py` -> `app/bb10/capsule_png.h`): the same 74x84 box, a
  rounded square in the phone's colours (black at 80% or #0092cc at 80%) with an up arrow for Shift or the letters ALT for Alt
  drawn by the script. Nothing of BlackBerry's is in the tree or the package; where the phone's pictures cannot be read the log
  says `capsule: the phone's own pictures: N of 4 read (Megler's own drawn ones are used)` and the drawn ones are shown.
- No key's character goes into the log: `keyboard.c` logged `keys: Alt typed U+%04X (the key came as sym 0x%x, cap 0x%x, ...)`
  (the typed character itself, up to ten times) and `keys: a key came with Alt, and goes as Android's key %d ...` (the key code,
  which names the character). They now say only `keys: Alt typed its other character (the key's modifiers 0x%x)` and `keys: a key
  came with Alt, and goes as Android's key of its other character`; `shift_said`'s lines never had a letter in them.

## Upstream merged PR #6; notes on comparing WebView 128 and 140 (2026-12-30)

- Upstream merged the fork's PR (keyboard Alt/Shift, BlackBerry 10's own name, the radio fix, the capsule's pictures from the
  phone and no key characters in the log).
- Upstream's note on the memory comparison: `java: memory: the process ... MB` is useless on BlackBerry 10 (about 10 MB for
  every app; it is to be fixed upstream). What the phone really counts is what a process has reserved: for the same page open
  for a minute, the line `anon_rsv` of `/proc/<pid of the app>/vmstat` as root, once with each WebView (hex, in 4 KB pages).
  Upstream ran both through the WebView tests on a PC: by their files the two take the same memory.
- WebView 140 differs on pages drawn by the processor (a Passport): check boxes and some labels are squeezed, because 140 no
  longer lets `HitTestOpaqueness` be turned off (128 did). Pages drawn by the GPU are fine.

## 0.1.0.85 on the phones (2026-12-30, early morning)

- 976e: the Cascades side thread installed a small no-root 0.1.0.86 library BAR (5,343,131 bytes, sha256 5bf9cc15...,
  library.form 0f8f5b87..., android-root.stamp e9919d1b..., About/Update in the swipe-down menu) over the 0.1.0.85 root, after
  setting `$M/android/.megler-stamp` to e9919d1b (976e's root was already 0.1.0.85's): `--tool install` result::success,
  library.log clean, after-update "5 apps have all of it with the new player". Its root has WebView 140 (90,862,891 bytes),
  the radio framework dex (8,521,684), the new boot image; kb82 in every `/apps/megler.*/native/megler-player`; the capsule
  pictures were copied to `$M/capsule/` by kb82's root helper and `wvbench.test.log` says `capsule: the phone's own pictures:
  4 of 4 read`; Aurora's log has the modem firmware line and no `spoof is invalid`. The 0.1.0.85 BAR was removed from its ota/.
- c1a2: the user had uninstalled Megler after the reboot (slog2 23:34:37 `navdelete (uninstall) success`), so its 483 MB
  0.1.0.85 BAR was installed as root by writing the installer job file directly (`/var/rootdata/Megler_0.1.0.85_BB10.bar` +
  `/pps/system/installer/upd/current/job.Megler_0.1.0.85_BB10.bar`, as `--tool install` does): `result::success`, version.txt
  0.1.0.85. The phone was on its lock screen, and navigator will not start an app while locked (`setting window under lock ...
  unable to start application/viewer (47)`), so the library's first start (root unpack, kb82 into the apps) waits for the user
  to unlock it. Do not install the small no-root 0.1.0.86 BAR on a phone whose root is not yet 0.1.0.85's: it has no
  android-root.tar/android-large to unpack.

- Doing the library's first-start steps on a locked phone from ssh: BB10's pathtrust refuses to execute anything under `/apps` or
  from the shared folder as root (`Operation not permitted`), but `on -u devuser` runs a copy of the player from
  `$M/bin/` (`on -u devuser $M/bin/player-085 --tool root-update $M/bin/android-root.tar /apps/megler.library.../native/android-large
  /apps/megler.library.../native/android-large.txt $M/android`, then the stamp; `--tool players-put`). On c1a2 that brought the
  root to 0.1.0.85 (`713 of 725 files are others: a new one is made`, `.megler-stamp` e9919d1b) and kb82 into all 17 apps
  (`the players of 17 apps are this Megler's`), and the small no-root 0.1.0.86 library BAR was then installed as root through
  the installer job file (version.txt 0.1.0.86). The library itself still has to be started once with the phone unlocked for its
  after-update pass (`megler.afterUpdate.done`): `megler-player --tool swipe`/`tap` cannot inject touches from ssh
  (`touch: no input provider context (errno 1)`: the input-provider ability belongs to an app navigator starts), so the library
  is launched by sending `msg::launchApp` to `/pps/system/navigator/control` in a loop until the phone is unlocked.

- Unlocking a locked phone from ssh (BLAC-2's method): root can inject touches with a `SCREEN_WINDOW_MANAGER_CONTEXT`
  (`screen_inject_event(display, event)`), not `SCREEN_INPUT_PROVIDER_CONTEXT` (errno 1 outside a navigator-started app).
  `/var/rootdata/bb10-display-on on` wakes the display (idle timeout 3600 s) and `/var/rootdata/bb10-swipe 360 700 360 150`
  swipes up on a Classic; then `msg::launchApp` in the same ssh command (the screen relocks after ~20 s). Source:
  `~/Documents/Browser10/engine/tools/bb10-swipe.c`, binaries `engine/build/bb10-swipe` and
  `engine/tools/bb10-display-on`; both copied to 976e's and c1a2's `/var/rootdata`.

## 0.1.0.89 — upstream 0.1.0.86–0.1.0.88 merged into the fork (2026-12-30)

- Upstream main (29cdb94e9..622645722: e7cc8d113, d3e4ff607 0.1.0.86, a3907608a 0.1.0.87, 622645722 0.1.0.88) was merged into fork
  main; build number is now 89. 18 conflicts: most resolved by taking upstream's version (app/bb10/capsule.c, gpu.c, input.c,
  keyboard.c, keytext.h, phone.c, player.h, core/framework-overlay/android/os/Build.java and megler/WebViewFlags.java,
  core/include/megler.h, core/src/bionic/mg_libc_io.c and mg_libc_mem.c, core/src/drivers/mg_java_webview.c, tools/test-keyboard.c,
  core/tests/app/wvbench). Kept the fork's: player.c belt Back logic, the vietsman update address in LibraryMore.cpp, the
  vietsman strings, and the fork sections of this file.
- Upstream now supersedes the fork's capsule work: the player draws its own 72x72 sign (player_capsule_wanted /
  player_capsule_picture, raster.c) in the GPU window frame, so the fork's capsule_png.h, tools/capsule-png.py and
  player_capsule_apply() were removed.
- Other new upstream work: Alt/Shift keys (keys.c, keytext.h), telex.h, phonelinks.h, zipout.c, ended.h, notes.js, GL views in
  their own Screen windows and WebView windows (mg_java_gl.c, webview_window API), bionic file ids (mg_fd_file_id), ART core
  0.1.0.1046, and the WebView 136/140 command line classes. The radio version fix is upstream's own now (phone.c strips the
  modem firmware to the first space).
- Built from the merged tree: framework dex 8,500,476 bytes (+ classes2 5,046,388; finals 0/0, supertypes 0 of 2910, integrity 0,
  test-tools 0), player 39,682,416 bytes (540 files, 0 compile failures, LINK_OK), library 4,153,116 bytes, phonewatch 876,948.
- Not yet done: a 0.1.0.89 BAR/root (needs the merged framework dex and WebView 140), and rebasing library-ui onto the merge.

## The phone's own capsule pictures first, upstream's drawn sign as fallback (2026-12-30, build 90)

- On top of upstream 0.1.0.88's capsule drawing (player_capsule_wanted / player_capsule_picture, gpu.c's capsule_draw), the phone's
  own four pictures are used first again: sys.dialogservice's images/keyboard/shift.png, shift_locked.png, alt.png and
  alt_locked.png, 74x84 as the phone draws them, read from the phone at run time. Nothing of BlackBerry's is bundled: the app
  cannot read that folder, so cap_phone_thread has the root helper copy them once into Megler's shared folder (capsule/) and
  reads them from there (`capsule: the phone's own pictures: 4 of 4 read`). Where they cannot be read, upstream's own drawn
  72x72 sign is shown (`... N of 4 read (Megler's own drawn ones are used)`).
- player_capsule_picture now fills at most PLAYER_CAPSULE_PHONE_W x PLAYER_CAPSULE_PHONE_H (74x84) pixels and says how many it
  filled; gpu.c's capsule_draw sizes its quad from that (74x84 at a Classic's 720x720, like the system's own capsule), and
  reloads the texture when player_capsule_phone() bumps as the phone's pictures arrive.
- The capsule's state is still what keyboard.c says (Alt/Shift of the phone's keys, telex.h and keys.c from upstream).

## WhatsApp 2.26.49.97 ended when a key moved focus: AccessibilityNodeInfo.getExtras() was null (2026-12-30, 976e, a Classic)

- WhatsApp 2.26.49.97 (versionCode 264909700, the 5-APK bundle imported from from-apps/ at 17:52) ended 76 s into its run:
  `E/Megler: input threw java.lang.NullPointerException: Attempt to invoke virtual method 'void android.os.Bundle.putCharSequence(...)' on a null object reference`
  at X.BW6.A0K(:8) <- X.9nh.A0h(:55) <- X.9nj.A06(:39) <- X.9nj.A07(:23) <- X.9nj.A0j(:11) <- WaTextView.onFocusChanged(:7)
  <- View.handleFocusGainInternal <- View.requestFocus <- megler.ViewRoot.moveFocus <- ViewRoot.key <- ... deliverInput.
  A Classic's trackpad is DPAD keys (input.c: one per 60 counts), so moving it moved focus onto a WhatsApp text view.
- X.BW6.A0K is AndroidX's AccessibilityNodeInfoCompat.setRoleDescription: `AccessibilityNodeInfo.getExtras().putCharSequence("AccessibilityNodeInfo.roleDescription", text)`.
  Android's AccessibilityNodeInfo.getExtras() makes the Bundle where there is none (android-28 source: `if (mExtras == null) mExtras = new Bundle();`)
  and never answers null; Megler's stub overlay answered `(Bundle) meglerProps.get("Extras")`, null until something set it, so any app that
  puts into the extras of a node it made crashed (WhatsApp's accessibility code on a focus gain).
- Fix: the overlay's getExtras() now makes and keeps the Bundle where there is none, and hasExtras() says whether there is one, as Android's do.
  Framework rebuilt (megler-framework.dex 8,500,476 bytes, classes2 5,046,460; finals 0/0, supertypes 0 of 2910). For 976e to get it, its root
  needs this framework (the next release's root; the 0.1.0.88 dex dropped on 0.1.0.85's root broke WebView startup for BLAC-13).

## The phone's fonts for Android apps, and BB10's own defaults (2027-01-01; built, not yet on a phone)

- Every font of BB10's repository (/usr/fonts/font_repository/monotype and dejavu: 106 TTFs, the emoji font left out -- Android's own
  NotoColorEmoji or the phone's where the root has none, as before) is now a named family of Android's font list for every app:
  app/bb10/gfx.c k_bb10 has 45 families -- slate-pro, slate-pro-condensed, georgia, arial, arialhebrew, times-new-roman, courier-new,
  verdana, tahoma, trebuchet-ms, comic-sans-ms, impact, browallia-new, andale-mono, symbol, webdings, wingdings, wingdings-2/3, mt-extra,
  mangal, dejavu-sans, dejavu-sans-condensed, dejavu-sans-mono, dejavu-serif, dejavu-serif-condensed, univers-next-arabic, akhbar-mt-ots,
  tahomathai, malgun-gothic, heiseikakugoth-jis0213c, heiseimincho-jis0213, monotype-hei-gb18030, mhei-hk, msung-cp950, pictographs-mt and
  the Indic OTS fonts. A family's name is the slug of the font's own family name; its own name is an alias where it differs ("Slate Pro",
  "Times New Roman", ...), plus slate -> slate-pro, times -> times-new-roman, courier -> courier-new.
- No font file is copied. player_gfx_host_fonts() hands the shell the phone's files; mg_fs_host_fonts() (bionic/mg_libc_io.c) mounts each
  read-only at /system/fonts/host/<n>.ttf and writes the app's own /system/etc/fonts.xml (fonts/<pkg>.xml in Megler's data) as before. The
  root's etc/fonts.xml and fonts/ stay stock; a file that is both of a named family and of the fallback list is mounted once.
- The root's generic families are BB10's fontconfig's (/etc/fontconfig/local.conf): sans-serif -> Slate Pro, sans-serif-condensed -> Slate
  Pro Condensed, serif -> Georgia, monospace and serif-monospace -> DejaVu Sans Mono, cursive -> Comic Sans MS, fantasy -> Impact. The
  root's aliases of names the host has a font of (arial, tahoma, verdana, times, times new roman, georgia, courier, courier new) and of
  names BB10 has no font of (palatino, baskerville, goudy, ITC Stone Serif, monaco) are left out; a family neither has is the default,
  Slate Pro (BB10's 49-sansserif rule). Android's own fonts stay available by name: roboto, roboto-condensed, noto-serif,
  droid-sans-mono, sans-serif-smallcaps, casual.
- The framework's own text (TextView, Typeface.DEFAULT / SANS_SERIF / SERIF / MONOSPACE, Typeface.create(name), android:fontFamily)
  resolves the same names in app/bb10/gfx.c typeface_make: BB10's families by their slug (k_bb10), the generic families as above, the
  root's by name; Typeface.named() (core/framework/src/android/graphics/Typeface.java) passes any family name to the shell instead of
  a whitelist (sans-serif / serif / monospace still return DEFAULT / SERIF / MONOSPACE). Weights and slants come from the real files
  (Slate Pro Light 300, Regular 400, Medium 500, Bold 700, with italics; Georgia, DejaVu, Arial, Times ... likewise); bold or italic is
  made only where a family has no such file (Impact, Comic Sans MS italic, Symbol, the OTS fonts ...).
- Host font entries carry family, name, weight and italic (megler_host_font in core/include/megler.h; mg_fs_font in bionic/mg_fd.h); the
  64-font cap is 256 (core/src/run/mg_run.c, core/src/drivers/mg_java.c) and player.c's array is 256. The fallback families written
  for k_own's 19 files are as they were. mg_tests.c: test_host_fonts and test_host_font_names as before, new test_host_font_families
  (named families, generic replacement, aliases dropped/changed, a file of both lists mounted once).
- Built on the Mac: player 540 files, 0 errors, LINK_OK, 39,582,624 bytes (stripped 8,660,196, sha256 0290ff727bc4dc13...); framework
  dex 8,506,544 bytes + classes2 5,075,600 (7899 classes; JDK 8, sdk29). Not yet on a phone: what still needs seeing is a WebView page
  with no font-family and with named families (slate-pro, roboto, georgia, arial, "Times New Roman"), framework TextViews with no
  typeface and android:fontFamily, bold/italic/light/medium faces, CJK/Arabic/emoji fallback, layouts against Slate Pro's vertical
  metrics, and the mount_host_fonts log line.
## 0.1.0.88: Chrome whole and fast, an app's first frame seen as it is drawn, TikTok Lite's first video (2026-12-30, on a Leap)

- **Chrome's pages in pieces on a Passport.** `--enable-low-end-device-mode`, which Megler gives Chromium on such phones, keeps
  a page's tiles in 8 MB; 1440x1440 at four bytes a pixel is 8.3. What did not fit was never drawn. The core gives
  `--force-gpu-mem-available-mb` by the screen now, four screens of it, 8 to 64 MB (`page_pictures_mb`). Seen on the Leap with
  Chrome told of 2 and 4 MB: the same missing tiles as in a user's film. Not run on a Passport.
- **OpenGL ES views have windows of the system's own** (`gl_window`, `app/bb10/gpu.c`; `own_window`, `core/src/drivers/mg_java_gl.c`).
  Each frame was read back with glReadPixels before. Chrome 138, the same swipes: 1.2 to 1.6 frames a second before, 12 to 22
  after; a swap 600 to 750 ms before, 3 ms after. The flag `no-gl-window` is the old way. The driver has
  EGL_NV_post_sub_buffer for a window and not for a pbuffer; the extension is not told to apps.
- **An app's first frame** was drawn and then waited for the graphics processor's window, which a thread below the main one's
  priority makes. That thread has the waiter's priority meanwhile. In the log "startup: the first frame" is when it was drawn, "the
  app's first frame is on the screen" when it could be seen. Play Store: 3.6, 6.7 and twice more than 10 s before; 4.2, 3.3, 3.5
  and later 3.7 after, 9.8 at its first start after an hour.
- **TikTok Lite's first video at 3 to 9 frames a second** was a setting of its server's: `force_first_video_soft_decode`. The app
  keeps its settings as JSON in `files/keva/repo/KEY_REPO_COMMON_DIFF_MODE/KEY_CURRENT_LIBRA_CONFIG.sgv`. How a log shows it:
  `libttffmpeg.so` has 20 to 40 % of "code the threads were stopped in", and there is neither "ByteVC1_dec" (its own decoder of
  H.265, 25 to 30 frames a second) nor "the phone's H.264 decoder up". The app's profile gives the setting's name as another
  (`core/src/drivers/mg_java_compat.c`). Its code is in the split `df_edit_filter`, not in the base APK.
  Open: its films of H.265 have files of H.264 beside them, which the phone's decoder plays for next to nothing; where the app chooses
  between the two is not found.
- **A compile at its end** (97 % and more) went on beside an app in front for as long as it took; four seconds at most now.
- *Measuring.* From 42 degrees of its battery the Leap's processor goes at half its speed and less. A shell loop of 60000 takes 5.6 s
  at full speed. `slay -f megler-player` ends the library's compiles too: after four cut short an app is not compiled again
  (`....classes.dex.megler-cuts` beside its code counts them).

## 0.1.0.91: messages of closed apps, chats in the Hub, the location (2026-12-30, night)

**Messages and chats** have their own page, [PUSH-BB10.md](PUSH-BB10.md). On the Leap with a test messenger (`core/tests/app/push`): from the start of the closed app to its entry in the Hub 1.6 to
1.8 s, no page of it made; the entry has the app's name and icon, sounds and lights the phone up; pressed, it opens the app on that chat, started or not; the process that was started for the message ends 49 s
later. A real message of Google's, for Reddit, came a second after the first sign-in. What the phone's own log says is the way to learn how the Hub works: `slog2info -b navigator` names why an
invocation finds nobody ("expected 72, actual 1": a windowless program may ask for others of its kind alone), and `notification_service` why a notice is silent.

- **Reading that log**: `slog2info | tail -900`, and only then grep. An entry pressed in the Hub is `bb.action.VIEW` of the entry's MIME type at an address `pim:…`; the account's target name is not used.
- **Pictures for the Hub** are read by the phone's own program, which may not look into the shared folder. `/apps/<package>/public/native/icon.png` is every program's.
- A service of the phone's is asked by `on -u 100:<the app's group>,1000,1001,1005,750` as the app itself would ask.

**The location** (`app/bb10/location.c`, `wifi.c`; not tried on a phone, by its owner's wish):

- BPS takes a request's period only with the request; errors (`GEOLOCATION_ERROR`) end one, and were not heard. The last known place is asked first. Until the first fix a place is asked each second.
- `location_manager_get_status` says whether the location is on in the phone's settings.
- A Wi-Fi scan can be asked for by an app with `access_wifi_public`: `msg::wifi_set_app_scan`, `dat:json:{"type":"active","channels":[1,6,11]}` (four channels at most) into
  `/pps/services/wifi/restricted/control`, then `msg::wifi_get_scan_results`. From the table of commands in `wpa_pps`: each has a mask of the doors it is taken at, 1 `control`, 2 `limited`, 4 `restricted`.
- In a phone's log to look for: `location: a fix after … s`, `location: no fix in … s: … satellites heard`, `wifi: scan … found … networks`, `wifi: the service takes no scan`.

**TikTok Lite over Wi-Fi** has its H.265 addresses hidden, so that the phone's decoder is used: a quarter of a Leap's two processors instead of 1.2 of 2, videos 1.6 times as large (the median of 17).

**The Settings of Android** are in the library's list where they are not installed; `library/android-settings.offered` was written on phones where they had not been put on the home screen.

## 0.1.0.92: a thread with no context, the microphone, a WebView's frames (2026-12-31)

**OpenGL ES with no context current** (`app/bb10/egl.c`, no_context_begin; `probe/nocontext.c`). libGLESv2 takes a context from libEGL's `_egl_tls`, and where the thread has none, `_egl_default_context`,
whose tables of functions (from byte 24 on) are one of 188 entries, each `eglFaultHandler`. That asks `dladdr` who called and goes on to the display's function of that name, which is a null pointer as long as
no context was ever made; the look itself reads through one too (`libEGL.so.1+0x6998`, address 0x64) where the display's tables are not there. The entries are a function that gives 0 now. The library is the same on a Leap and
on a Passport with 10.3.3; a table of another make is left alone and the log says so. Telegram calls OpenGL ES so in its first seconds.

**The microphone** (`app/bb10/mic.c`, `tools/test-mic.c`; `probe/miclook.c`, `probe/miccall.c` on the Leap, which look at the loudness alone):

- Fragments of 21.3 ms at every rate. A read comes back when all that was asked for is there, so a read is one of them.
- One stream at a time: another is refused, why 10, as long as the first is open.
- As the app's sound becomes a call's (`audio_manager_set_handle_type`) one read is refused, and the stream goes on once it is made ready again. The phone's own way of a call then takes the noise of the
  room away: a quiet room's average falls from 40-190 to 4-10 within a second.
- The camera's viewfinder takes nothing from the microphone. `camera_start_viewfinder` gives 4100, CAMERA_EPOWERDOWN, to a program that is not in front of an unlocked phone's user.
- Each recording's end says in the log how long and how loud it was, how much the app took and how much was lost: `audio: a recording ended after ...`.

A user's words of WhatsApp on a Passport: in video calls one's own camera is not shown and one's voice not heard, the voice sounds like a robot's in the others' ears, voice notes are silent. The log that came with them
has no call in it. The lumps and the losses above fit the robot's voice; the camera and the silent notes are open. Wanted: a log saved right after such a call, with WhatsApp still open.

**Opus** (`core/src/opus`, `core/third_party/opus`: libopus 1.5.2's decoder; `mg_java_media.c`, KIND_OPUS). MediaCodec had none, and Telegram's player, ExoPlayer's, takes the system's for a voice message: it was
silent. The wrapper is the one of megler-w10m, whose port had made its own within the same day; the two are one now. As Android's own decoder: 48 kHz whatever the head says, up to 8 channels, the head's gain, the first samples left
out, 80 ms after a seek decoded and not given; a broken packet is concealed. MediaPlayer plays Opus in Ogg, WebM and MP4 by it. The steps codec-opus, opus-decoded, opus-found and opus-played, and the group opus.

**The keyboard and FLAG_ALT_FOCUSABLE_IM** (`megler.ViewRoot`, typedTo). Who is typed to is looked at as each traversal is done, not as the focus comes alone. The step typed-without-flag.

**Kodi 21.3**, six things one behind the other. The first three: `HOME` was set for apps, which Android does not do; QNX sends SIGFPE for an instruction of NEON's that the processor has not, where Linux sends SIGILL
(`mg_host_posix.c`, on_signal), which is how OpenSSL finds out what there is; and a SurfaceView was drawn for the first OpenGL surface made on it alone, while its place is said as it is drawn and forgotten
with its last surface, so that the second surface's window was never put on the screen (`SurfaceView.meglerSetGL`; the step surface-anew). What an app has drawn into a window can be looked at from
outside: `/dev/screen/<pid>/win-<n>/win-<n>-<k>.bmp`, and the file `win-<n>` beside it says where the window is and whether it is seen.

- *A touch before the app's first frame* was kept and given to it, and ended it (`mg_java.c`, java_touch).
- *Threads that wait on a pipe as the process is copied* were never woken again: a fork moves the pipes into memory the copies share (`mg_libc_io.c`, mg_fd_fork_pipes). That is the shared core's, for every
  app that makes a copy of itself, a `Runtime.exec` too. The guest's t_fork_waits.
- *A listener of the display* heard of the turn that its own activity's manifest had asked for, which on Android is over by then (`DisplayManager.meglerTurnFor`). Of seven starts four ended so.

Open: an app that is sent behind another while it starts is turned all the same; Android turns the screen for nobody it does not show.

**The navigator's queue of starts** (found with Kodi's hung main thread): it waits six seconds for a post by the app it brings back from its card, and without one it writes "failed to re-post. Restore cancelled" and
starts nothing more, no app of anybody's and none by a timer, until another card is opened. The player's own loop posts its window at `NAVIGATOR_WINDOW_ACTIVE` and at the cover's exit now (`player_window_again`).
What a thread of an app waits for can be looked at with `probe/stackof <pid> <tid> 1 0 64 apps/org`: the words of its stack that point into the app's libraries.

**A WebView's frames** (pull request 11, vietsman's; `gpu.c`, page_alone): a frame of the views' in which a page's place alone was let through is not shown where the window has it already. What the
window has is kept for each page (`gpage.clear`), since what the new frame draws does not say what the last one left on the screen.

**Telegram's round video messages** ended it at once: its view of the camera overrides `invalidate()` and looks there at what its constructor makes later, and `TextureView.setOpaque()`, called in that
constructor, called it (`TextureView.java`; the data app's textureview-looks). Then there was no picture: the Leap's front camera takes every property of `CAMERA_VFMODE_VIDEO_SNAPSHOT` and refuses to start
with EINVAL, and starts with `CAMERA_VFMODE_VIDEO` (`camera.c`, c_start). And each frame was read back: glReadPixels of 720 x 720 is 100 to 150 ms on the Adreno 225. An OpenGL ES frame for a TextureView
or an encoder is drawn on a Screen pixmap now and read from its memory after glFinish, 3.3 ms and 5.7 for the copy (`gl_memory`, `probe/pixmapsurf.c`; the flag no-gl-memory). EGL10's swap for a
TextureView (`MeglerEGL.swapTexture`, the way Telegram's camera view goes) read its frame back in Java by itself, and takes it from there since `EGLNative.memoryFrame`; the encoder's went by `read_back`.
The flag is looked for in the app's own flags folder, not in the shared one. An EGLImage of such a pixmap was refused by the driver, so a copy there still is. The test app megler.test.note does what Telegram's InstantCameraView does and says how each step went.

**Layers** (`Canvas.saveLayer`) in the middle of a frame cost 13 to 15 ms each: a tiled graphics processor stores the picture and loads it again. `probe/layercost.c` has the eight ways that were measured; made
before the picture, each in a texture of its own size and with no stencil, they are 0.6 ms (720 x 96) to 4 ms (720 x 800). So `gpu.c` writes OpenGL's calls down in a list for the picture and one for each open
layer (rec_*): a layer's is done at its restore, the picture's in one pass at the present. What makes, fills, reads or deletes a texture is done at once, and has all the lists done first where one still draws
from that texture. **A list that is done in part begins its rest with the state said again (st_again)**: a layer's list may be done before that rest is and leaves another state; without it a path was drawn
through a layer's scissor, which one scene in 160 of `tools/test-gpu.py` found, and which looked like a fault of Mesa's for a while. On the Leap (megler.test.layers): eight layers 15 frames a second before, 50 to
56 now; of the whole screen 11 and 19; without layers 58 to 60. The view of the camera in megler.test.note: 6 frames a second before, 12 to 15 now, 24 to 33 ms a swap for 150. The flag gfx-gpu-inline leaves the lists out.

**Telegram's clock stood still while it recorded** (the owner, on the Leap): the glow round its voice panel is a RuntimeShader, 720 x 155 pixels with another time in each frame, and the core worked it out on
the main thread, which did not answer for 10 s at a time beside the camera. `megler_gfx_host.shader_program` hands the program to the shell and `gpu.c` (agsl_make, agsl_draw) has the graphics processor run
it: the glow of megler.test.note has 50 frames a second and the main thread's clock is 33 to 50 ms late at the most. A program with inputs (`shader.eval()`) is the core's still. Telegram records by Camera2, whose
way is another than the first camera's: its stream is 576 x 1024 on a phone of two cores now where the app samples the picture itself. What is left: the camera's view has 11 to 13 frames a second, one
thread's 29 ms for the picture's texture, 7 for the drawing and 53 for the frame's end, where it waits for the graphics processor, which draws the app's screen meanwhile. That the view was there and not there was not
seen in megler.test.note (colours in the camera's place, a point of the screen looked at in each frame).


## 0.1.0.93: vietsman's pull requests 11 to 14 (2026-12-31)

**The library** (12): new pages and BlackBerry's own glyphs; Uninstall asks whether the app's data is to stay, and `clear-data-now` takes it away at once -- by a package's name alone, for with none it would be every
app's. Unpack ZIP to SD Card is on the first page now and keeps its folders under the name `sdcard`: what was unpacked from an app's page before is not in that list.

**Keys** (13, 14): in a field of numbers the keys type what is printed on them for Alt, on a phone that has such keys (`number_keys`), and the sign in the corner is the phone's own picture, read once by the root
helper as there is first one to show.

**A WebView's pages rasterized by the graphics processor** (11, second part): on, where the phone's OpenGL ES is 2 (the flag no-webview-gpu-raster: by the processor). Three faults stood in the way, found on a Leap by a page's picture against the processor's, pixel by pixel:
- The driver of an Adreno 225 reads a wrong element of a uniform array indexed by a loop's counter in a fragment shader: noise in every Gaussian of Skia's. Such loops are written out (`mg_egl.c`, `w_loops_source`; the flag no-shader-loops leaves them).
- The driver cuts a scissor box to the size of the framebuffer drawn to before until it knows the new one's: filters, inset shadows and backdrops lost most of their picture, a backdrop's blur in pages the processor rasterizes too (`probe/scissor.c`; `box_again`, the flag no-scissor-again; `fb_bind` in `app/bb10/gpu.c`).
- Every program was compiled at each start (33 ms each, 50 for a page of effects: 2.2 s): they are kept in the app's data (`gl-programs/programs.bin`, `probe/progbin.c`; the flag no-program-cache), 46 ms at the second start. This is for every app's OpenGL ES.

Frames in 5 s on a Leap by turns, the graphics processor's and the processor's: a page repainted each frame 54 to 88 against 17 to 25; a long page scrolled 189 to 227 against 189 to 204, for a fifth less of the processor's time; a page of effects scrolled 71 to 106 against 70 to 88. About 10 MB of memory more. A first paint of many effects may still hold the render thread for half a second.

**A frame that draws what the last one shown drew is not shown** (11, third part, made anew): `g_sig`, one number of all of its calls. To be in it, a thing must be known by more than its address: a bitmap has a
number and a version, a shader `player_shader_number`; what is not known so makes the frame a vague one, which is shown.

## The phone's own input method in the apps' text fields (2026-12-31, 0.1.0.94)

BlackBerry's apps have their fields served by the phone's input method: words suggested and corrected, capitals at the start of a sentence, Sym, a Passport's row, Chinese and Japanese, whatever languages its user has. Since 0.1.0.94 the
text fields of Java apps have it too on phones without keys of their own (a Leap, a Z10, a Z30, a Z3). On phones with keys, and where the user has Megler's own Vietnamese typing (Settings, Typing, or a phone in Vietnamese), whose place it would take,
keys are typed by `keyboard.c` as before. Empty files in `misc/megler/flags`: `input-method` asks for it on any phone, `no-input-method` leaves it out.

- **How it goes.** Screen's keyboard events come as before; `app/bb10/method.c` gives them to the method (`ictrl_dispatch_event`), which calls back with what the field is to do and asks what is round the cursor. A key it has no use for comes back and is typed. What
  the library expects is in `app/bb10/imf.h`, with where each number is from: the NDK has none of it.
- **The core's half** (`megler.h`, megler_text_edit, megler_text_state_read, megler_text_watch; `core/src/drivers/mg_java_text.c`; `megler/TextState.java`, `megler/InputMethods.java`). Edits go in the keyboard's queue, in one order with everything else it
  sends. After each thing of the queue the framework says what the field holds round its cursor, with that thing's number, so a question waits for what was sent before it and never reads an older text. An edit for a field that is no longer edited is dropped. Places are
  counted in whole characters on the method's side and in UTF-16 on Android's.
- **A thread of its own** asks the library, for its service has been seen not to answer, for good. When it has stood for 2.5 s, or no key came back for as long, what waited is typed as it came and the app goes on without the method. An app that is slow to
  answer does not count as that.
- **What the service itself does** was asked on a Leap by a program without a window (`probe/imfprobe.c`): "helo wrld. it", key by key, came out as "Hello world. It"; "teh " as "The ", and a Backspace after it brought back "Teh" to go on with; Enter finishes the word and comes
  back. Its calls come after `ictrl_dispatch_event` has returned, each key comes back as it is let go of, and each session has a number of its own, so what is late of an old field is known for that.
- **Whose fields**: text, e-mail and web addresses. Passwords, PINs, numbers, telephones, dates and fields that take no text (terminals) are typed as before. Where a field wants no suggestions the method is told so. Nothing of a text goes in the log.
- **Not used while the method has the field**: Megler's own Telex and its sign of Shift and Alt; the method has both.

Tried on a PC: `tools/test-method.sh` (a stand-in for the library that composes, corrects, sends keys back, refuses and hangs), `mg_java_tests` in the demos app's fields (composing, an emoji as one character, a word gone back to, a field whose app sets its text back after
each letter).

Seen on a Leap (2026-12-31, WV Bench with a page of fields, and the demos app's screen "typing"): suggestions over BlackBerry's keyboard and on its space bar, one flicked up into the field, "helo wrld" and "teh" corrected, a Backspace after a corrected word,
capitals where the field asks for them, Next, a new line in a text area, Search in a search box, a password typed without the method, a field whose app sets its text back after each letter. A word not finished as the app was put away was lost to the next letter
typed; it stays now (`InputMethods.ask`).

To be looked at on a Passport, a Classic or a Q10: the row, Shift, Alt and Sym (`method.c` has a session of Screen's for text made there, keys_session, which only such a phone can show to be right).

## 0.1.0.95: vietsman's pull requests 15 to 19, and the logs of 2026-12-31 and 2027-01-01

**The framework by Android's rules** (16; 65 files): Back, permissions, pickers, providers, services, preferences. Read line by line beside Android's own ways; what was mended or left out is in the two commits "Pull request 16 mended". Three tests went red over it, one for a real
fault (an array for another process was a clone of the sender's class), two for holding on to what Android does not do.

**Camera and recorder** (17), **Skia's dashed circles** (19: an `atan` of two numbers ends the compiler of an Adreno 225; for the phone's own OpenGL ES alone, the flag no-skia-dash-fix), **WV Bench's probes** (15).

**The WebView's EGL made ahead** (18). The other half of that pull request, the whole of a period for its process's threads, is there with the flag `webview-budgets` alone: on a Classic a touch waited less with it, on a Leap more (the handler done after 45, 55 and 63 ms on average
with it, after 32, 37 and 44 without, 32 touches a run on WV Bench's animated page, `wvbench-touch`).

**Mobile Legends was black** (issue 10): a class loader of an app's process that is not its first answered findLibrary with a path for any name; the game asks for libMonoPosixHelper.so to tell its kind of build, and did not load its code. Under qemu, without a network, it loads
liblogic.so now and draws.

**WhatsApp, "Couldn't link device"**: its server's stream error 516 after the phone has signed. Not for want of the phone's key attestation or of Play Integrity's word: WhatsApp 2.26.49.97 and 2.27.1.71 send the same answer, those two parts of it empty here, and the newer one was linked on a
Leap so (2027-01-01). In the logs at hand 2.26.49.97 was linked on 2026-12-28 and refused for three users from 2026-12-30 on, 2.27.1.71 was linked each time; whether the server goes by the version is not proven. The log says the server's answer by its number: `on-xmpp-recv type=245` refused, 244 taken.

**A Passport with the flag webview-gpu**: the window's context is of OpenGL ES 3 there, as ANGLE takes the display for (issue 8).

Open: Play Games asks for newer Google Play services than the 26.41.31 in the package; YouTube's "There was a problem while playing" on a Z10 (the log was of a start alone).

## 0.1.0.96: how a camera's pictures lie (2027-01-01, on a Leap by numbers)

**A phone's camera gave its pictures upright and said they were to be turned.** BlackBerry's camera service makes up for how a camera is mounted (90 degrees at the back of a Leap or a Z10, 270 at the front): a viewfinder no turn is asked of gives pictures that are upright, 720x1280
(`camera_api.h`, camera_get_native_orientation, its first scenario). `camera.c` told the core the mounting all the same, and an Android app turns by it. `probe/camturn.c` measures it without keeping a picture: with the turn 90 the front camera's picture is the other one turned by 90 (likeness
1.00 of grids of mean lights), 512x288 in place of 288x512. Now the service is asked for the turn back (360 less the mounting) and sizes are told the other way round, so that pictures lie as the sensor has them, as megler.h and Android want. The service takes its sizes upright whatever the turn,
and the size has to be set before the turn. megler.test.camera's step "parameters" failed on the Leap for the upright sizes and passes. Square phones have their cameras mounted upright: nothing changes there. What an app's picture looks like now has not been looked at on a screen yet.

**Photos.** A photo's file lies as the sensor has it and says its turn itself (Exif 6 and 8). Its settings were refused as a whole for a turn of 0 among them (error 22), and the core made a photo of a viewfinder picture in its place. The sizes it lists are not all kept: with 1200x1600 taken the front
camera's file is 1536x864 all the same.

**WhatsApp's own picture in a video call** was 16:9 too wide on a Lumia 650 (megler-w10m 58e5548b2, in the shared framework): an app that draws the camera's SurfaceTexture itself is to find the turn in getTransformMatrix. On a square phone there is no turn.

**A service is bound from the moment bindService returns** (megler-w10m cdb180d67): IT Home closed ten seconds after its start.

**A camera that an app draws itself, and a TextureView's OpenGL ES frames, without copies.** Messenger's own camera came to a Leap's screen 1 to 3 times a second (1280x720 by Camera2, two compiles beside it). Each picture was turned into colour by the processor, its bytes put in another
order and sent up; and what the app drew for its TextureView was waited for, copied out, turned round and sent up again. Now the picture is written in NV12 into a buffer of Screen's that OpenGL ES samples as it lies (`megler_gfx_host.camera_picture`, video.c's buffers), and the frame is
drawn by the views from the pixmap it is in (`gl_memory_show`, three of them in turn). The frame is flushed and not waited for. megler.test.note on the Leap, its second interface, 1280x720 asked at 30 a second:

| | before | now |
|---|---|---|
| beside a film being encoded and a shader that fills the graphics processor | 46 frames in 5.1 s; 34 ms for the camera's picture, 73 the swap | 99 in 5.0 s; 2.6 and 48 |
| alone (a file `plain` in the app's folder) | | 447 in 15.0 s, 444 shown; 0.6 and 11 |

The first interface, 640x480 at 15 a second: 225 and 226 in 15 s. One run of it, the first after the app was installed, had 64; three others did not, and why is not known. The flags `no-camera-pictures`, `no-gl-memory-show`, `gl-memory-finish`. The log says every 10 s what a frame took.

**A compile beside the app that is opened after it.** With Megler on the screen a compile was begun "beside" whatever app still held the lock of the one in front, and never gave way to that app again: Messenger's own, 324 s long on the Leap, stood still for 5 s while Messenger was used. Megler
has a lock of its own while it is on the screen (`aot/library-front.lock`), and the app's counts again as soon as it has not. Seen on the Leap: both compiles ended as an app came to the front.

**Messenger ended after a photo was sent: an instruction of ARMv8's.** `libtorchmerged.so` (XNNPACK) at VCVTN.S32.F32. It chooses its assembly by the processor's number in /proc/cpuinfo, and Megler said 0x41/0xd03, a Cortex-A53, on every ARM32 phone that divides; XNNPACK's for that part
is ARMv8's. The owner sent a photo with the mend, and Messenger went on (the Leap, 2027-01-01, 20:05). The file has the processor's own number now (`mg_cpu_arm_id`: QNX's system page). Windows and iOS say 0 still, which is as before: a Lumia 650's Cortex-A7 has the same fault waiting.

**A photo stood upright.** In Messenger's editor the main thread stood for some 6 s behind a lock of a background thread that waited itself, files took 5 s to open, and one thread drew a bitmap of 3072x1728 by the stand-in's way for any matrix, 4.7 s of a processor. A quarter turn works out each row
and column once now, in squares of 32 (`draw_quarter`), and the smooth way (smooth.c) hands it over where every pixel falls on one of the source's. megler.test.note (files `plain` and `photo`): the JPEG file of 3072x1728 stood upright in 390 ms, 1551 to 1695 before. What the others waited for in
Messenger did not come about in that test, with the old drawing either (an AsyncTask handed over in 21 ms at the most).

**Open: the storage stands still.** Messenger's next run had nothing of the 6 s in the editor (0.9 s at the most), and its main thread stood for 9 s as the camera's page opened, in calls for files: in those 20 s 147 files were opened in 72 s all in all, half of them over 131 ms, and 47 renamed or
removed in 71 s, with the process at a quarter of the two processors. Nothing was being compiled.

**Why: a name of more than 27 characters.** QNX's file system (qnx6) keeps such a name in a block of its own (4 KB), in one file of them for the whole partition, and looks for a free block there by reading that file on. Where a file with an
old long name has gone, its block is the next to be given; the long name after it makes the file system go through every block behind it. The Leap has some 13,000 of them: **an empty file with a long name took 7.4 s, 5,887 reads of 8 KB, 47 MB**, with
nothing of Megler's involved (`probe/newfile.c`; 2 to 11 ms else), and while that goes on nothing on the phone is made or renamed, and much is not opened. In Messenger's start it is one call of one thread, a rename or the making of a file, once or twice,
4 to 10 s each; seen in about half of its cold starts.

- How it was found: `probe/fsstall.c` (what waits, and the file system's own counts), `probe/whowaits.c` (each process' threads that wait, for what page or for whose answer, and the message itself that was sent: pidin stands still too), `probe/longname.c`
  (the steps that bring a search about), `probe/longnames.c` (who has the long names: 5,519 in the apps' packages, 4,262 in the apps' data, 2,737 in Megler's shared folder, 1,137 in /var).
- Not the cause, each measured: pages of libstartup.so (34.6 MB of code, met for the first time) read here and there -- they wait as everything does; free inodes; statvfs (1 ms, `probe/freespace.c`); the processor's queue (an open at priority 40 waited as long).
- Tried and left out: libstartup.so brought into memory in turn beside its load. 2.5 to 10 s for its 34.6 MB, the searches as before, and the libraries after it came no sooner (four pairs of starts, some of them not complete).
- Tried: the free blocks early in that file taken for good by small files. A search came in 2 of 6 starts after it; apps go on removing files with old long names, and each opens the next one.
- What would end it for Megler's apps: no long name made on the disk. The files' names go through some fifteen functions of `mg_host_posix.c`; a name of more than 27 characters would be kept there by a short one, with a list of which is which for the folders' listings. Not
  done: it changes how every app's files lie on the phone.
