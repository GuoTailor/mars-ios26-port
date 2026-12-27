# hakios-xnu-kernel mars runtime batch (2026-12-21)

## UFS root (memory fix)
- Wrote 3.9 GiB system-sil.apfs into `darwin` (sda35, sector 55552768) on the phone.
- Boot: md0 = flashboot.apfs (4 MiB, stage0), md1 = root26 payload ramdisk (/hakios); cmdline
  `root_apfs=ufs_darwin ufs=2 ufs_native=1` (keep `rd=md0`).
- init.c flash_root("our image") now puts the old root on synthetic `/private/flashboot`
  instead of `/private/preboot`, so the image's `/private/preboot/Cryptexes/ExclaveOS`
  secure-indicator assets stay visible (otherwise SpringBoard throws
  `CASecureIndicatorLayerInvalidName` / "Invalid indicator name Camera").
- Result: wired 456-513 MB at boot, 1.0-1.4 GB under load, available 1.6-3.0 GB
  (was wired 4.8-5.3 GB, available 0.24-0.6 GB with md0 root image).
- UFS native driver: 61388 reads, 0 errors, 0 fallbacks (serial mostly, ~23 MB/s page-in).

## GPU / DPU zero-copy
- kHakiosHost (BoardGPU hostBuffer) wired read-only pages retry with kIODirectionOut +
  MSM_BO_GPU_READONLY (same as userBuffer); Arcturus engine `newHostBuffer` +
  `arcturus_engine_buffer_new_host`; CA runtime `newBufferWithBytesNoCopy` uses it for
  page-aligned address+length. scan20: no fallback/refusal messages; no-copy buffers zero-copy.
- IOSurface textures/surfaces via kHakiosSurface (zero-copy); DPU direct scanout
  (`fb_scan`): 363/363 frames scanout, 0 flushes missed, 0 underruns.
- Remaining copies (not frame path): compressed no-copy textures to UBWC, 480 B row-stride
  shadow (1 refresh), client-memory IOSurface snapshot (iconservice icons).

## Frame pacing (rc.jobs.fps2, 1440x3200 120 Hz, Adreno 660v2 778 MHz)
- scan19/scan20 home-swipe phase: 119.7 / 119.4 fps, 99% within 18 ms, 93-94% within 10 ms,
  0 gaps > 50 ms (longest 27 ms). Steady gestures 120.2-120.6 fps, max gap 10-11 ms.
  GPU median 7.6-7.7 ms, p90 8.3-8.4 ms. Cores 1996/2380 MHz allowed (thermal=2 default).
- Settings phase still slow (~12 fps): cold Arcturus pipeline specialisation
  (`specialise ... 150-565 ms`, `linked ... 10-137 ms`) compiled on first use; no persisted
  /private/var or engine cache seed across boots yet.

## Touch (ST FTM5 `stfts.c`)
- chip ID 0x3936, GENI SPI 9.6 MHz (19.2 MHz / 2), 1440x3200, FIFO polled 250 Hz while active.
- scan20: 1000 polls, 0 events/spi failures (no physical touch during run); IRQ high.
- Real finger test 2026-12-21 (kernel-touchrate.bin, rc.jobs.touch): 11 touch sessions posted to iOS
  (452 points, DOWN at 758,2287 and 451,2179 logged, no SPI failures). Session event rates
  `(events-1)/span` from poll timestamps: 85-119 Hz in short taps/swipes, 268 events over 1392 ms
  = 191 Hz in the long swipe. Firmware scans >=120 Hz; 250 Hz FIFO polling loses nothing.

## /private/var persistence + full flash image
- Mars GPT: Android userdata slot sda35, 4096-byte sectors, first LBA 55552768, last 61844223,
  type `1B81E7E6-F50D-419B-A739-2AEEF8DA3335`, unique `069C4332-A917-466B-80A1-1D0A87E20294`.
  `arch/arm64/boot/dts/mars/board.dts` `storage { }` now carries these GUIDs/LBAs and
  `write-first = <2042368>`, matching phone GPT; loader + kernel ufs_write/var_store restore
  and save two slots at byte offset 8 GiB (block 2097152, 2 × 2 GiB).
- Boot args `ufs_write=1 var_store=1 var_save_ms=60000`; first save was 618,304,800 bytes /
  16,098 entries (32.6 s), later ~29-35 s. `oem stop` saves on orderly return.
- Full 8.15 GiB flash image `system-flash.apfs` (all fonts HAKIOS_ALL_FONTS=1 + 265 metallibs
  with --metal) deployed to sda35; home/settings icons now have colored app/file art and the
  safetyalertsd crash is gone.

## Control Center empty (fixed)
- Root cause: every legacy ControlCenter module bundle declares
  `UIRequiredDeviceCapabilities = [arm64e]`; `CCSModuleRepository loadableModuleIdentifiers`
  filters metadata against MobileGestalt capabilities. Our kernel reported `CPU_SUBTYPE_ARM64_V8`
  (hw.cpusubtype / host_info / processor_info via `slot_subtype`), so MG answered
  `arm64e=false` and all modules were filtered; ControlCenterUI saved an empty
  `ControlsIconState.plist` (`iconLists: [[]]`).
- Fix: `osfmk/arm/cpu_common.c slot_subtype()` returns `CPU_SUBTYPE_ARM64E` for plain-arm64
  kernels (`#if defined(__arm64__) && !__has_feature(ptrauth_calls)`), while `cpu_subtype()`
  stays ARM64_V8 for `ml_grade_binary`; appended to `kernel/patches/0002-platform-arm64.patch`.
- Verified: MG reports CPUArchitecture=arm64e, `loadableModuleIdentifiers` non-empty (~2124 B);
  Control Center panel fully populated in `final-final-cc.png` (Airplane/Wi-Fi/Bluetooth/
  Cellular/AirPlay/Media/Orientation/Focus/Brightness/Volume/Rotation/Timer/Screen Mirroring).
  Two bottom-row circular slots still draw without glyphs (remaining).

## kHakiosHost read-only host buffers (fixed)
- `BoardGPU.cpp HakiosGPUUserClient::hostBuffer`: read-only client pages fail a writable
  `IOMemoryDescriptor` hold and `map()` returns NULL (kIOReturnVMError). Retry pass 2 with
  `kIODirectionOut`, set `MSM_BO_GPU_READONLY`, skip kernel mapping and use `b->client = true`
  so submission flushes via `getPhysicalSegment` + `flush_dcache64` (same as userBuffer).
- Verified: 0 `refused: a buffer over the caller` / `driver's request 124 answered 0xe00002c8`
  in ccv/final logs.

## Gray/black icons + stitched CoreImage kernels (fixed)
- `iconservicesagent` SIGSEGV in ArcturusEngine `nir_opt_copy_prop_vars` (`copy_prop_vars_cf_node`
  +1584, null deref at `deref_type`): a `store_deref` address was a pointer `phi` made by
  `nir_lower_goto_ifs` → `nir_repair_ssa`, merging `%174 = deref_cast (uvec4*)%173` (callee's
  return out-param) with `undef`. Root cause: Air frontend `guard_compute_grid()` was called for
  every NIR function of a compute shader (`c->nir->info.stage == MESA_SHADER_COMPUTE`), not just
  the entry point. It moved the helper's entry block body (including the return-deref cast) into
  a new tail block, breaking the cast's dominance over return blocks; `nir_repair_ssa` then
  replaced pointer uses with a raw pointer phi, which `nir_opt_copy_prop_vars` assumes is a deref
  instruction. Helper functions also must not early-return (would leave their out-param unset).
- Fix: `graphics/arcturus/tools/mesa/air/air_to_nir.c` guards only when
  `c->b.impl->function->is_entrypoint`.
- Verified with final engine (`root26-final.apfs`, md5 `08f7f207b5aba3c6ea9841260681d454`): 0 NIRBAD / 0 iconservicesagent
  signal 11 / 0 buffer refusals; Settings icons colored (`nirdiag10-ccv-settings.png`,
  `final-final-general.png`), home icons colored (`lang3-lang3-home.png`), Select Language list
  renders 简体中文 / 繁體中文 / 日本語 / Español / Français etc without tofu
  (`lang3-lang3-languages.png`).
- Note: engine cache key `ARCTURUS_ENGINE_CACHE_BUILD` hashes compiler.cpp/headers/Mesa archives;
  touching only air_to_nir.c does not relink compiler.cpp, so touch `src/compiler.cpp` when
  validating Mesa/frontend changes on a device with a persisted kernel cache.

## Chinese localization + Control Center glyphs (fixed 2026-12-21)
- Root cause of language switch failing: `select-system.py` `KEEP_LANG` and `mkimage26.py` only
  advertised `en/Base/English/en_US/en_GB`, and `english_lprojs()` created only 6016 empty English
  `.lproj` directories. iOS 26 keeps strings in multi-language `.loctable` files (already kept by
  the `--metal` flash image) but CoreFoundation reads `.lproj` directories to decide which languages
  a bundle supports, so Settings' language pick fell back to English.
- Fix: added `zh_CN/zh_HK/zh_TW/zh-Hans/zh-Hant` to both keep lists and renamed the helper to
  `advertised_lprojs()`. Rebuilt full flash image from Mac `image-tree`: 8,159,821,824 bytes,
  md5 `4032b4796c0ecbfbe8fd15fa6064dece` (+10.6 MB; 219729 files, 15590 empty `.lproj` dirs,
  972 extra Chinese localized files); still below UFS write-first (2042368 blocks). Written to
  sda35 via Android Magisk root `dd` (same seek 217003 MiB); readback/upload md5 verified.
- Verified: `lang4` reaches the Chinese confirmation alert; `lang5` confirms "Use Chinese,
  Simplified" and Settings / Language & Region is fully Chinese (`lang5-lang5-after.png`).
  Subsequent boots (`ccdiag`, `ccdiag2`) remain Chinese.
- Control Center: the three previously blank circular controls (Calculator, Camera, Code Scanner)
  now render their glyphs, with coloured platters, in Chinese UI (`ccdiag-ccdiag-cc.png`,
  `ccdiag2-ccdiag-cc.png`); verified across two separate kernel boots after the new image (old
  image/old LaunchServices state was the trigger; new image identity rebuilt LS DB). All CC icons
  visible (connectivity, media, rotation, mute, Focus, brightness, volume, Timer, Calculator,
  Camera, Screen Mirroring, Code Scanner).
- The English popup every boot is not an iOS alert: `darwin/userland/inject_shader_hud.m` injects
  the Arcturus Shader Cache progress sheet (Compiling arcturus shaders, Stages x/637, Start/Hide)
  into SpringBoard; automation taps Hide at 0.678 0.382.

## Boot menu (k90-style, flashed loader slot A)
- New loader files `arch/arm64/boot/src/menu.c` (+ `menu_ui.h`, 2-bit AA font and icons from
  k90's `ui_font_private.h`); integrated in `loader.c` (`efi_main` one-shot payload path),
  `commands.c`, `tools/boards.py` (platform `.description`, `.spmi`, `.buttons`).
- Phone UI 1440x3200 scaled from k90 1156x2510: "HackiOS Startup / Xiaomi 11 Pro - Select Boot
  System", three cards iOS 26 (slot a, Darwin kernel version read from payload), Android (slot b,
  Qualcomm ABL - UFS LUN 4), Fastboot Diagnostics (USB); footer countdown bar, Vol Select /
  Power Confirm; 5 s auto-boot iOS, 15 s when USB host is connected (extends dynamically);
  Apple splash before kernel handoff. SPMI v5 read-only keys (PON ch 83, volume_up GPIO ch 116,
  both usable=1); UEFI keyboard fallback for headless/QEMU.
- Slot logic (same as k90 `loader_06b_android_slot.inc`/`loader_slots.inc`, adapted to mars):
  detect loader image by Android boot header v1..v4 + gzip kernel at page; loader=a / android=b;
  switch rewrites both LUN4 (boot_a/b) and LUN0 A/B GPT entries: Qualcomm inactive partition
  type GUID `77036cd4-03d5-42bb-8ed1-37e5a88baa34` swapped with the active slot's real GUIDs,
  slot attr byte bits [1:0] priority, bit2 active, [5:3] tries, bit6 successful, bit7
  unbootable (target boot 0x7f, other boot 0x7a; non-boot 0x7f/0x7b preserving RO bit60),
  primary + backup GPT headers/entries re-CRC'd and flushed; then QcomUfsBootLun protocol
  (`85c1f7d2-bce6-4f31-8f4d-d37e03d05eaa`, rev > 0x10002) sets UFS Boot LUN 1 (slot a) or
  2 (slot b), verified by get().
- Host commands: `getvar boot-menu` (active/off), `getvar current-slot`, `oem slots`
  (loader/android slots, Boot LUN, boot_a/b type bytes+attr), `oem setslot a|b`,
  `oem recovery` (menu takeover to fastboot diagnostics), `oem android` (slot switch + reboot;
  refused while kernel running, use `oem stop` then retry after kernel quiesces ~15-20 s),
  diagnostic `oem rawdisk`.
- Root cause of slot A never booting: stock `vbmeta_a` (sde15) magic was corrupted to `AVE0`
  instead of `AVB0` (byte 2 0x45 -> 0x42), so ABL rejected every slot A image with invalid
  metadata and fell back to slot B. Wrote repaired `vbmeta_a_fixed.img` (md5
  `926cb627ee78016313552b750cce890c`) to `/dev/block/by-name/vbmeta_a` via Magisk root dd and
  verified readback. With that, slot A boot works.
- Flashed `bootmenu-avb4.img` to boot_a, sealed with stock boot_b AVB params (salt
  `7a9b299b438eaa411ce8e747b945ccdd1c2cc0275bc8a1eed17c528763f93fc3`, sha256, algorithm NONE,
  rollback 0, stock fingerprint/os_version 13/security_patch 2023-12-01, os_version header
  0x1a00017c). Note: `avbtool.py add_hash_footer --output` writes only the 768-byte vbmeta blob;
  call it on `--image bootmenu-os4.img` in place to get the 192 MiB footer image (do not pass
  `--output`).
- Verified on phone (2026-12-21): ABL boots slot A -> menu active (`menu-flash2.png` captures
  all three cards, Auto-boot in 15s with USB) -> auto-boot iOS (SpringBoard/backboardd running,
  live log) -> `oem stop` returns loader -> `oem android` switches to B/LUN2 and Android boots
  (slot `_b`, 13-15 s) -> second cycle: menu active, `oem recovery` off/idle fastboot
  diagnostics, `oem android` returns Android `_b`. Android boot_b stays attr 0x7f
  (priority3 active tries7 successful1) whenever selected; Android battery 100%.
- Android -> loader switch: mars LK `fastboot set_active a` does not swap inactive type GUIDs
  nor set UFS Boot LUN (LUN stays 2, slot A rejected). Android 13 stock on mars has no
  `bootctl`, and `/sys/.../ufshc/attributes/boot_lun_enabled` is read-only (0x2). Working flow:
  `adb reboot bootloader; fastboot -s fe59b3e9 boot resident-fix3.img; wait xnuloader;
  fastboot -s xnuloader oem setslot a; fastboot -s xnuloader reboot`.
- Physical volume/power key presses not exercised on this round (user not at phone); SPMI
  channels validated usable=1 and no phantom key events during countdown auto-boot.

## Remaining
- Home screen widgets still show "Waiting..." placeholders (WidgetKit renderer/snapshot path).
- Arcturus Shader Cache HUD is English and appears each boot (inject_shader_hud.m; hide or localize if desired).
- Settings cold compile latency still delays first frame (cache persists now with var_store).

## Artifacts kept
- Localized flash image: `/Users/mac/hakios-port/ios26/system-flash.apfs` (8,159,821,824
  bytes, md5 `4032b4796c0ecbfbe8fd15fa6064dece`, deployed to UFS sda35; source scripts
  `darwin/tools/select-system.py`, `mkimage26.py` in `hakios-xnu-kernel`); screenshots
  `lang4-lang4-pick.png`, `lang5-lang5-after.png`, `ccdiag2-ccdiag-cc.png`.
- Boot menu final: `bootmenu-avb4.img` (192 MiB AVB-sealed, flashed to boot_a, md5
  `800dccc641007114c482260d3db4ac9f`), `resident-fix3.img` (RAM-boot slot switch loader for
  Android -> loader, md5 `0f77b277ec65030df48c56dcb71b1c02`), `loader.efi` (md5
  `bd6c5a54e245d19796dba8b6fd1c6158`), `bootmenu.payload`, `menu-flash2.png`; stock/vbmeta
  backups in `../stock-backup/` including `vbmeta_a_fixed.img`.
- `kernel-sub2.bin` (latest kernel: var_store board storage + arm64e subtype + read-only host
  buffers, md5 `c9f01f184a933c01d2c42a748ccd846f`), `hakios-resident-var.img`,
  `loader.efi`, `loader-resident.payload`, `flashboot.apfs`, `root26-final.apfs`,
  `run-final.bin`, `root26-lang3.apfs`, `run-lang3.bin`.
- Screenshots: `final-final-cc.png`, `final-final-settings.png`,
  `final-final-general.png`, `nirdiag10-ccv-settings.png`,
  `lang3-lang3-home.png`, `lang3-lang3-languages.png`.
- Older baseline: `system-sil.apfs` (the 8.15 GiB full flash image with all fonts/metallibs is
  deployed on UFS sda35), `root26-cc.apfs`, `kernel-host.bin`, `kernel-touch.bin`,
  `run-zc2.bin`, `scan19.raw`, `scan20.raw`.

## 2026-12-22: USB charging / battery, backlight, multi-touch

### USB charger and battery
- Root cause: `arch/arm64/boot/efi.h` passed an extra `self` argument to mars UEFI
  Qualcomm ChargerEx/QcomCharger protocols, but the firmware methods take no `this`.
  Outputs were written into the protocol object/stack; loader saw all-zero status
  (`presence=0 charger=0 voltage=0 gauge=0`, `flags=0 SOC=-1`).
- Fix: `efi.h`, `src/charger.c`, `src/charger_start.c` drop the extra self argument
  (`get_battery_presence(uint8_t *)`, `get_charger_presence(uint8_t *)`,
  `get_battery_voltage(uint32_t *)`, `get_charging_action(uint32_t *, void *, uint8_t)`,
  `initialize(uint8_t)`, `take_action(...)`).
  `arch/arm64/boot/dts/mars/board.dts` adds `battery-uefi` and loader `uefi-charger`.
- Real log after fix:
  `battery: ChargerEx=0 QcomCharger=0 init=0 shared=a1024000`;
  `battery: query status presence=0 charger=0 voltage=0 gauge=0; present=1 plugged=1 action=3`;
  `battery: flags=1f SOC=15% V=3886 mV I=-182 mA T=35 C action=3`;
  kernel `battery: SOC=15%, V=3886 mV, I=-182 mA, T=35 C, battery=1 charger=1 charging=1 action=3`.
- Battery UI works: status bar green battery + bolt + percent, Settings > Battery page
  (`usb5-usb5-battery.png` 41%, `usb2-usb2-battery.png` 48% charging,
  `usb2-usb2-cc-tap.png` Control Center + charging icon). UEFI raw gauge stays 15%; kernel
  voltage-drop estimate replaces it (`battery_core.h`), so percentage is approximate.
  Firmware controls charging; loader reads status only. Raw current negative = charging
  (e.g. -182 mA); under high GPU/brightness load on a 500 mA PC port it can net-discharge.

### Backlight and brightness
- Kernel DCS backend (`backlight=2`) drives the panel:
  `backlight: board mars, backend dcs, level 600`;
  `backlight: dcs: DSI controller at 0xae94000: version 2.5 ... ctrl 0x1f5 (on, command)`;
  `backlight: dcs: the panel's brightness is ours: 4 to 2047, 2 bytes MSB first, command mode`.
- Control Center slider uses BackBoardServices `BKSDisplayBrightnessSet/GetCurrent`; no
  `AppleARMBacklight` IOKit service exists, so calls were lost. `libhakios-brightness`
  (`components/brightness/inject_brightness.c`) interposes the BKS C functions and hooks
  `BrightnessSystemClient/BrightnessSystem setProperty:forKey:/copyPropertyForKey:` to
  `hw.backlight.*`. Verified in usb4: `SpringBoard: BKSDisplayBrightnessSet = 0.622... -> 1`,
  sysctl raw 511 -> 1969 -> 143 (`usb4-usb4-slider.png`).
- Settings > Display & Brightness slider still did nothing until usb11/usb12 analysis:
  `DBSBrightnessManager` in `DisplayAndBrightnessSettings.framework` reaches
  `BKSDisplayBrightnessGetCurrent/Set` through dyld shared-cache stubs at
  `0x22c93c380`/`0x22c93c390` that branch directly to BackBoardServices, bypassing
  `__DATA,__interpose`. The library now also hooks
  `-[DBSBrightnessManager backlightValue:]` (`@@:@`) and
  `-[DBSBrightnessManager setBacklightValue:specifier:]` (`v@:@@`), reading/writing
  `hw.backlight.auto/shown/level` and forwarding to the original method.
- Verified on usb12: page open read `backlightValue = 0.53` (kernel auto shown 530);
  drag right produced setter 0.916 -> sysctl `level=928 shown=916 raw=1690`; drag left
  produced setter 0.014 -> sysctl `level=14 shown=33 raw=6`; screenshots
  `usb12-usb12-open.png`, `usb12-usb12-bright.png`, `usb12-usb12-dim.png`.

### Multi-touch
- ST FTM5 `drivers/board/stfts.c` checked against Xiaomi vendor `fts_spi`:
  event byte0 high nibble ENTER 0x10 / MOTION 0x20 / LEAVE 0x30, byte1 high nibble
  finger id / low nibble type (FINGER 0x01, GLOVE 0x02, STYLUS 0x03, PALM 0x04),
  12-bit x/y packing, FIFO readall event 8 low 5 bits = rest count, FIFO_DEPTH 32,
  EVENT_SIZE 8, 10 contacts, 250 Hz FIFO poll.
- `userland/userland/src/inject.c`: `DIGITIZER_IDENTITY 0x20` added; MOVE promoted to DOWN
  when not touching; DOWN/UP hand_change carries identity; finger events carry
  RANGE|TOUCH|IDENTITY with per-finger edge; `touch_mode` WAKE/OFF clears fingers and
  suppresses forwarding; `touch_lat` logs finger id.
- `userland/userland/src/rwtouch.c`: added `post_finger`, `pinch CX CY D0 D1 [MS]`,
  `sysctl NAME [VALUE]`. Synthetic two-finger `pinch` produced finger 0 and finger 1
  kernel/injection events and triggered Photos app-switcher response
  (`usb-usb-photos-pinch.png`). CC buttons, volume slider, Settings scrolling verified
  with synthetic single touch. Real physical multi-finger gesture not manually tested.

### Final image and boot
- Final cmdline: `debug=0x8 lowdma=0xaf500000 lowdma_mb=128 rd=md0 hv_wdt_pet=1
  epoch=1797737735 -v systrace=0 cpumask=0xf bootcpu=7 gpu=1 metal=1 adreno_speed=9
  fb_hz=120 fb_scan=1 wifi=0 cpufreq=1 ddr=2 thermal=2 th_trip=800 th_clear=740 adsp=0
  sound=0 cam=0 haptic=0 sensors=0 backlight=2 touchscreen=1 buttons=0 battery=1
  launchd_unsecure_cache=1 root_apfs=ufs_darwin ufs=2 ufs_native=1 ufs_write=1
  var_store=1 var_save_ms=60000`.
- Built `bootmenu-avb5.img` (201326592 bytes, AVB-sealed, md5
  `d4229831d048212ebf5325efe1158312`) from `bootmenu-final.payload` (md5
  `461eaedf594b7db2f7777525c0f64f39`), loader.efi md5
  `8d02a55c9b5e8a4653e040eed24a244c`, kernel-usb.bin md5
  `bd5aa11dc798c6d86ca99b022a0f8920`, root26-home.apfs md5
  `8b2fb20cdce16419ece46e54aeec1075`, flashboot.apfs md5
  `db35b9be28159f5524b4db544850096e`.
- Flashed slot A from Android bootloader (Android battery 31%, USB powered), booted
  resident-fix3, setslot a, rebooted. (Final boot verification appended below.)
- Final normal boot verified (2026-12-22 17:39): `final-final-home.png` shows iOS home,
  localized widgets/apps, status bar green charging battery `15⚡` (Android reported 31% while
  USB-powered before reboot; kernel estimator uses 3800 mV and reports 15%). Loader
  `battery: flags=1f SOC=15% V=3800 mV ... action=3`; kernel
  `battery: SOC=15%, V=3800 mV, I=-180 mA, T=37 C, battery=1 charger=1 charging=1 action=3`;
  `backlight: board mars, backend dcs, level 600`; `backlight: dcs: DSI controller at 0xae94000 ...`.
  Stability scan: 0 `System shell connected` / 0 `No system apps remain`,
  0 `submissions closed` / 0 `AnnibaleGPU client refused`; device left on iOS home with USB charging.
  (gpsd still crashes with signal 6 as noted earlier.)

## Batch cleanup (2026-12-22)
- Removed this batch's staged/intermediate images and logs (`root26-usb*.apfs`, `run-usb*.bin`,
  `run-memdiag*.bin`, `kernel-memdiag*.bin`, `root26-final2.apfs`, `bootmenu-final.img`,
  `tmp-diag-flicker` raw logs/live files, non-key screenshots, temporary rc.jobs.usb*,
  Mac intermediate build logs, `components/brightness/tbd` stub): **624,167,508 bytes
  freed on Windows** plus the Mac logs/stub (not re-measured). Kept final
  `bootmenu-avb5.img`, `bootmenu-final.payload`, `root26-home.apfs`, baseline images and key
  evidence screenshots (`final-final-home.png`, `usb12-usb12-{open,bright,dim}.png`,
  `usb4-usb4-slider.png`, `usb2-usb2-{battery,cc-tap}.png`, `usb5-usb5-battery.png`,
  `usb-usb-photos-pinch.png`).

## UI automation tool + power-slider flicker diagnosis (2026-12-22 late)

- User reported screen flicker while dragging the shutdown slider. `quick2.log` (after the
  animation settled) shows four `ArcturusEngine[backboardd 35]: refused: a texture: ... pixel
  format 115, usage 0x5 ... Cannot allocate memory` errors: 1344x2816 (30277632 B), 1344x2880
  (30965760 B), 1280x2752 (28180480 B), 1344x2688 (28901376 B). Same log: desktop `fps:` lines
  drop to 30-64 and longest frames 49-89 ms while thermal 79-83 C; `MiniIOMobileFramebuffer`
  reports 0 underruns (scanout never stopped). Memory sample: `free 27, files 1688, programs 2390,
  wired 1823 (69 surfaces 207, ramfs 855), compressor 208 (holding 421) MB; available 1716`;
  `gpu: 9 clients, own 1021 MB, surfaces 330 MB, kept 6 MB; trimmed 399 MB so far`.
- Exact refusal layer (gpuMakeMemory create/prepare vs newBuffer vs IOConnectMapMemory64) is not
  yet confirmed. Diagnostic BoardGPU printf lines are in `auto-build/kernel-auto.bin`
  (`gpuMakeMemory create null`, `gpuMakeMemory prepare failed`, `gemNew ok`, `gemNew newBuffer
  failed`), matched with `ArcturusEngine refused` in the same log.
- Added host->userland command mailbox:
  - `arch/arm64/kernel/loader_return.c`: `loader_live.magic5`, `cmd_seq`, `cmd[120]`;
    `hakios_host_command()` snapshots `SEQ TEXT` with double-read seq.
  - `drivers/board/input.c`: sysctl `kern.hakios.hostcmd` ("SEQ TEXT", read-only).
  - `arch/arm64/boot/src/othercore.c` + `commands.c`: loader `oem sh TEXT` writes the mailbox and
    replies with the new sequence (`INFO`+`OKAY`); also `getvar battery` returns
    `soc_percent voltage_mv current_ma charging`.
  - `userland/userland/src/rwtouch.c`: `rwtouch server` polls `kern.hakios.hostcmd` and runs new
    commands in-process; prints `hostcmd: server ready` and
    `hostcmd: seq N start` / `hostcmd: seq N exit RC`. `button` now accepts chords
    (`button lock volup 1500` for the power menu).
  - `darwin/userland/rc.jobs.auto`: unlock home, start `rwtouch server`.
- New host tool `darwin/tools/marsauto.py`: strict-serial fastboot session (stage/run, wait for
  server, `oem sh` commands with log-framed output, live `oem log` polling, `oem screenshot` ->
  PNG, health checks per CLAUDE.md: Arcturus refused / system app restart / GPU closed / client
  refused / fps summary). Scenario scripts `darwin/tools/uitests/{smoke,power_slider,brightness}.auto`.
  Host command limit kept at 119 UTF-8 bytes; script line `battery MIN` checks
  `kern.hakios.battery_soc`.
- Built test artifacts (not yet run on phone): `auto-build/loader.efi` md5
  `de34f7ccd8266a8df75414e377b13d3c`, `auto-build/kernel-auto.bin` md5
  `793ad1641108a8caee50ec3124c20059` (diagnostic + hostcmd), `auto-build/root26-auto.apfs` md5
  `649bdc62756d764b047eeff857a5f3ed` (rc.jobs.auto + new rwtouch), staged payload
  `auto-build/run-auto.bin` 25332104 B, sealed boot image `auto-build/bootmenu-auto.img`
  201326592 B md5 `51dfe3a2a7d359e26735ffb2827e3929` (same final cmdline). `bootmenu-avb5.img` on
  slot A was NOT touched.
- Battery constraint (user, 2026-12-22): iOS standby drain can exceed PC USB charging and shut
  the phone down (kernel earlier showed `charging=1` but `I=-180 mA` on PC USB; GPS/GPU/120 Hz
  desktop plus thermal). Until iOS standby power is fixed, when battery is low return to Android
  and charge there to at least 20% before booting iOS again; prefer wall charger. Device was off
  and not enumerated at the end of this batch, so UI tests are pending device recovery.

## marsauto review fixes, RG16Uint clear fix, final2 image (2026-12-22 late)

- Review of `darwin/tools/marsauto.py`: fixed `running()`/`stop_and_wait` to parse
  `result: <state>` (`idle/returned/not-started/...` are not running, unknown stays running;
  `getvar result` failure raises); `stop_and_wait` now waits up to 120 s for the `oem stop`
  var_store save (~42 s on this phone), requires a terminal result and verifies
  `product: xnuloader` (mars loader has no idle/resident-empty state; its resident flashboot
  image is kept for the next staged payload). `log_bytes`/`screenshot` check fastboot status
  and `FAILED`, write `.part` then `os.replace`, reject empty/truncated staged data;
  `screenshot` asks `getvar screen` after `oem screenshot` and validates
  `len(raw) == stride * h` (real scanout is 1320x2868 stride 5312, not 1440x3200 / 5280).
  `fb()` checks returncode and `FAILED`, uses UTF-8 replace decode and
  `stdin=DEVNULL`, converts timeouts to RuntimeError. Live-log polling is 1 s with a
  1.25 MB snapshot per poll; `Session` keeps health-relevant lines seen in earlier snapshots so
  ring wrap cannot hide early refusals; empty logs fail health; known crash reports are counted
  but not hard-failed (gpsd/kbd/GeneralMapsWidget loops exist). Script `wait-log` rejects empty
  text, `battery [MIN]` added to docstring and shell, `--script` only on `run`, `--stop` runs on
  failure, `close_log` warnings do not mask errors; dead code/unused fields removed.
- Loader/userland fixes found during real test: `format_into` supports only `%s/%d/%x/%u`;
  `oem sh` reply used `%llu` yielding `(bootloader) llu` -> now `%d` (real reply `(bootloader) 6`);
  `getvar battery` signed formatting fixed; staged payloads need `resident=flashboot.apfs`
  (root md0 with /sbin/launchd), otherwise init panics
  `Process 1 exec of /sbin/launchd failed, errno 2`. Automation boot image uses `--usb` so the
  loader enters USB recovery directly (no boot-menu wait).
- Automated UI tests on phone:
  - `uitest/smoke-home.png`: home screen, battery 50 charging, health PASS.
  - First power-menu test (before Arcturus fix) reproduced 736 `ArcturusEngine` refusals:
    `refused: a pass that only clears: a Clear of RG16Uint: the 2D engine's intermediate format
    for it is not worked out here` (and draws of `std_vert1_lph+brim_init_lph` /
    `variable_blur_vert_lph+brim_jump_lph`), i.e. the shutdown/power menu blur pipeline was
    refused every frame. `graphics/arcturus/src/render.cpp` `clearWords()` only knew 8/16/32-bit
    float and 32-bit uint; `channelsOf()` missed many 1/2/3-channel formats. Fixed per turnip
    `tu_clear_blit.cc` `format_to_ifmt`/`r2d_clear_value`: pure integer 8/16/32-bit targets use
    R2D_INT8/INT16/INT32 with whole-number range checks; 16-bit unorm/snorm quantize into
    R2D_FLOAT32; 8-bit snorm into R2D_UNORM8; channelsOf covers all supported formats.
    Rebuilt `out/ios/libarcturus-engine.a` + `ios26/obj/ArcturusEngine` on Mac.
  - Re-run `power_slider.auto` with the fix: power menu and slider drag complete with
    `refused=0`, 0 `Cannot allocate memory`, health PASS; `uitest/power-menu.png` shows the
    complete 滑动来关机 / SOS / 取消 menu with smooth blurred background, `power-after.png` after
    4 slider drags. The old `quick2.log` ENOMEM texture refusals were not reproduced after the
    clear fix; their retry/refusal loop is gone. BoardGPU printf diagnostics were removed again
    from the final kernel.
- Final2 image built and flashed to slot A:
  - `loader.efi` md5 `b93d4a3962b6aa27c53c215265ad67a1` (oem sh + getvar battery)
  - `kernel-final2.bin` md5 `ace563ee7e3439ae701f4c40178e48ed` (21137072 B, clean)
  - `root26-home2.apfs` md5 `cee5b8f8543a3fee05c8d340ad450208` (ArcturusEngine
    md5 `5c10fd3866813f1ee65ae489513084d9` + rc.jobs.home; flashboot unchanged
    `db35b9be28159f5524b4db544850096e`)
  - `bootmenu-final2.payload` md5 `e2b322e9d8187408e10c95434e3d6f7c`
  - `bootmenu-avb6.img` 201326592 B md5 `cc10ac09f42941dcd8f61d7534ec61ca` (flash slot A via
    Android fastboot, then resident-fix3 `oem setslot a` + `oem reboot`).
  - Normal boot verification: `uitest/final2-home.png` (home, Chinese, battery 36 charging),
    `uitest/final2.log` health PASS: refused 0, system_app_restart 0, gpu_closed 0,
    gpu_client_refused 0, underruns 0, crashes 10 (known gpsd/kbd/GeneralMapsWidget),
    backlight level 600, battery log `SOC=15%, V=3826 mV, I=-178 mA, charging=1`.
- UI automation rerun recipe (from Android): `adb reboot bootloader` →
  `fastboot boot auto-build/bootmenu-auto.img` (USB recovery loader, slot A untouched) →
  `python darwin/tools/marsauto.py run NAME --payload auto-build/run-auto.bin --script uitests/XXX.auto`
  (`auto-build/run-auto.bin` md5 `7ce8a85b873490daa90e3bd609e85180`; `bootmenu-auto.img` md5
  `d2d6e2282d1d7e5e0c9a7edf01c8e0f8`). `marsauto.py run --stop` or next run saves the previous
  log and stops the payload; default leaves iOS running.
- Cleanup: removed obsolete powertest artifacts, quick logs, intermediate auto-build duplicates,
  all `.raw` scanouts and non-key UI logs/screenshots (~0.44 GB Windows); kept final2 release
  files, baseline images, `uitest/{final2-home.png,final2.log,power-menu.png,power-after.png,
  power-before.png,power-slider.log}`, and `auto-build/{bootmenu-auto.img,run-auto.bin,
  root26-auto.apfs}`. Device was returned to Android (slot B) at 27% USB charging per the
  low-battery rule; slot A holds the final2 image (active slot B until next `oem setslot a`).

## Physical volume/power keys enabled (2026-12-22)

- Root cause: `arch/arm64/boot/dts/mars/board.dts` `features` did not include
  `"buttons-pmic"`, so `drivers/board/buttons.c` refused to start even when requested; the final
  cmdline also explicitly carried `buttons=0`.
- Fix: added `"buttons-pmic"` to mars `features` (kernel rebuilt, `board_table.h` now has
  `HAKIOS_HAS_BUTTONS_PMIC` for mars) and changed cmdline `buttons=0` -> `buttons=1`.
- Real-device verification (`uitest/buttons-final.log`): PMIC arbiter v5 0x50020000 512
  channels; PON channel 83 PMK8350 power-on block type 0x1 subtype 0x9 (generation 3: power
  bit7, volume-down bit6); GPIO6 channel 116 PM8350 type 0x10 subtype 0x11 input pull-up enabled;
  all three keys `released`, `step 5: watching power volume-up volume-down, every 16 ms`;
  7506 reads with 0 failed. Backboardd already forwards HAKIOS_BUTTON_LOCK/VOLUME_UP/VOLUME_DOWN
  from `/dev/hakios-touch` to consumer HID (verified earlier with synthetic `rwtouch button`).
- New final image flashed slot A: `bootmenu-avb7.img` md5
  `992487e9ab0edfe05e16b8c1f547b669` (payload `bootmenu-buttons.payload` md5
  `e1411054f49f6afec10d84f0f1c394d5`, kernel `kernel-buttons.bin` md5
  `ac13c60aad02cced7d95d1e90b706afb`); normal boot reached iOS home and device left in iOS
  running state for physical key test. No presses were injected by the host (physical press check
  needs a finger on the phone).

## marsauto suite automated test run (2026-12-22)

- Offline: `python darwin/tools/marsauto/tests/test-tools.py` 12/12 PASS. Auto-build artifacts
  rebuilt with the final buttons=1 cmdline and current loader:
  - `auto-build/run-auto.bin` 29526224 B md5 `75c210405ce264e5cf560087bf52d151`
    (sha256 `cb2a5740f0a4b6175583869a4070dfec70742c1cd8bd252dfc03be77c4a2167d`; kernel
    `kernel-buttons.bin`, ramdisk `root26-auto.apfs`, resident `flashboot.apfs`, cmdline buttons=1)
  - `auto-build/bootmenu-auto.img` 201326592 B md5 `70259fc1ca1a8e7707a90dfe7fa2d5fd`
    (rebuilt with new loader; RAM boot via `fastboot boot`, slot A untouched)
- Loader preflight bug found and fixed: idle USB recovery/menu had never called `charger_start()`
  (it was only in `run_kernel()` when `battery=1`), so `cycle.py`'s battery gate read
  `battery: -1% ...` on a fresh loader. `arch/arm64/boot/loader.c` now calls `charger_start()`
  after `parse_payload()` when the payload cmdline requests `battery=1`. `arch/arm64/boot/src/charger.c`
  now judges the firmware gauge with the kernel's `drivers/board/battery_core.h` rules (the gauge
  reports a stuck 15% while the cell voltage is at 42-45%); valid/estimated flags only set when
  a gauge or voltage reading exists. `loader.efi` md5 `855aa6aaa05711e92b0c6724779d79c2`.
  Fresh RAM boot now reports e.g. `battery: 42% 3857 mV -229 mA charging=1` and the byte-for-byte
  same SOC in iOS (`kern.hakios.battery_soc = 42`). Slot A `bootmenu-avb7.img` still carries the
  previous loader (`b93d...`); rebuild/flash a new slot A image before menu-path runs.
- `cycle.py ui-full` (scripts smoke/brightness/power_slider): health PASS (`refused=0`,
  `system_app_restart=0`, `gpu_closed=0`, `gpu_client_refused=0`, `underruns=0`, crash=14 known)
  and `smoke-home.png` passed. Script defects found on screenshot review:
  - `brightness.auto` tapped 0.5/0.48 expecting Display & Brightness; on mars that opened Battery
    (or Settings' restored page), so backlight stayed 600 and the slider was never exercised
    (the test still reported PASS).
  - `power_slider.auto` waited 3 s after the chord; the first power-menu frame was still animating.
    Changed to 6 s (still affected by the flicker below).
- Fixed `brightness.auto` against actual screenshots: back to Settings root, pull list to top
  (two downward drags), scroll Display & Brightness into view (drag 0.80->0.68), tap 0.5/0.685,
  then drag the actual knob 0.52->0.80->0.28->0.555, read `hw.backlight.level` at each step,
  `kill Preferences` at the end. Live verification on device:
  `hw.backlight.level 600 -> 964 -> 119 -> 630`, screenshots `brightness-slider-{high,low,restored}.png`.
- Power menu visual defect remains: health reports `refused=0` and GPU logs show 0 underruns and
  120 fps, but the top "滑动来关机" slider flickers between complete and missing (only the empty
  track, knob/text gone) on screen and in screenshots. Live burst over 10 shots gave knob/text
  pixel stats alternating: `(6821,503,1404)` complete vs `(999,0,0)` missing; repeated at ~1 s
  intervals over home, lock screen and Settings. Evidence:
  `uitest/flicker-powermenu-visible.png`, `uitest/flicker-powermenu-missing.png`,
  `uitest/power-menu.png`; `uitest/burst.log`. This is still open (not a test-tool issue).
- `ui-full2` ran the fixed `power_slider.auto` and produced `ui-full2.report.txt` (health PASS,
  all scheduled shots present) but the brightness script in that run still landed on Siri (scroll
  step not yet fixed), and the power-menu screenshot still caught the missing-slider phase;
  therefore that PASS is not a full acceptance. The corrected brightness script has not been
  re-run as a complete `cycle.py` round yet.
- Device battery dropped to **10%** in Android (slot B) while iOS rounds/live debugging ran on
  PC USB; per the low-battery rule testing stopped immediately and the device was left in Android
  on USB charging. Do not boot iOS again until Android reports >= 20% (prefer wall charger).
  Cleanup: removed live/nav/burst burst intermediates, old invalid brightness screenshots and
  duplicate logs; kept ui-full2 report/manifest/log, key screenshots and flicker evidence.

## Power slider flicker follow-up (2026-12-22, paused on battery)

- New loader (855a...) RAM boot + `cycle.py flicker-debug --script smoke.auto` PASS: health refused=0,
  `kern.hakios.battery_soc = 49`, home screenshot correct.
- Live check of `oem screenshot`: it stages a pointer to the last-shown window-server surface, not
  a copy; two `get_staged` reads of the same staged screenshot 0.36 s apart returned different
  top-slider text pixels (dark-pixel stats 479 vs 1327) while knob pixels stayed full. So still
  screenshots of the power menu race with WindowServer drawing/rotating its 3 surfaces; they cannot
  by themselves prove panel flicker.
- To measure what the panel actually shows, built `auto-build/run-record.bin` (same kernel/ramdisk/
  resident + cmdline `rec_secs=300 rec_start=0 rec_mb=480 rec_step=8 rec_ring=1`) and temporary
  `record_menu.auto` (open power menu, wait 20 s, 4 drags, wait 8 s), to be run with `cycle.py --stop`
  and then `fastboot oem recording` + `get_staged`; `tools/recording.py` or frame tags
  (surface id + drawn submission in frame->nanoseconds top bits) will show whether displayed frames
  actually lose the top slider.
- Device battery collapsed to **1%** in Android right after returning from the short iOS session
  (voltage 3668 mV, then 3850 mV; Android Dozing, USB powered true, status 2). Per the low-battery
  rule all iOS work stopped; the recording experiment is pending a charge to >= 20% (prefer wall
  charger). No further device commands were sent after confirming Android charging.

## Power slider flicker resolved: display frames are complete, screenshot read was racing (2026-12-22)

- Two kernel screen recordings (`rec_secs=90 rec_step=8 rec_ring=1 rec_mb=480`, `record_menu.auto`:
  open power menu, hold 20 s, four slider drags, stop) were captured and analyzed
  (`uitest/flicker-recording2.bin`, 2840 frames, 24.46 s, downsampled 165x358).
- Recording result: every recorded frame (all 2840) has the top slider knob/icon and SOS slider
  present in the expected place while the menu is static; frames alternate only among the three
  WindowServer surfaces (sid 1/3/17), all with the same complete content. During the drags the
  real UI animation is captured: knob leaves the left region, the label fades out, the whole
  power menu dims; it then returns to the complete static menu. No frame drops the top slider while
  the menu is idle/complete; `refused=0`, 0 underruns, 120 fps.
- The apparent flicker in `oem screenshot` bursts was a **capture race**, not display flicker:
  `oem screenshot` stages a pointer to the last-shown WindowServer surface without copying/pinning
  it. Two `get_staged` reads of the same staged screenshot 0.36 s apart gave different text pixels
  (dark 479 vs 1327). The user-visible flicker reported originally was the `Clear of RG16Uint`
  refusal loop, fixed by the `render.cpp` clearWords/channelsOf change; the displayed frames are
  now complete (this recording proves it). `power_slider.auto` screenshots can still catch a
  mid-redraw partial frame on glass/animated UI; visual review of animated/glass screens should
  use kernel recording (`rec_secs`, `oem recording`) rather than a single staged-pointer screenshot.
- Kept evidence frames `uitest/record-frame-static.png`, `uitest/record-frame-drag.png`; old
  screenshot-race examples renamed `uitest/screenshot-race-visible.png` /
  `uitest/screenshot-race-missing.png`. Removed the 2x503 MB recording binaries, temporary
  `run-record*.bin`, `record_menu.auto`, stats dumps and intermediate debug reports.
- Device returned to Android slot B at 30% USB charging after the stop drain; no further iOS boot.

## Wi-Fi WCN6851/QCA6490 fixed and verified with iOS 26 userland (2026-12-22)

- Firmware start (`respond_mem` -> 316 ms RDDM) root cause: `kernel/lx/src/lx_base.c`
  `linux_dma_alloc_coherent()` only page-aligned IOVAs, while Linux arm64 IOMMU DMA gives the
  two QMI firmware DDR windows power-of-two IOVA alignment/reservation (`iommu_dma_alloc_iova`:
  `< 128 KiB` reserved rounded to next power of two, alignment always `roundup_pow_of_two(pages)`).
  Implemented that rule: firmware windows become `0xa1000000` (0x5e0000) and `0xa1800000`
  (0x3a0000) as on Android/Linux; full QMI/BDF/regdb/M3/WMI init and scan now pass.
- QCA6490 profile brought over from the hardware-validated mars port:
  - `kernel/lx/ath11k-patches/qca6490-ce.patch` (new): QCA6490 host/target CE tables
    (CE2 3200 B, host CE0/CE4/CE1/CE2/CE5 entry limits, CE7 disabled) and externs.
  - `wcn6851.patch` hw1.1 block now uses those CE tables and disables `internal_sleep_clock`,
    `global_reset`, `idle_ps`, `supports_sta_ps`, `supports_suspend`; keeps `num_vdevs=3`.
  - PCIe pool 80 MB with 48 MB rings and 4096 B slots (fits DP/CE link-descriptor rings plus
    3200 B CE2 WMI skbs).
- Peer create timeout (`ath11k_peer_create` waited 3 s, no HTT peer map) root cause was the test
  boot-arg `wifi_mac`, which had been set to the AP BSSID from an Android dmesg line. The vdev's
  own address equaled the peer address: firmware sent `WMI_PEER_CREATE_CONF_EVENTID` (0x601a) but
  never HTT `PEER_MAP`. With `wifi_mac=8c:aa:ce:b7:1f:ec` (phone's persisted
  `/mnt/vendor/persist/wlan_mac.bin` = `wlan0=8caaceb71fec`) firmware sends the HTT peer map
  at once, then auth/assoc, WPA2 4-way handshake, key install, and
  `lx: THE NETWORK IS JOINED: frames can pass`.
- `drivers/board/apple80211.c` updated to the iOS 26 contract (from the mars iOS 26 port):
  908-byte `ASSOCIATE` layout (both 16.5 and 26 accepted), correct payloads for POWER / SSID /
  BSSID / LINK / ASSOC_DONE / LQM (0x1d8), event filter (request 564), per-buffer scan-result
  readers and 2272-byte scan result with timestamp, scalar RATE/MCS, PHY_MODE, RSSI/NOISE/
  CURRENT_NETWORK/CHANNELS replies; logs routed through `hakios_say` (`net.c`, `sta.c`,
  `apple80211.c`). `lx_bus.c` debug mask trimmed (no per-IRQ PCI log flood).
- Real-device evidence (serial log excerpts; raw logs removed after this summary):
  - Test boot with `net_test wifi waitaddr en0 90 resolve example.com fetch https://example.com/`:
    `wifi: THE RADIO IS UP, 3.6 s after the kernel began on it`;
    `lx: THE NETWORK IS JOINED: frames can pass`;
    `apple80211: the station says: a join is over, 0` / `the link, 1`;
    `net_test: wifi: en0 is there after 0.0 s`;
    `net_test: wifi: configd has a network service for en0 after 6.9 s: it configures it itself`;
    `net_test: en0: flags 0x8843 up running, type 0x6, address 8c:aa:ce:b7:1f:ec`;
    `net_test: en0: inet 192.168.0.104 netmask 255.255.255.0`;
    `net_test: resolve example.com, 0.08 s: 104.20.23.154 172.66.147.243`;
    `net_test: fetch https://example.com/: status 200, 577 bytes in 25.25 s, title "Example Domain"`;
    `hostcmd: server ready` (rwtouch server up).
  - Final clean boot (log excerpt) + kept screenshot `tmp-wifi/wifi-connected-home.png`: `THE RADIO IS UP` 3.6 s,
    `THE NETWORK IS JOINED`, `apple80211: ... a join is over, 0` / `the link, 1`, DHCP/ARP for
    192.168.0.104, `hostcmd: server ready`, home screen with status-bar Wi-Fi icon; device left
    running in iOS desktop at 34% (loader `battery: 34% 3822 mV -224 mA charging=1`).
  - Artifacts (auto-build/): `kernel-auto-new.bin` 21740504 B md5 `e3dc208d3c0c713bdac5e7bfadd1e2fc`
    sha256 `b7ca9e12fec7c2f38cb0cb0d82ed3784da2a20c67763fabe6e173efaaa32c079`;
    `root26-auto-new.apfs` 14893056 B md5 `0967d41262f84ef8ddaf5e3fc2d0e329`
    sha256 `682f8fa94e81e21c8de5c9cff838a855035efb5694b97554b1830f874f048fe3` (rebuilt with
    `RC_JOBS=darwin/userland/rc.jobs.auto` and `/fw/network`); `run-stage2l.bin` 40828464 B md5
    `20f425c91d3dff09f5eaf66c48608cb8` (cmdline has the corrected `wifi_mac`).
- Leftover issue observed but outside Wi-Fi: opening Settings on this root image gives a blank
  white page (`MiniIOSurface: create failed 0xe00002bd` for 448x448 formats); Wi-Fi itself is
  verified by net_test DNS + HTTPS 200. Settings blank was not investigated in this batch.

## Wi-Fi LAN download speed test (2026-12-22)

- Test: temporary root image (`RC_JOBS` with `net_test wifi waitaddr en0 90 show reach
  192.168.0.110 tcp 192.168.0.110 18080` x3), same kernel/ramdisk content and final cmdline;
  Mac `192.168.0.110:18080` served one 64 MiB (`67108864` B) zero file over HTTP/1.0; host
  reference download from the same server: 64 MiB in 2.81 s (23.9 MB/s).
- Phone (`en0 8c:aa:ce:b7:1f:ec`, `192.168.0.104`) reach `192.168.0.110: flags 0x20002:
  reachable, direct`; `tcp 192.168.0.110 port 18080` connected in 0.01-0.03 s. Server log saw
  three `GET / HTTP/1.0` 200 requests from `192.168.0.104`.
- Three transfers, each `67109069 bytes` received (64 MiB + ~205 B response headers):
  `7.62 s` (8.81 MB/s, 70.5 Mbit/s), `19.15 s` (3.50 MB/s, 28.0 Mbit/s), `6.92 s`
  (9.70 MB/s, 77.6 Mbit/s); combined 33.69 s, average 5.98 MB/s (47.8 Mbit/s). Mid-transfer
  variation was on the phone side; host->Mac link stayed at 23.9 MB/s.
- Battery: loader reading fell from 34% (3822 mV, -224 mA) before the run to 15% (3692 mV,
  +881 mA, charging=1) during it (the earlier log still had 6 repeated pre-existing `gpsd`
  crashes, same as baseline). Per the low-battery rule the speed test stopped there: `oem stop`
  returned in 56 s (`result: returned 791858 0`), then `oem android` switched to Android `_b`
  (adb online in 16 s). Android `dumpsys battery`: level 15, USB powered, status 2 (charging),
  max charging current 500 mA, 3677 mV; device left in Android charging, do not boot iOS until
  Android reports >= 20%.
- Kept screenshot `tmp-wifi/wifi-speed-home.png` (iOS desktop, Wi-Fi icon, 15 charging).
  Removed temporary speed-test root/payload/logs, stopped the temporary Mac server, restored
  Mac `root26-darwin.apfs` md5 `0967d41262f84ef8ddaf5e3fc2d0e329` and `flashboot.apfs` md5
  `db35b9be28159f5524b4db544850096e`.

## Safari LAN download test on 192.168.0.108 (2026-12-22)

- Requested Wi-Fi network was configured in `firmware/mars/fw/network` (same md5
  `07c8c1f2061420ee0681fcefe31f46f7` as the existing file) and the root image rebuilt with it.
  Test root md5 `ff63537375ed8f9a24a0a1d10e9aec28`: standard binaries plus a locally compiled,
  signed `battery_test` (`com.apple.springboard.opensensitiveurl`) passed via `EXTRA_BIN`, and
  `rc.jobs` ending in `/hakios/bin/battery_test open http://192.168.0.108:18081/` then
  `rwtouch server`. Payload `run-safari.bin` md5 `c2d9cd7436d844aebc534c8f5689e23f` with the
  same kernel and cmdline. Windows host ran a Python HTTP server on `192.168.0.108:18081`
  serving a mobile page and a 256 MiB (`268435456` B) attachment.
- iOS: `THE RADIO IS UP` 3.6 s, `THE NETWORK IS JOINED: frames can pass`,
  `battery_test: SpringBoard was asked to open http://192.168.0.108:18081/: it does`;
  server log received `GET /` then `/lan-256m.bin` from `192.168.0.104` with UA
  `Mozilla/5.0 (iPhone; CPU iPhone OS 18_7 like Mac OS X) AppleWebKit/605.1.15 ... Version/26.6.1 Mobile/15E148 Safari/604.1`.
  Screenshot `tmp-wifi/safari-lan-page.png` shows the page in Safari.
- Safari download flow: first tap dismissed Safari's bookmarks/share hint, second tap opened
  the confirmation "你要在 192.168.0.108 上下载 lan-256m.bin 吗？", tapping 下载 transferred the
  file; downloads list screenshot `tmp-wifi/safari-lan-done.png` shows `lan-256m.bin` with
  checkmark and `268.4 MB/268.4 MB` complete.
- Throughput from Safari (server-side bytes/time, no `net_test` 256 B reads):
  - First run: GET 18:02:12, confirm tap to server DONE ~24 s, ~11 MB/s (~90 Mbit/s).
  - Second run with epoch timestamps: confirm tap at epoch `1797933991.163` (18:06:31.163),
    server DONE at `1797934027.119` (18:07:07.119) = 35.956 s for 256 MiB
    -> 7.47 MB/s (59.7 Mbit/s). Progress was uneven: first 128 MiB at ~3-11 MB/s
    (32 MiB chunks taking 5.6-11.3 s), last 128 MiB at ~1.03 s per 32 MiB (~32 MB/s, ~260 Mbit/s).
  - So Safari confirms real iOS Wi-Fi throughput is roughly 60-90 Mbit/s, matching the old
    net_test numbers; the 256 B read buffer was a measurement bug, but not the main cap.
    Android on the same AP reports `Link speed: 2401Mbps`, `RSSI: -27`.
- Stability issue after the test: `rwtouch button home` produced a black spinner screen;
  `ps` showed SpringBoard pids changing 619 -> 660 -> 667, wifid logged repeated
  `Client SpringBoard terminated`, and the live log had 2x
  `ArcturusEngine[backboardd 35]: refused: a buffer over the caller's memory at ... of 540672 bytes ... Input/output error`
  (health refused=2). Per the health rule payload was stopped: `oem stop` returned in 57 s
  (`result: returned 1540145 0`), product `xnuloader`.
- Battery: Android reached 20% charging, was booted to loader/ iOS; loader/kernel voltage-estimate
  reading said 41% (3853 mV, -238 mA, charging=1) during the whole Safari session, but after
  `oem stop` loader reported 15% (3665 mV, +751 mA) and Android `dumpsys battery` reported
  **level 1%**, 3659 mV, USB powered, status 2, 500 mA max; screen was awake after boot and
  Android then went `Dozing`. Device left in Android `_b` charging; do not boot iOS again until
  Android reports >= 20%.
- Cleanup: stopped Windows HTTP server and removed its page/file/log/temp server; restored Mac
  baseline `root26-darwin.apfs` md5 `0967d41262f84ef8ddaf5e3fc2d0e329`, `flashboot.apfs` md5
  `db35b9be28159f5524b4db544850096e` and `etc/rc.jobs`; removed test root/payload/raw logs;
  kept `tmp-wifi/safari-lan-page.png` and `tmp-wifi/safari-lan-done.png`.

## APFS data volume on flash: /dev/ufs_darwin_data (2026-12-22)

- Root cause of `/dev/rufs_darwin_var` O_RDWR EROFS: generic ufs loop already creates
  `/dev/ufs_darwin_var` / `/dev/rufs_darwin_var` for GPT partition `darwin_var` (minor = GPT
  index), so the kernel's pseudo data-volume device (minor `UFS_VAR_MINOR = 160`) failed with
  a name clash; init opened the GPT node, which is not the write window. Fixed by renaming the
  pseudo device to `/dev/ufs_darwin_data` / `/dev/rufs_darwin_data`
  (`drivers/board/ufs.c`, `init/init.c`, `userland/userland/src/apfsrw_test.c`,
  `tools/apfs/mkvarapfs.py`, `darwin/userland/root26-darwin.sh`). ufs.c also logs the data
  volume geometry through `hakios_tl`: `blocks 3145728..6291455 (12288 MB)`.
  Layout confirmed from GPT: `darwin` = sda35 LBA 55552768..61844223 (24 GiB), `darwin_var` =
  sda36 LBA 47155968..55544575 (32 GiB), `darwin_nvram` = sda37 LBA 55544576..55552767 (32 MiB).
  var_store slots sit at darwin offset 8 GiB (block 2097152, 2 slots x 2 GiB), so the APFS window
  from block 3145728 does not overlap them.
- MiniIOSurface/SpringBoard instability root cause: with `/private/var` on ramfs, every 2 MiB
  ramfs slab goes through `kmem_alloc(KMA_PAGEABLE|KMA_DATA_SHARED)` guard-object chunks, which
  exhausts the scarce DATA_SHARED kernel VA (112 GiB, 37-bit pointers) together with surfaces;
  `kmem_find_space` returns `KERN_NO_SPACE (3)` -> `IOBufferMemoryDescriptor::inTaskWithOptions`
  returns NULL -> `MiniIOSurface: no memory for ... (56 surfaces, 208 MB in use)` loop and
  SpringBoard restarts. With the APFS data volume on flash ramfs is 0 MB, the message drops to 0
  occurrences and SpringBoard keeps pid 30.
- `init` rebuilt by hand must be re-signed (`ldid -Cadhoc -S`): unsigned init panicked with
  `unexpected exec of non-platform binary: /hakios/sbin/init: com.hakios.demo [36]`.
- Diagnostic kernel runs (`0099-diag.patch`, removed afterwards; xnu tree clean, series back to
  0001..0007):
  - run2: `the data volume made on the flash: 3145728 blocks (12288 MB), 3 runs ... written`,
    then init unsigned panic.
  - run3 (signed init): first mount `on the flash (APFS, read-write)`; `ramfs 0`; `MiniIOSurface:
    no memory` 0; SpringBoard pid 30 stable; `var_store: ... nothing to watch`; `application
    snapshots as JPEG`; verify3.auto passed; health refused/system_app_restart/gpu_closed/
    gpu_client_refused all 0; battery 81%. Fresh container has default English and no old prefs
    (explains the earlier "变成英文").
  - Early-boot leftover diagnostic: `kmem diag: alloc_guard failed kr=3 size=18874368 mask=3fff
    flags=10080 map=... rid=0 min=0 max=0` and `IOBMD diag: alloc failed ... options=413`
    (`kIODirectionInOut | kIOMemoryPhysicallyContiguous | kIOMapWriteCombineCache`, 18 MiB
    flip buffer from `MiniIOMobileFramebuffer::flipStart`). At that early IOKit probe
    `startup_phase < STARTUP_SUB_KMEM` / map != kernel_map, so `kmem_apply_security_policy`
    leaves DATA_SHARED range_id 0 and guard allocation fails; non-fatal (falls back to direct
    framebuffer), not fixed in this batch. `vm_map_create_upl error=2` lines are also non-fatal.
- Clean kernel rebuild (diag patch removed, no diag strings in binary):
  `auto-build/kernel-apfs.bin` 21740504 B md5 `605ecdd31c4a9d0516277c4b6b41707f`;
  root `auto-build/root26-apfs.apfs` 14905344 B md5 `b74b6185f8a13345ddab009f43240805`
  (signed init md5 `eec03a3f21dfd25c9d10bcb983d344fd`, 87696 B). Mac working
  `ios26/root26-darwin.apfs` is the same b74b image; Wi-Fi baseline `0967d412...`
  (`auto-build/root26-auto-new.apfs`) and `flashboot.apfs` `db35b9be...` kept unchanged.
- run4 (`var_apfs=format var_store=1`, clean kernel): format then restore old store:
  `var_store: slot 1: generation 58 of 1797766230 seconds, 33702 entries, 985980704 bytes`,
  `var_store: 12400 directories, 8538 files (977943760 bytes), 119 links back in /private/var`,
  `LaunchServices' database kept (4 files ...)`, `the data volume on the flash (APFS) from now
  on: moved in`; ready 96 s; battery 92%; health refused/system_app_restart/gpu_closed/
  gpu_client_refused 0 (crash 5 = pre-existing gpsd signal 6, same pids pattern as run3);
  Chinese UI and Safari's 192.168.0.108 LAN Speed Test page restored from the old var_store.
  Kept screenshot `tmp-verify/apfs/evidence/apfs-store-restored-cn.png` (also earlier fresh
  APFS home `apfs-fresh-home.png`).
- run5 (clean kernel, plain `var_apfs=1`, second boot): `-- the data volume: on the flash
  (APFS), as the last boot left it --`, mount ok, `var_store: ... nothing to watch`, ready 82 s,
  battery 83%, `MiniIOSurface: no memory` 0, SpringBoard[30] stable, health 0 except pre-existing
  gpsd crash 6; Safari page persisted across reboot (screenshot
  `tmp-verify/apfs/evidence/apfs-persisted.png`). `oem stop` returned `result: returned 657471 0`,
  product `xnuloader`; `oem android` booted Android with battery level 76% charging.
- Cleanup: stopped Windows HTTP server on 18081; removed Mac diag patch backup, kernel-diag*.bin
  and `/tmp/hakios-verify`; removed `tmp-verify/apfs` payloads/logs/scripts and `tmp-verify/diag`,
  keeping only the three evidence PNGs (2.5 MB total).

## Safari IPA download + TrollStore install + reboot persistence (2026-12-23)

- FileProviderResolver `Unable to retrieve home URL` (SIGTRAP, BRK #1) root cause: APFS
  fs type number `0x61706673` made `vfs_getnewfsid()` compute `nblkdev + vfc_typenum`
  (`24 + 0x61706673`), low byte `0x8b` -> negative `st_dev` (`0x8b000001`); Swift's
  `+[NSURL fp_homeDirectoryPathForUserID:]` path check treats `st_dev < 1` as fatal.
  Fixed in `kernel/patches/0007-vfs.patch` (`bsd/vfs/vfs_conf.c`): `FT_APFS = 24`,
  `FT_RAMFS = 25`, `fstypenumstart = FT_RAMFS + 1`. On-device
  `stat /var/mobile` -> `dev 805306370 (0x30000002)`.
- `rwtouch` gained `mv OLD NEW` and `stat PATH`; `userland/userland/src/rwtouch.c`
  rebuilt (90880 B, entitlement-signed) into `root26-fix5.apfs`.
- Acceptance path with tweak-box.com direct IPA (`https://tweak-box.com/files/iTransmission.ipa`):
  Safari popup `你要下载“iTransmission.ipa.zip”吗？` -> tap `下载` -> Files Downloads gets
  `iTransmission.ipa.zip` (7,216,171 B, complete IPA despite `.zip` name) -> `mv` to
  `iTransmission.ipa` -> TrollStore `+` / `Install IPA File` picker -> Install
  (`com.ioshomebrew.itransmission` 5.0, 7.2 MB) -> launch shows Transfers UI and
  "Hey! Hello, and enjoy downloading!" alert (screenshot viewed live) -> `oem stop`,
  reboot same payload `run-fix9.bin`, launch again shows Transfers UI (viewed live).
- Also verified modern CyPwn IPA `https://ipa.cypwn.xyz/ipas/TS.Notes_0.1.ipa`:
  Safari saves `.ipa` directly (Content-Type octet-stream), TrollStore installs
  `com.swiftsphere.notes`, app shows "Welcome to TS.Notes", survives payload reboot
  (`c1..c7.png`).
- Negative compatibility checks (old tweak-box IPAs): `nds4ios`/`gba4ios` fail at launch with
  missing `/usr/lib/libstdc++.6.dylib`; Filza 3.5 fails with missing `_OBJC_CLASS_$_MLTrackImport`.
  iphonecake.org serves only an AppCake mobileconfig, no direct `.ipa` link.
- Files Downloads retained successful IPAs (`iTransmission.ipa`, `TS.Notes_0.1.ipa`);
  leftover `.download` placeholders and `nds4ios 2.ipa` extraction dir are test debris.
- Battery: before run Android level 25% charging; during run iOS estimate showed 61% then 15%
  after reboot. Immediate `oem stop` + `oem android`; Android reported level 25% charging.
  Evidence kept under `tmp-troll/live/` (`c1..c7.png`, `fl1..fl7.png`, `ts_open.png`,
  `ts_pick.png`, `ts_pick2.png`, `ts_inst.png`, `ts_inst2.png`, `ts_done.png`); the
  iTransmission launch/reboot screenshots were viewed live and not retained after cleanup.

## Safari / Notification Center frame-by-frame recording and flicker fix (2026-12-23)

- User reported intermittent flicker when opening Safari, pulling down Notification Center
  (`swipe 0.2 0.003 0.2 0.6`) and closing it. Used kernel screen recording
  (`rec_secs=10..30 rec_start=65 rec_step=8 rec_mb=192..256`, then `oem recording` +
  `get_staged`), no `glframes` for memory-pressure-free runs.
- Clean captures: 513 / 519 / 648 / 989 frames (165x358). Frame-by-frame sheets confirm every
  transition is complete: Safari launch zoom, NC pull-down (Safari card pushed down, grey
  backdrop, wallpaper/clock), NC hold, home-button close (NC shrinks, Safari card expands),
  and repeated open/close cycles. No isolated whole-screen flash, black frame, or backwards
  picture in the recordings; `refused=0` in 256 MB clean runs. A 320 MB recording run caused
  back-to-back `ArcturusEngine refused ... Cannot allocate memory` (30 MB textures) at the
  end, an artifact of the recording's contiguous 320 MB allocation, not of normal UI.
- Display driver stats showed the remaining intermittent race: during the NC action windows
  logs had `1 swaps came before the GPU work of their surface, 1 of them shown without it`
  (earlier captures) and recording tags showed the same surface/drawn pair repeated for one
  tick, e.g. frame 169 at 4.325 s in run 1, frames 161/299/309 in run 2, frame 167 in run 3.
  Some same-tag frames still had changed pixels (e.g. frame 299 diff 2.67, frame 413 diff
  2.63), showing the old kernel marked `surface->drawn` after `hakios_gpu_submit()` had
  already written the ring doorbell, so the GPU could write a surface before the display
  driver saw the new mark and wait for it.
- Kernel fixes (Windows + Mac synced, built `kernel-rec.bin` 21756952 B md5
  `ac316bba056dbe46491a63a9446a98e1`):
  - `drivers/board/adreno.c` + `include/board/input.h`: `hakios_gpu_submit()` takes a
    `before_send(fence, arg)` callback and invokes it after building the ring but before
    `ring_send()`.
  - `drivers/iokit/BoardGPU.cpp`: `HakiosGPUUserClient::markDrawnBeforeSend()` marks the
    written IOSurface `drawn` fences before the GPU is kicked (with `dmb ish`); the post-submit
    loop only records `b->fence`.
  - `drivers/iokit/MiniIOMobileFramebuffer.cpp`: tracks `fFrontDrawn`; if a stale wait times
    out for layer 0 and its last submission is older than the picture on the panel, the swap
    is dropped (`fStatStaleDropped`, counted as lost) instead of flashing the panel back;
    the 5 s log now prints "shown without it, N older pictures dropped".
- Verification on fixed kernel: clean boot + recording twice (`run-recfix` / `run-recfix2`):
  519-frame and 648-frame captures, transitions complete, `0 older pictures dropped`; one
  duplicate stale tick still counted where the stale surface's fence equaled the current
  front (same picture, no backwards flash). 30 s stress capture (989 frames, 10 NC cycles):
  all cycles complete, log had 0 older dropped and 2 harmless equal-front stale ticks;
  `ArcturusEngine refused ... Cannot allocate memory` appeared only with the 192 MB
  recording allocation active.
- Clean fixed-kernel payload `tmp-troll/run-fix10.bin` (kernel-rec.bin + root26-fix5.apfs +
  x-resident.bin, normal cmdline without rec args) booted to iOS; health refused 0,
  system_app_restart 0, gpu_closed 0, gpu_client_refused 0, battery_soc 59. Device left in
  iOS running state. Evidence kept: `tmp-troll/live/{s2_open1.png,s2_close1.png,sheet1.png,
  s2_b.png,fix3_a.png,fix3_b.png,f158.png,f195.png}`; raw recordings and logs removed.

## Safari + loaded page Notification Center flicker root cause: SMMU page tables (2026-12-23)

- User clarified: wait for Safari webpage to fully load before recording; manual operation still
  flickered on the previously left iOS boot. Re-recorded after `open com.apple.mobilesafari`,
  12 s wait and a loaded-page screenshot (`preloaded.png`, page fully rendered), then NC
  pull-down / close cycles: 513/519/648/965/717 frames clean transitions, no isolated
  whole-screen pixel flash. Kernel recording itself changes memory pressure, so normal-boot
  behavior was also checked without recording.
- Normal boot (no rec args), loaded Safari page, 8 NC open/close cycles reproduced 23
  `ArcturusEngine[backboardd 34]: refused: a texture: 1344x2944/1320x2868/... pixel format 115,
  usage 0x5: the driver gave no buffer of ~30 MB: Cannot allocate memory` (also 5 in 3 cycles).
  This is the visible flicker source: NC backdrop textures fail to allocate under normal
  direct-scanout operation with the loaded page.
- Kernel diagnostic (`hakios_tl`: `gemNew <size> -> <ret>`): refused textures correspond to
  `gemNew -> 0xe00002bd` (`kIOReturnNoMemory`); memory descriptor creation succeeds and
  `newBuffer` fails because `space_map` -> `space_new_table` hit `SPACE_TABLES 1024` (struct
  `gpu_space` fixed table array; 1024 x 2 MB = ~2 GB, while `GPU_ADDRESSES_SIZE` is
  `0xe0000000` = 3.5 GB and live+kept GPU buffer addresses span/fragment over it). No
  `space_new_table` returns `NULL`, allocation fails, texture refused.
- Fix: `drivers/board/adreno.c`: raise `SPACE_TABLES` from 1024 to 2048 (3.5 GB needs 1792
  level-3 + 4 level-2 + root = 1797 tables, so 2048 covers the whole GPU VA space).
  Diagnostic `hakios_tl` lines and `rec_scan` were removed before the final build.
- Verification with `SPACE_TABLES 2048`: 8 loaded-page NC cycles -> 0 `refused: a texture`,
  0 `Cannot allocate memory`, 0 `gemNew` failures (203 large allocations), display stats all
  `0 swaps came before the GPU work`, 0 older dropped. Final clean kernel build
  `kernel-space.bin` 21822488 B md5 `2b3d93f17a1541bfffeffc1f218de72c`; payload
  `tmp-troll/run-fix11.bin` (kernel-space.bin + root26-fix5.apfs + x-resident.bin, normal
  cmdline) booted iOS; health `refused=0`, `system_app_restart=0`, `gpu_closed=0`,
  `gpu_client_refused=0`, `underruns=0`, `battery_soc=35`. Device left in iOS running state
  (Safari loaded page, Notification Center cycles complete).
- Earlier fixes retained in the same kernel: `hakios_gpu_submit()` before_send callback marks
  IOSurface `drawn` before `ring_send()` (`adreno.c`/`BoardGPU.cpp`), and stale old layer-0
  pictures older than `fFrontDrawn` are dropped instead of flashed back
  (`MiniIOMobileFramebuffer.cpp`, `fStatStaleDropped`).
- Evidence kept under `tmp-troll/live/`: `preloaded.png`, `scan_pre.png`, `normal_pre.png`,
  `scan_a.png`, `scan_b.png`, `rec5_a/b/c.png`, `s2_open1.png`, `s2_close1.png`, `fix3_a/b.png`.
  Raw `recording*.raw`, `normal_end/diag*/scan*` logs, diagnostic kernels and temporary
  payloads were removed; latest payload/kernel/root retained for the next round.

## GPU 12 GiB VA / TASK_NULL pageable BO / legacy AIR records (2026-12-23)

- Ported the K90 GPU-stack fixes that apply to Adreno 660 (SM8350) after checking the
  remaining K90 items: PVRTC 160-167, vertex-buffer keep semantics, A830 glass prefetch and
  island mask are already absent/present as appropriate on mars.
- `drivers/board/adreno.c`:
  - User BO GPU window moved to `0x100000000`-`0x400000000` (12 GiB), matching K90 and
    Linux; low 4 GiB remains for fixed kernel blocks (ring, GMU, secure). `SPACE_TABLES`
    raised to 6400 to cover the full 16 GiB SMMU space (6144 x 2 MiB leaves + 3 low blocks
    + 13 L2 + root), and the free-hole table to 4096.
  - `space_map()` caches the last root entry/L2 table (`last_l2_entry/last_l2_table`) so
    sequential mapping of multi-GiB buffers is not O(N^2) in page-table scans; a failed
    lookup clears the cache so an empty/unmapped L2 entry is never cached as absent.
- `drivers/iokit/BoardGPU.cpp`:
  - `gpuMakeMemory()` allocates with `inTaskWithOptions(TASK_NULL, kIODirectionInOut |
    kIOMemoryPageable | kIOMemoryPurgeable | (gGPUCached ? 0 : kIOMapWriteCombineCache))`
    and `prepare()`, removing the ~3.9 GB kernel shared-pool cap; memory is zeroed and
    cache-converted through a temporary kernel map.
  - `gpuOwnMemory()` calls `setOwnership(fTask, kIOMemoryLedgerTagGraphics,
    VM_LEDGER_FLAG_FROM_KERNEL)` for `gemNew` buffers and again when a pre-allocated spare
    is handed to a client, putting the memory in the client's graphics ledger.
- Legacy AIR / Metal 1.0 shader support (`graphics/arcturus/tools/mesa/air/`):
  - `air_module.c`: version-1 relative GEP records (`FUNC_CODE_INST_GEP_OLD` = 4,
    `INBOUNDS_GEP_OLD` = 30), `METADATA_OLD_NODE` type/value pairs with inline values that
    do not consume metadata ids, inline value resolution, and a bounds guard for the
    version-1 FUNCTION record section field.
  - `air_to_nir.c`: `constexpr sampler` legacy form (`inttoptr` of tagged 20-bit state to
    `struct._sampler_t` in addrspace 2, `0x7bff << 40` default LOD max) creates a
    `legacy_inline_sampler` resource; vector FLOAT splat printing/translation fixes and
    handle-phi support from the same batch; `%u` format cast fix.
  - `air_intrinsics.c`: legacy sample records without min_lod default non-struct results to
    `min_lod = 0` and check required argument counts.
- Host regression on Mac (`~/hakios-port/xnu-12377-hakios-deps/build/mesa/mesa-25.0.7`,
  `build-host/src/compiler/air/air2nir`): `test-air-legacy.py` version-1 fixture PASS
  (`INBOUNDS_GEP_OLD`, `METADATA_OLD_NODE`, old `GLOB`/metadata names). The `--metal`
  Metal 1.0 compile check was skipped because this Mac's Xcode lacks the optional
  MetalToolchain component (`xcrun metal` errors: missing Metal Toolchain).
- Artifacts:
  - `tmp-troll/kernel-space2.bin`: 22133872 B md5 `ad66aaed0341baf7faf944d6889af1b1`
    (12 GiB high-address layout + L2 cache guard).
  - `ArcturusEngine` (Mac `ios26/obj/ArcturusEngine`, copied into root tree): 9328512 B md5
    `666f0ed507f0e34d5c56c046276e87bf`.
  - `tmp-troll/root26-space.apfs`: 15323136 B md5
    `8b1ae4fae2ec64b87d5c34e316e83452` (mkapfs `-z --plain fw`).
  - `tmp-troll/run-space3.bin`: 41651952 B md5 `0944ec5ca276635a97019a18f654a55b`.
- On-device (`marsauto.py run space3`, 2026-12-23 10:27): the first 12 GiB-layout kernel
  (`263ced...`; before the L2 cache guard fix) booted to desktop, `server ready` after
  67 s, log health PASS: `refused=0, system_app_restart=0, gpu_closed=0,
  gpu_client_refused=0, crash=7, shell_connected=0, fps_samples=15, fps_min=35.8,
  fps_max_longest_ms=86, fps_over20_total=70, fps_over34_total=15, underruns_total=0`.
  Log showed high GPU addresses mapped (`adreno: gpu: 0x100250000 ...`), no
  `stays its maker's` ownership failure, no `Cannot allocate memory` and no GPU client
  refusals.
- Final on-device after Android reached 20% (`marsauto.py run space4`, 2026-12-23 11:28,
  `run-space3.bin` md5 `0944ec...`, kernel `ad66aaed...`): `server ready` after 67 s,
  rwtouch battery 60%, log health PASS: `refused=0, system_app_restart=0, gpu_closed=0,
  gpu_client_refused=0, crash=6, shell_connected=0, fps_samples=10, fps_min=57.7,
  fps_max_longest_ms=88, fps_over20_total=28, fps_over34_total=5, underruns_total=0`.
  Screenshot `live-space4/space4_home.png` (1320x2868) viewed live: home screen, wallpaper,
  widgets, all icons and Dynamic Island pill render normally; high GPU addresses mapped
  and no ownership/allocation failure lines. Stopped and returned to Android to keep
  charging (`oem stop` + `device.py android`).
- Battery incident during the round: rwtouch `battery_soc` dropped to 15% right after boot;
  immediately `oem stop` + `device.py android`, Android `dumpsys battery` showed 2%
  (`status: 2`, USB powered, max 500 mA), rising during charging. Next iOS run deferred
  until Android level reaches >=20% per user rule.
- Earlier `space2` run used the interim 15.5 GiB `0x20000000` kernel (`b94f...`) with the
  new ArcturusEngine/root and booted to desktop; its screenshot is kept at
  `tmp-troll/live-space2/space2_home.png`.
- Cleanup: removed obsolete intermediate `tmp-troll/run-space2.bin`, raw `live-space2`/
  `live-space3`/`live-space4` logs and one-off scripts, Mac `mesa-25.0.7/build-host`
  (133 MB) and `/tmp` host-build/test logs; kept `live-space2/space2_home.png`,
  `live-space4/space4_home.png`, prior documented baseline payloads/kernels/roots and the
  new `kernel-space2.bin`/`root26-space.apfs`/`run-space3.bin`.

## Bluetooth default-on and pairing (2026-12-24)

AirDrop/AWDL work was paused at the user's request ("隔空投送搞不定就算了，把蓝牙搞定就好了");
remaining AWDL timing work is not part of this result.

- Root cause of Bluetooth state: the kernel's BoardBluetooth service was published after
  launchd had already started bluetoothd. The first two `bluetoothd` instances exited with
  `marconi-bt: Unable to match bluetooth service in device tree` / `Not a valid MAC address
  (all 00s)`; the third startup succeeded, leaving Control Center and cached UI state with
  Bluetooth off. Fix in `drivers/board/bt_uart.c`: after `hakios_bt_state_set(1)` in
  `hakios_bt_uart_init()` with `mode == 2`, call `board_bt_publish()` early (before the
  firmware wait); on the `failed:` path call `board_bt_unpublish()`.
- Verified on the cleaned kernel (`kernel-final.bin`, built from the repo patches with
  debug logging removed): `bt-uart: early bluetooth service publish: 0`; single
  `bluetoothd` PID 38; BlueTool boot/init answer state 2; `com.apple.uart.sk.bluetooth
  connected by bluetoothd (pid 38, unit 1)`; HCI reset/firmware and vendor-command
  translations (`0xfe37 -> 0x2041`, `0xfe29 -> 0x2042`) complete with no `No bluetooth`.
  Settings > Bluetooth is ON by default after boot, shows "可被发现为 iPhone", scans
  nearby devices (Headphones, mac's MacBook Pro, E-3511, TMD), and returns normal HCI
  inquiry/scan-enable results.
- Pairing end-to-end with the Windows PC (`TMD`, Intel Bluetooth): Windows initiated
  pairing; both sides displayed matching 6-digit codes (`355227` in the first run,
  `194092` in the pinned-identity run); after confirming on both sides the phone listed
  TMD under "我的设备" and Windows listed iPhone as paired/connected.
- Persistence: pairing survived a reboot only after the payload boot args included a
  stable `identity=SEED` (loader derives the Bluetooth and Wi-Fi addresses, serial and ECID
  from this seed in `arch/arm64/boot/src/unit.c`; without it the unit address changes
  every boot and the pair record no longer matches). `tools/identity.py mars` stored the
  seed in `~/.config/hakios/identity/mars` (outside the repo; seed value not recorded
  here), and `mkrun3.py` now appends it to the payload cmdline. Two boots with
  `run-bt4.bin` reported the same `Got local-mac-address: 2a:0c:73:e9:16:3e`; the second
  boot (`live-verify/verify_bt2.png`) showed TMD still under "我的设备" with Bluetooth ON.
- Cleanup: removed temporary AWDL/HCI debug logging from `kernel/lx/src/lx_awdl.c` and
  recorded the previously unpatched WCN6855 AWDL monitor edits as
  `kernel/lx/ath11k-patches/zz-awdl-monitor.patch` (debug `ath11k_warn` prints stripped);
  `kernel/lx/build.sh` rebuilt ath11k cleanly from the cached Linux tarball plus
  `kernel/lx/ath11k-patches/*.patch`; Mac repo `lx_awdl.c`, `build.sh`, patches and
  `bt_uart.c` match local (`md5` equal).
- Artifacts: `tmp-bt/kernel-final.bin` (22213128 B, md5 `a61a8521b0d8f0d069022c59ad8b88f1`),
  `tmp-bt/run-bt4.bin` (41940176 B, md5 `f1cb41eb1dd589ab0de6f5ff7080a766`),
  `tmp-bt/root26-awdl1.apfs` (15532032 B). Evidence: `tmp-bt/live-final/final_bt2.png`,
  `tmp-bt/live-bt4/w2.png` + `win_code.png` (matching pairing code), `ok2.png` (TMD under
  "我的设备"), `tmp-bt/live-verify/verify_bt2.png` (persistence after reboot), and
  `live-final/final.log` (clean boot log, no AWDL debug spam).
- Workspace cleanup: `tmp-bt` reduced from 19 GB to 90 MB by deleting obsolete
  `old-system.img`/`new-system.img` (2 × 8 GB), `awdl_sys.patch` (185 MB), `bluetoothd.i64`
  (180 MB), old `kernel-awdl*`/`run-awdl*` payloads and old `live-*` run logs; Mac `/tmp`
  captures/logs/screens/athpristine removed, tcpdump/log stream stopped, and the temporary
  TCC rows for ScreenCapture/Accessibility/PostEvent removed (killed tccd). Stale old-MAC
  iPhone pairing removed from the Windows PC.

## Desktop swipe lag + Maps/Notification Center flicker (2026-12-24)

- User reported home/desktop swiping very laggy and flicker after opening Maps, pulling
  Notification Center down and closing it. Captured live log `tmp-bt/live-boot/lag1.log`.
- Lag root cause is thermal throttling, not a UI regression: at 07:37 and 07:41 the SoC
  sensors reached 80-84.3 C while Maps was open (the GPU stays at its fixed 778 MHz
  `adreno_speed=9` and Maps kept a 13.6 fps idle animation); hardware LMh cut CPU limits
  from `1497,2342,2688` to e.g. `1094,1440,1785` MHz and the thermal driver held back up
  to 4 of 15 rows. During those windows `fps:` dropped from 90-120 to 20-45; after
  cooling to 61 C with limits restored the same UI returned to ~100-120 fps.
- Flicker root cause: `MiniIOMobileFramebuffer::show()` only dropped a stale fresh layer
  when layer 0's `drawn` was older than `fFrontDrawn`. Stale layers on other layers or an
  equal-front repeat of the same surface were still shown (`shown without it`), exposing
  an old/unfinished picture during Maps + NC animation. Old-kernel log showed
  `1 swaps came before the GPU work of their surface, 1 of them shown without it, 0 older
  pictures dropped`; automated Maps + NC cycles reproduced up to 2 stale shown swaps per
  5 s window (`tmp-bt/live-boot/nc4.log`).
- Fix in `drivers/iokit/MiniIOMobileFramebuffer.cpp`: track stale fresh layers; drop the
  swap if any fresh layer is older than the front fence (any layer, not just layer 0), if
  stale and fresh-new layers are mixed, or if a stale repeat has unchanged layer geometry
  (a geometry-only move of an unchanged picture is still shown); commit `fShown` only
  when the swap is actually shown and keep `fShownSwap` for the geometry comparison.
  Stats now report `stale pictures dropped`, and the first four drops log
  `swap N: L stale layers (M new) with the layout ...; dropped, the frame on the panel stays`.
- Verified fixed kernel `tmp-bt/kernel-ncfix.bin` (22213208 B, md5
  `eadec33e2ac536fa1641d6d8073ce7d2`) + payload `run-ncfix.bin` (41940256 B, md5
  `f96027951cd9c263042e7acd3357569c`, with `identity`, `bt=2 bt_trace=40`,
  `oslog=bluetoothd,ControlCenter,SpringBoard`): `bt-uart: early bluetooth service
  publish: 0`, `Server attached`; Maps + NC test (`live-ncfix2/fixed-nc2.log`) logged
  three `stale layers (0 new) with the layout unchanged; dropped` events with `0 shown
  without it`, `0 refused`, `0 underruns`; final health `PASS`, battery 91%, device left
  on the iOS home screen running the fixed kernel.
- Note: the phone gets hot quickly with Maps/120 Hz/charging; repeated test cycles drove
  the SoC to 88-92 C, so avoid long Maps + NC stress at high temperature. Evidence kept:
  `tmp-bt/live-boot/{lag1.log,nc4.log}`, `tmp-bt/live-ncfix2/{ncfix.log,fixed-nc2.log,
  final-home.png,maps3.png,nc-open.png}`.

## Maps/NC flicker follow-up: display read vs GPU write race (2026-12-24)

- User reported the flicker still happened after the stale-swap drop. Fresh log
  (`tmp-bt/live-ncfix2/user-flicker.log`) had `0 swaps came before`, `0 stale pictures
  dropped`, `0 refused`, and thermal 80-92 C; the drop fix was not the visible cause.
- Captured kernel screen recording (165x358, step 8, ring 256 MB) over Maps + automated
  NC cycles: in `tmp-bt/live-rec/rec.bin` frame k=1220 (t=106.168 s) was a corrupted
  frame (black/white stipple and a black lower band, lum 154 vs 227 on both neighbours)
  followed by a partial frame with the same surface/fence tag `(3,49)`, then normal.
  That is a surface being read/displayed while the GPU is still writing it.
- Cause: `show()` waited for `MiniIOSurfaceDrawn()` once, then performed beat delay,
  composition, scanout and recording copies with `shownReading` only briefly raised
  around `drawLayer()` (and not at all around `record()`). `MiniIOSurfaceDrawn()` also
  read `surface->drawn` before taking `gGPULock`, so a submission that marked the surface
  after that read was missed; a late submission could then start drawing while the
  display read the surface.
- Fix (kernel, synced to Mac and built): `drivers/iokit/BoardGPU.cpp` reads
  `surface->drawn` under `gGPULock` inside `MiniIOSurfaceDrawn()`;
  `drivers/iokit/MiniIOMobileFramebuffer.cpp` raises `shownReading` on every layer
  surface before the GPU wait and holds it through beat wait, composition/scanout and
  `record()`, releasing it only after the frame is on the panel (and on the GPU-not-done
  failure path). BoardGPU submissions already wait for `shownReading` before marking
  `drawn`/kicking the ring, closing the window in both directions.
- Verification: rebuilt kernel `tmp-bt/kernel-flicker2.bin` (22213208 B, md5
  `98ec23047863da4d6a3fc7ba0d03a7a3`), recording payload `tmp-bt/run-rec2.bin`
  (md5 `d27896c47be58f4945390665f7fbccc6`); second 1514-frame recording
  (`tmp-bt/live-rec2/rec2.bin`, log `live-rec2/rec-run.log`) had 0 isolated flash frames
  and 0 same-tag pixel jumps. Clean payload `tmp-bt/run-fix2.bin` (md5
  `6072eac63859160074ca1d30ef02b5bf`) booted with BT (`early bluetooth service publish:
  0`, `Server attached`), 3 Maps + NC cycles, health PASS (`refused=0`,
  `system_app_restart=0`, `gpu_closed=0`, `gpu_client_refused=0`, `underruns=0`), battery
  80%; device left on the iOS home screen (`live-fix2/v2-home.png`, `live-fix2/v2.log`).
  Old corrupted-frame evidence: `tmp-bt/live-rec/frames/nc_flash_sheet.png` and
  `f1215..f1225.png`; raw recordings removed after analysis.
- K90 performance note reviewed for Mars: Mars uses ArcturusEngine's own Mesa/AIR
  frontend plus `Gpu`/`CommandQueue` BO pools, not K90's freedreno BO cache, and has no
  `PIPE_BIND_SHARED` path (0030/0031/rwa_lock/nircache are not direct ports). Kernel
  `BoardGPU.cpp` already queues busy buffers in `fLeft`, but `reap()`/`freeBuffer()` and
  trim still call `IOMemoryDescriptor::release()`/`MiniIOSurfaceDrop()` synchronously under
  `gGPULock`; K90's lock-external `gpu_garbage` queue is a candidate follow-up if lock
  spikes are measured, not changed in this batch.

## Android unbootable after userdata carve: GPT + F2FS repair (2026-12-25)

- Symptom: phone stopped booting Android, looped into MIUI recovery ("连接小米助手"), later
  only fastboot. The phone had been running Android on stock `boot_b` with `/data` on
  `userdata`; the Dec 19 `E:/hackios/mars-data/gpt/carve-var.py` had shrunk the `userdata`
  GPT entry from 52,767,488 blocks to 44,370,688 (LBA 2,785,280..47,155,967) to carve
  `darwin_var` (32 GiB) and `darwin_nvram` (32 MiB), while the F2FS superblock still said
  `block_count = 52,767,488` (201.3 GiB). MIUI vold's `resize.f2fs -r 256 -o 1.4
  /dev/block/dm-41` could not shrink it (stock 1.13 shrink needs `-s`; our overlaid 1.14
  binary lacked `-r`/`-o`), the kernel mounted the oversized FS anyway, and accesses past
  the device returned EIO; `init_user0_failed` followed. The `darwin_var` region had been
  overwritten by a stale 32 GiB APFS container; the real iOS data volume is inside `darwin`
  at blocks 3,145,728..6,291,455 (LBA 58,698,496, 12 GiB), and `var_store` slots at darwin
  offset 8 GiB (blocks 2,097,152..3,145,727) — `darwin_var`/`darwin_nvram` are unused by
  this port.
- Repair:
  - Restored the pre-carve GPT (`E:/hackios/mars-data/gpt/gpt-head.bin`, `gpt-tail.bin`:
    `userdata` 52,767,488 blocks at 2,785,280..55,552,767, `darwin` 24 GiB at
    55,552,768..61,844,223, no `darwin_var`/`darwin_nvram`) to `/dev/block/sda` from the
    recovery ramdisk (`fixboot/repair8-bootb.img`, adb root) with
    `dd ... bs=4096 seek=61844472 count=8 conv=notrunc,fsync` for the backup and
    `bs=4096 count=8 conv=fsync` for the primary; sha256 read back
    `acdb06a7...` / `7b109688...`.
  - Built a static aarch64 f2fs-tools 1.14 `fsck.f2fs` (`tmp-bt/fsck.f2fs.static`, patches
    `patch_f2fs5..8.py`): resize accepts `-r` (reserved sectors) and `-o` (overprovision),
    auto-enables `safe_resize` when shrinking; `fsck -a` promoted (`fix_on=1 force=1`)
    flushes journals and writes a clean `CP_UMOUNT` checkpoint so resize can mount.
  - Repair ramdisk v22 overlaid that binary on stock `boot_b`; it shrank F2FS to
    52,767,232 blocks (`-r 256`), `/data` mounted, Android booted, but system_server hit
    `XmlPullParserException` on a corrupted
    `/data/misc_de/0/apexdata/com.android.permission/runtime-permissions.xml` (random
    bytes); renaming it to `.corrupt` let Android regenerate it and `sys.boot_completed=1`.
  - Restored stock `boot_b` (`E:/hackios/mars-data/stock-backup/boot_b-full.img`) and
    zeroed `misc`; stock Android boots with `/data` mounted and system_server stable.
- Note: the GPT is now the pre-carve one (Android `userdata` back to 52,767,488 blocks,
  `darwin` 24 GiB intact); iOS data volume and var_store inside `darwin` untouched.

## 8-core iOS: loader_off and native UFS GPT validation (2026-12-25)

- Root cause of the 8-core hang: with `cpus=8` and no `bootcpu=`, the loader jumps straight
  into the kernel on core 0 (its own core) and is suspended; no loader loop remains to answer
  the block mailbox or USB. The kernel's `ufs_read_mailbox`/`ufs_request` posted requests and
  waited 20 s (`UFS_TIMEOUT_MS`) for an answer that could never come; `ufs_native_map()` also
  identified each LUN by comparing block 1 read through the loader with the native read, so
  storage mapping failed and the kernel fell back to the dead mailbox ("the units could not
  be told"). Runs returned only when init failed (no launchd) or hung in the return path.
- Fix:
  - Loader (`arch/arm64/boot/src/run.c`): when `kernel_mpidr == this_mpidr` (no watcher),
    append `loader_off=1` to the kernel command line and clear `block_area.watch.magic`
    before the jump.
  - Kernel (`drivers/board/ufs.c`): with `loader_off=1` no request is ever posted to the
    loader mailbox (`ufs_request`/`ufs_read_mailbox` return EIO at once, `ufs_read` keeps
    the native error instead of falling back), and `ufs_native_map` identifies each unit
    from its own GPT (`ufs_native_gpt_ok`: `EFI PART`, header CRC, entry-array CRC, and every
    ordinary partition the loader's table lists on the unit matched by name/first/last).
  - Kernel (`arch/arm64/kernel/loader_return.c`): at the return timer/stop poll, pet the
    hypervisor watchdog once (`hv_wdt_pet_now`) so the whole 60 s window covers the store
    save and quiesce, and arm a 50 s failsafe `psci_system_reset()` if the return does not
    finish (the return itself jumps to the loader and never returns).
- Evidence so far: `tmp-bt/kernel-8c1.bin` (md5 `f4681d4492904d9ae7600d8c537691ba`) +
  `run8-8c1-full.bin` (cpus=8, full drivers, storage dead at the time) booted 8 cores
  (`GenericARMPE: all 8 processors are running (RRRRRRRR)`), logged cpufreq groups
  `group 0 (4 of our cores): 16 rows, 300 to 1804 MHz`, `group 1 (3 of our cores): 16 rows,
  710 to 2419 MHz`, `group 2 (1 of our cores): 19 rows, 844 to 2841 MHz`, the GPU governor
  stepping 738 -> 676 -> 608 MHz, and returned via `init: done` with the loader log intact.
  `kernel-8c4.bin` + full payload without a return timer ran 8-core iOS with the native-UFS
  GPT check fix in place (storage working; no early init-done return) and stayed alive for minutes (no panic; USB left as
  XNULOADER, no fastboot answer because the kernel owns core 0) until manually reset.
  `kernel-8c6.bin` (md5 `f59e858e146c1f7940a4e5d0bca3427b`) adds the watchdog pet and 50 s
  failsafe; full 8-core return verification is pending the device being reset by hand.

## CPU/GPU dynamic frequency, thermal, idle and USB charging (2026-12-24/25)

- Payloads: 7-core (`cpus=7 bootcpu=7`, loader watcher alive, host `oem sh` commands via
  rwtouch) with `gpu=1 metal=1 adreno_speed=10 fb_hz=60 fb_scan=1 wifi=1 cpufreq=1 ddr=2
  thermal=2 th_trip=800 th_clear=740 battery=1 backlight=2 touchscreen=1 bt=2 cpuload=2000`;
  scripts `tmp-bt/gov1..gov14.auto`, results `tmp-bt/live-gov1..14/{*.report.txt,*.log,*.png}`.
  All PASS: `refused=0`, `system_app_restart=0`, `gpu_closed=0`, `gpu_client_refused=0`,
  `underruns_total=0`; crash counts 5-14 (KaleidoscopePost and baseline processes only).
- CPU gears (read from hardware EPSS tables): policy0 16 rows 300..1804 MHz
  (300,403,499,595,691,806,902,998,1094,1209,1305,1401,1497,1612,1708,1804); policy4 16 rows
  710..2419 MHz (710,844,960,1075,1209,1324,1440,1555,1670,1766,1881,1996,2112,2227,2342,2419);
  policy7 19 rows 844..2841 MHz (844,960,1075,1190,1305,1420,1555,1670,1785,1900,2035,2150,
  2265,2380,2496,2592,2688,2764,2841). Sysctls `kern.hakios.policy{0,4,7}_{mhz,min_mhz,
  max_mhz,rows,cores}` report them (gov1/gov2 logs: rows 16/16/19, min 300/710/844, max
  1804/2419/2841; cores 3/3/1 in the 7-core watcher layout, 4/3/1 in the 8-core layout per
  the `cpufreq: group N (K of our cores)` lines in the 8c1 log). Load governor prints its
  table and per-10 s row histogram; touch lifts a group to top, a frame to 60 % of top
  (10 Hz desktop ticks do not count as frames).
- GPU gears (10, board.dts `speeds-khz`): 315,379,443,491,540,608,676,738,778,840 MHz with
  `speed-levels` 64..416. `adreno: gpu speed A -> B MHz (busy N/1000, gpu T C, batt B C,
  limit L MHz)` lines across live-gov logs: full ladder up (315->379->443->491->540->608->
  676->738->778->840) and down (840->778->738->676->608->540->491->443->379->315), e.g.
  gov14: 315->379->443->491->540->608->676->738->840 at 60 s, 840->778->738->676->608->540
  ->491->443->379->315 at 91-92 s; transitions 840->778 x258, 778->738 x218, 738->676 x168,
  676->608 x144, 608->540 x128, 540->491 x122, 491->443 x117, 443->379 x110, 379->315 x101,
  315->379 x79, 778->840 x150 across logs. `kern.hakios.gpu_speed_mhz`,
  `gpu_speed_changes`, `gpu_busy_permille`, `gpu_thermal_limit_mhz` read the state (gov1:
  315 MHz idle, 68 changes; gov14 reached 840 MHz under Maps/swipes, limit 840 MHz at
  60-75 C).
- Thermal: `hw.thermal.{cpu0_temp,cpu1_temp,cpu2_temp}` (clusters), `gpu_temp`/`gpu_temp0`/
  `gpu_temp1`, `battery_temp` (tenths C), `kern.hakios.{gpu_temp_c,gpu_temp2_c,
  battery_temperature_c}`. gov1: cpu 45.1/53.1/49.1 C, gpu 43.8 C, battery_temperature_c 17;
  gov8: battery_temp 360 (36.0 C); gov14 thermal lines `temps cpu 71.7 78.0 77.3 C gpu
  61.1 60.1 C battery 34.0 C` under load, 44-50 C idle; limiter held back 1 of 15 at 83.3 C
  and released at 61.7 C. GPU governor caps the step at trip 85 C / clear 80 C / critical
  95 C and battery 42 C -> 608 MHz, 45 C -> floor.
- Zero-copy scanout (`fb_scan=1`): `MiniIOMobileFramebuffer: flipping: N frames shown by
  address, N of them the window server's surfaces as they are (scanout); 0 flushes not
  taken in 25 ms; 0 underruns` (gov14 51/51, 52/52, 153/152...; top of file: 363/363).
- Idle + USB charging: gov14 backlight 400/200/600 -> `kern.hakios.battery_current_ma`
  183/183/267 mA (charging=1, loader battery 98%->96% 4275 mV), gov8 329/304/281/455 mA,
  battery_temp 36.0 C; idle SoC 44-50 C on the home screen at 60 Hz. Note the lock-screen
  static test with backlight 0 and the final 8-core long run are still to be repeated after
  the 8-core return fix.

## 8-core return, 56 MB payload reservation, ADSP battery manager and final frequency run (2026-12-25/26)

- 8-core return root cause (final): with `cpus=8` the kernel owns core 0 and the loader is
  suspended, so nothing services USB. Host fastboot requests sent while the kernel runs
  (`getvar result`, `oem log`) time out and can wedge the host/DWC3; earlier "hang at return"
  was the host polling from ~20 s, not the return path. With no host USB traffic until after
  the return timer (`tmp-bt/run8quiet.py`, `LOADER` defaults to `bootmenu-final.img`),
  8-core returns cleanly: `8cfinal` (clean loader, `run8-adsp-120.bin`) returned 525123,
  log 528,646 B; `8c-adsp-120` (debug loader, same kernel/root) returned 551455. GIC/USB
  register probes (gov10-14) were identical after good and bad returns; no hardware state
  restoration is needed.
- Payload size limit: mars UEFI reserves only 56 MB at `0xF0000000..0xF3800000` for the
  payload, while loader default `PAYLOAD_MAX_SIZE` is 64 MB; a 63.6 MB payload was written
  past the reservation and the stage failed (`AdbWriteEndpointSync failed`). Fix:
  `build_loader_wsl.sh` builds the loader with `LOADER_CFLAGS="-DPAYLOAD_MAX_SIZE=0x03800000ULL"`
  (download room `0x3700000` = 57,671,680). ADSP firmware (28 files, 21,299,005 B, identical
  to device `/vendor/firmware_mnt/image`, `adsp.mdt` md5 `5ef2a502c46c74729f95c5fee443533b`)
  lives compressed in root APFS `fw-audio-mars/`; `root26-adsp2.apfs` 27,267,072 B, payload
  53,699,440 B (fits with ~2.9 MB margin).
- ADSP battery manager on mars (gives battery temperature in 8-core):
  - `drivers/board/adsp.c`: `step_firmware()` supports relocatable MDT (`flags >> 27`):
    base = lowest loaded paddr (mars `adsp.mdt` 8860 B, 28 phdrs, 26 segments, paddrs
    0x87300000..0x8ac00000, span exactly 0x3900000) and places segments at
    `paddr - base` inside the 0x03900000 region at 0x86100000; refuses spans past the
    region. `image_file()` prefers `fw-audio-mars/` (board firmware dir) before `fw/`.
  - `drivers/board/mdt.h`: `mdt_header_whole()` accepts the Linux packed form (header 948 +
    hashes 7912 = 8860 even though `phdr[1].p_offset` says 0x1000; hashes at 948 are identical
    to `adsp.b01`). `workbench/mdt_test.c` updated (6/6 cases pass).
  - `arch/arm64/boot/dts/mars/board.dts`: feature `"adsp"`, node `adsp { firmware =
    "fw-audio-mars"; memory = <0x86100000>; memory-size = <0x03900000>; }`.
  - `darwin/userland/root26-darwin.sh`: copies `firmware/$BOARD/fw-audio-$BOARD` into root.
  - Evidence (`8c-adsp-120.log`, `8cfinal.log`, `live-final-gov/gov15.log`): `adsp: THE AUDIO
    DSP IS UP AND LINKED ... 4682/4744/4793 ms after the kernel began ... node 5, 8
    services`, `adsp: battmgr: the DSP says: capacity 6300 (hundredths of a percent), status
    1, present 1, 3946000 uV, 633000 uA, temperature 3300 (hundredths of a degree), charge
    2457000 uAh, USB online 1 (type 1, 4894000 uV, 500000 uA)`, `battmgr: full charge
    3900000 uAh, as designed 5000000 uAh, 901 cycles`, `battery: at 331 mA on average, 261
    min until it is full: said to Darwin from here on`, and clean shutdown `adsp: the audio
    DSP is off: it had been up and linked ... TrustZone has shut it down`. Cross-check:
    Android `dumpsys battery` at 00:10 showed level 65, temperature 320 (32.0 C); ADSP
    battmgr read 33.0 C a few minutes later. `hw.thermal.battery_temp` = 310..340 (tenths C)
    and `kern.hakios.battery_temperature_c` = 31..34 feed thermal/GPU governor/logs.
- Loader debug-mark bug found while instrumenting (all debug marks removed from final loader):
  UEFI block writes (`debug_mark`) must not run while the kernel's own UFS transfer list is
  in the controller (`hc_list_is_uefis() == false`; `block_poll()` refuses reads for this
  reason). gov15 added marks in `fb_command()`/`usb_tx()`/`compose_live_log()`; the first host
  command during a run (t=2 s) wrote through UEFI while the kernel owned UFS, corrupting
  UFS state and wedging the loader — the same "marsauto hang". With the marks removed (final
  loader) and with the guard in the debug-only build (gov16), `marsauto run` works end to
  end: ready after 69 s, logs fetched at 2/19/36/52 s.
- `tmp-bt/gov16.auto`: same steps as gov15.auto with every `sysctl` list split to <=119 B
  (`oem sh` limit).
- Final 7-core interactive run `govfinal` (clean loader `bootmenu-final.img`,
  `run-gov-adsp.bin`, `gov16.auto`, marsauto, log `tmp-bt/live-final-gov/gov15.log` +
  `govfinal-stop.log`): ready 69 s; temps cpu0/1/2 44.8-54.8 C, gpu 45.5-52.8 C, battery
  33-34.0 C; policies 0: 16 rows 300..1804, 4: 16 rows 710..2419, 7: 19 rows 844..2841
  (cores 3/3/1 in 7-core watcher layout; 4/3/1 in 8-core); GPU 315->379->491->676->840,
  840->778->738->676 and ladder down to 315, 10 gears, 160 changes; scanout `flipping: N
  frames shown by address, N ... scanout; 0 underruns`; lock-screen 60+60 s: backlight 600,
  battery_current_ma 188/177/140 (charging=1), GPU 315 MHz, cpu 44.8-50.1 C, gpu 44.5-55.5
  C, battery 33-34 C; health PASS (refused=0, system_app_restart=0, gpu_closed=0,
  gpu_client_refused=0, underruns_total=0; crash 10 = baseline gpsd/KaleidoscopePost);
  `oem stop` returned 666449 with log 670,139 B and ADSP off; screenshots gov15-home/idle/
  maps rendered (Maps shows zero-copy surface scanout).
- Final 8-core run `8cfinal` (clean loader, `run8-adsp-120.bin`, quiet host): returned
  525123, log `tmp-bt/live-8core/8cfinal.log` 528,646 B; `GenericARMPE: all 8 processors are
  running (RRRRRRRR)`; cpufreq group 0 (4 cores) 16 rows 300..1804, group 1 (3 cores) 16 rows
  710..2419, group 2 (1 core) 19 rows 844..2841, per-row core counts 4444.../444.../444...;
  kernel put its own UFS list in 1 time and took it out 1 time, UEFI's list back; scanout
  181/180; GPU 676->840, 840->778->738->676; battmgr temp 3300; health PASS. Baseline
  crashes gpsd / KaleidoscopePost / modelcatalogd / nds present in all logs.
- Final artifacts: `loader.efi` md5 `41bf1530c6f5be78c9df4484d3df50d9` (134,144 B, no
  debug marks, 56 MB payload limit); `tmp-bt/bootmenu-final.img` md5
  `49b71d34a37475c3669f4cf13a359f39` (11,653,120 B); `tmp-bt/kernel-adsp3.bin` md5
  `e00c5bf0c5e7178a0050197866cdb682` (22,237,336 B); `tmp-bt/root26-adsp2.apfs` md5
  `da270247b2e0625ed76bc4b68f6dd4c4` (27,267,072 B, rc.jobs.unlock);
  `tmp-bt/root26-auto-adsp.apfs` md5 `11534caf77fb1445ddd69c2e592e22d6` (27,267,072 B,
  rc.jobs.auto); `tmp-bt/run-gov-adsp.bin` md5 `d1c4fb587d392905427725f20b6c93e2`
  (53,699,440 B, 7-core interactive); `tmp-bt/run8-adsp-120.bin` md5
  `4430ff18022ee61c010f70c41bc1fc97` (53,699,456 B, 8-core return-120 s).
- Cleanup of this batch: deleted superseded debug intermediates (`bootmenu-gov9..16.img`,
  `kernel-adsp1/2.bin`, `root26-adsp.apfs`, `run7-adsp*.bin`, `run-gov-adsp0/nobatt/ret40.bin`,
  `run8-8c6*.bin`, `run-gov8-60-8c6*.bin`, `logdump-*.bin`, `8c6-logdump.bin`,
  `live-probe15/16`, empty `live-gov15`), ~1.2 GB freed. Kept: the final artifacts listed
  above, `bootmenu-gov8.img` (mkboot3.py base), `8cfinal.log`, `8c-adsp-120.log`,
  `live-final-gov/` (logs + screenshots), `run8quiet.py`/`polltest.py` (now default to
  `bootmenu-final.img`), `gov16.auto`, `mkgov.py`/`mkboot3.py` and older round evidence.


## 2026-12-26: auto-lock, PSCI C4 idle, Adreno IFPC, STA power save, orderly return

### Auto-lock (fixed)
- Root causes: (1) `userland/userland/mkjobs.py` denied CommCenter; SpringBoard's
  `SBTelephonyManager` got no `com.apple.commcenter.coretelephony.xpc` answer and called
  `resetIdleTimerForReason:@"TelephonyManager:UpdateSB"` every second, resetting the 60 s
  auto-lock timer. Removed CommCenter from both DENY lists: launchd selects
  `com.apple.CommCenter-noncellular` (no baseband node); CommCenter runs (pid 63 in run
  logs) and the telephony reset stops.
  (2) `components/brightness/inject_backlight.c` still added 24 h to
  `-[SBBacklightIdleTimer _effectiveTimeoutForBaseTimeout:]`; removed. The stale comments
  saying the panel cannot dim were wrong.
  (3) On iOS 26 there is no `BLSHOSDisplayInterface` class (`objc_getClass` nil, class name
  absent from the dyld cache); the old hook logged "no BLSHOSDisplayInterface display mode
  methods; backlight left alone", so the panel never followed Off/Dim modes and stayed at
  level 600 while SpringBoard stopped rendering. Runtime ObjC class scan found the iOS 26
  path: `BLSHBacklightOSInterfaceProvider -transitionToDisplayMode:withDuration:`
  (`v@:qd`, modes named by `NSStringFromBLSBacklightDisplayMode`: 0 Off, 3 AlwaysOnLive,
  4 Live). The dylib now hooks that provider method on iOS 26 (old
  `BLSHOSDisplayInterface` hook kept for iOS 27): `Off` sets `hw.backlight.power=0` after
  the 0.185 s ramp (stale ramp cancelled by the same transition counter as before), `Live`/
  `AlwaysOnLive` sets 1 at once; provider completions arrive normally, SpringBoard does not
  restart.
- Full system image rebuilt with the new `jobs26` (CommCenter-noncellular/CommCenter/
  MobileHelper/RootHelper plists and launchd job cache) and all fonts/metallibs:
  `/Users/mac/hakios-port/ios26/system-flash-lock.apfs` 8,159,838,208 B, md5
  `32d01d202934ed912457dc48802d5c83`; pushed via adb (MSYS_NO_PATHCONV=1) and dd to UFS
  `sda35` LBA 55552768 (seek 217003 MiB); phone-side md5 and readback md5 identical.
- Evidence `tmp-bt/live-final/final-lock.log` (`before-off.png`, `off.png`, `wake.png`):
  `hakios: SpringBoard: BLSHBacklightOSInterfaceProvider display mode changes follow the
  panel`; `rwtouch: sysctl hw.backlight.power = 1` -> 0 after 90 s idle (provider mode 0
  Off, ramp over) -> 1 after `button lock`; CommCenter running; health
  refused/system_app_restart/gpu_closed/gpu_client_refused = 0, crash 6 = baseline gpsd x4
  + KaleidoscopePost x2; no `hakios: crash SpringBoard`.
- Note: an intermediate debug scan scheduled on SpringBoard's main queue crashed
  SpringBoard (`NSInternalInconsistencyException: returning nil screen from mainScreen is
  not allowed!`); removed in the final dylib (hook installed directly in the constructor,
  all classes already loaded). Debug build logs are not kept.

### Orderly return hang at stop (`apfs_rw_sync_all`) (fixed)
- Long-running stops hung: `oem stop` returned OKAY, loader stayed "running" 48 s, USB went
  away at 50 s and the phone rebooted to Android. Live log snapshots (`oem log` during stop,
  backed by a temporary loader_log breadcrumb kernel) showed the stop banner followed by
  ~48 s of normal thermal/wifi lines and no `var_store: the run is ending` line: inside
  `hakios_var_save_on_return()` -> `apfs_rw_sync_all()`. `apfs_rw_sync_all()` looped until
  `rm_dirty == false`, but iOS keeps writing while the commit runs, so it re-scanned all
  ~200 k vnodes of the APFS mount repeatedly; `loader_stop_poll` has a 50 s failsafe that
  calls `psci_system_reset()`, resetting the phone before the stop could finish.
- Fix `fs/apfs/apfs_rw.c` (`apfs_rw_sync_all`): at most two passes, each committing one
  transaction per dirty read-write mount (mount pointers remembered in a small array);
  never loops forever under live writers. Stop now completes in a few seconds; early stop
  and after-screen-off stop both clean.
- Evidence: final run `oem stop` returned cleanly (`stopped; log saved`, device back at
  `xnuloader`); 8-core return clean below. Debug trace kernel/payloads and trace logs were
  removed.

### PSCI C4 per-core deep idle (`psci_idle`)
- `arch/arm64/kernel/psci_smp.c`, `psci_smp.h`, `gic_v3_irq.c`, `drivers/board/cpufreq.c`
  (+ patch `kernel/patches/0002-platform-arm64.patch`: `osfmk/arm64/cpu.c` WFI path,
  `osfmk/arm/arm_init.c` idle resume hook, `osfmk/arm/rtclock.c` ClearIdlePop hook).
- Design: boot CPU is the keeper (never enters PSCI powerdown; keeps CNTV, moves its
  decrementer to the earliest sleeper deadline via `psci_smp_idle_keeper_tick()` from the
  vtimer/SGI GIC branches and ClearIdlePop, wakes sleeping cores with SGI at their
  deadlines). Secondary cores enter PSCI `CPU_SUSPEND` with SM8350 rail-pc state
  `0x40000004` (powerdown + local-timer-stop, min residency 3934 us silver / 4488 us gold
  by `(cpu_phys_id >> 8) >= 4`) only when the next deadline is far enough away; resume
  goes through `LowResetVectorBase` -> reset vector -> `arm_init_idle_cpu` ->
  `psci_smp_idle_resume()`. GICv3 per-CPU suspend/resume: EOI active IAR, IGRPEN1=0,
  `GICR_WAKER.ProcessorSleep=1` wait `ChildrenAsleep`; on resume SRE, clear ProcessorSleep
  wait `ChildrenAsleep=0`, re-write group/priority/enables (vtimer/SGI/STOP), ICC_AP1R0=0,
  PMR=0xff, BPR1=0, IGRPEN1=1; pending/active bits are not cleared. PSCI status errors
  disable depth to WFI and log.
- Boot args: `psci_idle=0|1` (0 WFI default, 1 per-core power collapse), optional
  `psci_state=<hex>` (default `0x40000004`). Sysctls under `kern.hakios`:
  `cpu_idle_depth` (RW 0/1), `cpu_idle` (RD text report; rwtouch reads only 4-byte
  integer sysctls, so >4-byte strings fail), `cpu_idle_print` (write 1 -> loader log
  lines `cpu_idle: depth=... state=... asleep=...` and per-CPU `cpuN phys=... count=...
  ticks=... err=... last=...`).
- 7-core evidence (`live-final/final-lock.log` and earlier `p23g`): `hakios: psci: idle
  version 1.1 cpu_suspend=0x3 state=0x40000004 psci_idle=1`; cpu0 (phys 0x700) keeper
  count=0; cpu1..6 phys 0x600..0x100 counts 9,354..35,730, err=0, last=0, asleep mask
  0x70/0x78, ticks growing every sample; health PASS; `oem stop` clean.
- 8-core evidence (`live-8core/run8final.log`, `run8-final.bin`, quiet host,
  `loader_return_after=150`): returned clean 558,707 B; `depth=1 possible=1
  state=0x40000004 asleep=0xf0`; cpu0 phys 0 keeper count=0; cpu1..7 phys 0x100..0x700
  deep-idle counts 635..394,877 (cpu4 the busiest), err=0, last=0; IFPC active; ADSP clean
  shutdown; baseline gpsd crashes only.
- Earlier "intermittent reset" during p23b/p23d/p23e was not PSCI: the loader does not
  support a second `oem run` in the same session without rebooting (baseline payload also
  fails); every test now boots fresh through Android -> LK -> `bootmenu-final.img`.

### Adreno IFPC (inter-frame power collapse)
- `drivers/board/adreno.c`: GMU power config writes `GMU_PWR_COL_INTER_FRAME_CTRL
  0x9c40400` + hysteresis `0x000a1680` to IFPC/SPTPRAC hysteresis and enables masks
  `0x3`/`0x5` -> final ctrl `0x9c40407` (boot-arg `adreno_ifpc=0` restores old behavior,
  default on). CP power-up register list at GPU address `0x01300000` (SMMU core space,
  same page as ring): `struct cpu_gpu_lock` (flag_ucode, flag_kmd, turn, uint16
  list_length=146, uint16 list_offset=72) + 73 (register,value) pairs: IFPC 36
  (CP_CHICKEN_DBG 0x841, CP_DBG_ECO_CNTL 0x843, CP_PROTECT_CNTL 0x84f, CP_PROTECT_REG
  0x850..0x86f, CP_AHB_CNTL 0x98d), IFPC+preemption 28 (address modes, UCHE ranges/filter/
  ways/mode, RB/TPL1/SP NC, PC_DBG_ECO_CNTL, RB context-switch GMEM), a660 7 (CP_PROTECT_
  REG+47 0x87f, TPL1 bicubic weights 0xb608..0xb60c, UCHE_CMDQ_CONFIG 0xe3c), dynamic 2
  (RBBM_GBIF_CLIENT_QOS_CNTL 0x11 read back, RBBM_PERFCTR_CNTL 0x500=1). CP_ME_INIT grows
  to 11 params (mask 0x16f, 3 contexts, 0x20000000, zeros, mode 2, power-up list address
  0x01300000, zeros) when IFPC is on; old 8-param init when off.
- GMU OOB: at boot the kernel held GMU_CORE_REQUEST (HOST2GMU_INTR_SET bit30) from step 17
  onward, which prevented IFPC. After GPU bring-up / `hakios_adreno_gov_start()` the
  request is released (`adreno: GPU OOB released for IFPC inter-frame GX collapse`).
  `gx_on()` takes OOB (write bit30, poll GMU2HOST_INTR_INFO bit31, clear via INTR_CLR
  bit31) and `gx_done()` releases it (HOST2GMU_INTR_SET bit31) around every host
  submission/runtime register access (`hakios_gpu_submit`, `hakios_gpu_ib`,
  `hakios_gpu_report`, `gpu_block_stop`, `hakios_gpu_recover`).
- Evidence `live-final/final-lock.log`: `adreno: 15: IFPC on: ... (ctrl 0x9c40407)`,
  `adreno: 20: CP power-up list at 0x1300000: 73 pairs (...), offset 72`, `adreno: GPU OOB
  released ...`; GPU renders frames, speed changes accumulate, health gpu_closed /
  gpu_client_refused = 0. Fallback run with `adreno_ifpc=0` (`live-ifpcoff/ifpcoff.log`):
  `pwr_col_inter_frame_ctrl 0x9c40400` only, no IFPC list/OOB lines, GPU 315 MHz, 66
  changes, PSCI idle counters active, health PASS.

### Wi-Fi station power save (STA PS)
- `include/board/sta.h`, `drivers/board/sta.c`: new async `powersave(bool)` op, default
  `sta_powersave=true`, `hakios_sta_ask_powersave(bool)` / `hakios_sta_powersave()`
  (ENXIO before the radio is up, same as power/scan), dispatched on the STA thread.
  `drivers/board/apple80211.c`: get/set case 5 POWERSAVE reads/requests the setting.
  `kernel/lx/src/lx_80211.c` rebuilt into `ath11k.o`: `power_save` default true;
  `station_power_save()` sets `vif->cfg.ps` and calls `bss_info_changed(BSS_CHANGED_PS)`
  (ath11k `ath11k_mac_op_bss_info_changed` -> `ath11k_mac_vif_setup_ps` ->
  `WMI_STA_PS_MODE_ENABLED` + inactivity) on join; leave disables; boundary ops exposes
  `powersave` and logs `lx: station power save ...`.
- Evidence `live-final/final-lock.log`: `lx: THE NETWORK IS JOINED: frames can pass (station
  power save asked of the firmware)`, `apple80211: wifid gets 5 (POWERSAVE), value 1`,
  group ARP frames still received while associated; no ath11k PS warning. iOS did not
  exercise the set-5 path during these runs; the setter path is wired to the same STA op
  but not end-to-end tested on device (open item).

### Final artifacts (tmp-bt)
- `bootmenu-final.img` md5 `49b71d34a37475c3669f4cf13a359f39` (unchanged); `loader.efi`
  md5 `41bf1530c6f5be78c9df4484d3df50d9` (unchanged).
- `kernel-p24.bin` md5 `34fab204921ac290f2c97230a02e0119` (22,239,248 B; PSCI C4, IFPC,
  APFS sync fix, 8-core capable).
- `root26-final-auto.apfs` md5 `c3dabf524971cbdf3b4bbe0aa2af2ef6` (27,267,072 B,
  rc.jobs.auto, iOS 26 backlight hook, CommCenter-independent root); `root26-final-unlock.apfs`
  md5 `c9d50c9c2c62e8217b488f50af3c4685` (rc.jobs.unlock).
- `run-final-auto.bin` md5 `5b4e1a41f9b5bf37997bd27df6330581` (7-core interactive,
  psci_idle=1); `run-final-unlock.bin` md5 `e2d418bc98377fd835da96ec67d2bbdb`;
  `run8-final.bin` md5 `76b6dab927bd56864943b80c8a266645` (8-core return-150 s,
  psci_idle=1).
- `system-flash-lock.apfs` deployed to phone sda35; Mac copy at
  `/Users/mac/hakios-port/ios26/system-flash-lock.apfs` md5
  `32d01d202934ed912457dc48802d5c83`; previous baseline `tmp-bt/run-gov-adsp.bin`,
  `run8-adsp-120.bin`, `kernel-adsp3.bin`, `root26-adsp2.apfs`, `root26-auto-adsp.apfs`
  kept; `live-final/`, `live-ifpcoff/`, `live-8core/run8final.log` kept as evidence.
- Cleanup this batch: Windows tmp-bt removed 78 items, 8,958 MiB (deployed system image
  copy 7.6 GiB, trace/scan kernels+roots+payloads, debug live dirs/logs, i64 analysis
  outputs); Mac removed ~28.5 GB (image-tree 15 GB, image-tree-prune 1.4 GB, superseded
  system-flash.apfs / system-flash-wifip2pd.apfs 15.2 GiB, temp roots/backups/scripts/logs
  and /tmp analysis extracts). Kept final artifacts/baselines and evidence logs.

## GPU release out of gGPULock: deferred garbage batches (2026-12-26)

- K90 comparison: upstream `oosexgang/hakios-xnu-kernel` `BoardGPU.cpp` `freeBuffer`/`reap`/
  `giveBack`/`dropKept` are byte-identical to Mars and all ran under `gGPULock`:
  `hakios_gpu_unmap` (SMMU TLB poll up to 10 ms) + `hakios_gpu_address_free` +
  `IOMemoryDescriptor::release` + `IOMemoryMap::release` + `MiniIOSurfaceDrop`. `gpuTrim`
  every 5 s trimmed every client's kept buffers (`hakios_gpu_kept_seconds` default 10) under
  the lock; `clientClose`/`giveBack` freed up to `GPU_BUFFERS` buffers under it.
- `drivers/iokit/BoardGPU.cpp`: added `struct gpu_garbage_batch` (16 inline entries plus a
  growable heap overflow) filled under `gGPULock` and flushed after `IOLockUnlock` in the
  same call. `freeBuffer`, `reap`, `giveBack`, `keep`, `dropKept`, `trimKept`, `spareDrop`,
  `spareThread` failure, `newBuffer` failure, `surfaceBuffer` and `clientSurfaceBuffer` now
  detach the mapping/address/memory/map/surface into the batch; `gpuGarbageProcess` does
  `hakios_gpu_unmap_table` -> `hakios_gpu_unmap_tlb` -> `hakios_gpu_address_free`, then
  releases memory/map/surface outside `gGPULock`. Old semantics kept: unmap failure or a
  busy/stopped GPU keeps the memory reference (and surface on the busy path); `!ready` skips
  unmap/address_free. `reap` budget is 16 entries per submit/close, `keep` eviction cap 16;
  `hakios_gpu_space` in the submit stats is read under the space lock.
- `drivers/board/adreno.c`: split `hakios_gpu_unmap` into `hakios_gpu_unmap_table` (clear
  PTEs + `space_commit`) and `hakios_gpu_unmap_tlb` (TLBIASID/TLBSYNC + poll), old wrapper
  kept. New `gGPUSpaceLock` guards page tables/address allocator, `gGPUTlbLock` guards TLB
  invalidation; flushes take them without `gGPULock` (lock order `gGPULock` -> space ->
  tlb). `spareThread` maps spare pages in 256-page chunks under the space lock and still
  drops `gGPULock` between chunks.
- Build: Mac kernel 22,240,224 B md5 `21cca95a7557f3cfb71769daf76a44ae`; payload
  `tmp-gpu/run-garbage.bin` 53,702,336 B md5 `6181e60a04b3b1d164e417ee9f5bd9fe`
  (`run-final-auto.bin` base + new kernel + `root26-final-auto.apfs`).
- Device: Android charged to 98%, boot `bootmenu-final.img`, `marsauto run garbage`
  (`tmp-gpu/garbage.auto`: home swipe, Maps, NC open/close, 12 s wait across trim, home).
  `hostcmd: server ready` after 69 s; battery 93% after; health PASS `refused=0,
  system_app_restart=0, gpu_closed=0, gpu_client_refused=0, underruns_total=0, crash=13`
  (gpsd x11 + KaleidoscopePost x2, baseline; no SpringBoard/backboardd crash); 0 stale
  pictures dropped, 0 swaps before GPU, 0 flushes not taken, 0 underruns; no `TLB did not
  say`, `cannot be entered`, `not done with`, GPU fault or `gpu_client_refused`. Screenshots
  `gpu-home.png`/`gpu-maps.png`/`gpu-home2.png` normal (mean luminance 180/234/180).
  Device left on iOS home. Earlier boot at Android 20% (iOS reported 19%, script stopped at
  `battery 20`) also passed health (44 fps samples, 0 underruns/refused).
- Artifacts kept: `tmp-gpu/kernel-garbage.bin`, `tmp-gpu/run-garbage.bin`,
  `tmp-gpu/live-garbage2/gpu-garbage.log`, `gpu-*.png`; failed first-boot dir
  `tmp-gpu/live-garbage/` removed.


## Maps + Notification Center 收回闪屏：FrameInfo、请求时刻对齐与 latch 巡检（2026-12-26）

- 根因现象（所有轮次一致）：暂停（约 300 ms 到 4 s）后的第一帧，CoreAnimation 选中的仍是刚在屏幕上的 surface。
  BoardGPU 的 `shownReading` 保护把这次 GPU 写入挡 200 ms 后 `TIMEOUT` 放行（日志 `waited 199900 ms` 是单位 bug，
  实际 199.9 ms），回写正在扫描的 surface，随后同一 sid 再次 present（如 904 sid 3 → 905 sid 3）。
- 已完成并真机验证的底层契约补齐：
  - `drivers/iokit/MiniFramebufferFrameInfo.inc`（新）：selectors 74/73、通知类型 3、每 swap 的
    Presented/Requested/Fence，连续时间、拆分 u32；CA 实测订阅成功（fields 3、mask 0x1/0x3/0x7、sent 1200 unsent 0）。
  - `frameInfoHold()`（K90 §5）：按请求呈现时刻把过早完成的 swap 压到前一刷新之后；真机实测 `frame info done`
    的 taken/requested 对齐，但 TIMEOUT 仍 12 次。
  - presenter 线程空闲时按面板 readout 唤醒并 `pollFlipSettle()`（等价 K90 `flipWatchdog`）：最后一个 swap 的
    latch 检测延迟从最大 190 ms 降到中位 9 ms、最大 28 ms；TIMEOUT 仍 15 次。
  - 真机对照：`live-swapwait5q1`（无 FrameInfo，3~4 个 surface，14 次 TIMEOUT）、`live-frameinfo1..5`
    （13/13/13/12/15 次 TIMEOUT）。确认 `swapEnded` 时内核 `fOnGlass` 正确（GONE(604/801/904) 明确返回 busy），
    CA 仍在 GONE busy 后约 70~100 ms 把下一帧画进同一在屏 surface。
- CA 内部定位（QuartzCore 23G90，未加滑动地址）：
  - `windowserver-iomfb-display.cpp`：`begin_update` 0x183ef95c4，`finish_update` 0x183f54284；
    显示页环在 display+0x6538（3 页，stride 0x30，+0x08 frame、+0x18 swap_id、+0x28 flags），
    display+0x64e8 当前页索引、+0x64ec swapped 索引、+0x64f0 页数，互斥锁 +0x64f8。
  - 显示节拍 `0x183f72bd8` 对页做 SwapWait(SHOWN/GONE) 回收；`finish_update` 提交时对每页做
    `SwapWait(swap_id, GONE|POLL)`，`0x183f47714` / `0x184005944` 处理 `_post_replay_swap_id`（display+0x65d0/0x65d4）。
  - `windowserver-iomfb-flipbook.cpp`（0x184101614 swap_frame 等）在 diag 期间未启用：swap 请求头的 5 个时间戳
    （0x588 偏移 0/8/0x10/0x18/0x20，类型 1/2/3/4/5）中类型 1/2/4/5 全非零，是 finish_update 的写入。
  - 侧面事实：同一 CA 二进制下 Mars 出现 4 个跳转 surface（1/3/12/13，K90 文档记 3 个）；3 个页环 vs 4 个 surface，
    面 12 会长时间不出现（如 120.7 s→133.5 s）。同 surface 连续 present 在 frameinfo5 中 8 次，与 TIMEOUT 对得上。
- 构建：Mac kernel 22,258,624 B md5 `d68a4043689dc0dff7030cd368e17017`（`tmp-gpu/kernel-frameinfo5.bin`）；
  payload `tmp-gpu/run-frameinfo5.bin` md5 `e76b5cc80d33d167028a980b8f9f8107`；前几轮 kernel-frameinfo1..4 亦在 tmp-gpu。
- 真机：battery 81%→bootmenu-final.img→`marsauto run frameinfo5`（diag.auto），health `refused=0,
  system_app_restart=0, gpu_closed=0, gpu_client_refused=0, underruns_total=0, crash=14`。设备现停 xnuloader 空闲态。
- 待继续：CA 为何在 GONE(刚在屏 swap)=busy 的情况下仍把下一帧选到同一 surface（空闲后从回收页/面取，LIFO 取到
  仍在屏者）尚未定论；下一步需定位页环 `current/swapped` 索引的推进点（0x64e8/0x64ec 写者）与 FrameInfo/回收页的
  绑定关系，或确认原生 IOMFB 在 SwapEnd/SwapWait 下对“刚呈现 surface”的释放时序差异。
- 当前临时诊断日志仍在（frameinfo/SupportedFrameInfo/ChangeFrameInfo/swap26、SwapWait/present/show/swapEnded、
  BoardGPU 单位 bug 注释等），根因确定后统一清理。

## Maps + Notification Center 收回闪屏：GPU 写入在屏 surface 时把面板冻结在副本（2026-12-27）

- 排除项（真机同 diag.auto）：`CA_DISABLE_DISPLAY_IDLE=1`（10 重复/16 TIMEOUT）、`fb_frameinfo=0`
  （10/15）、`CA_DISABLE_FAST_SWAP_WAIT=1`（10/12）；所有已验证的 `caenv` 开关均未消除 TIMEOUT/重复 present。
  CA `begin_update` 0x183EF95C4 静态确认：`count>=2 && invalidated_detached==0` 时常规复用块复用
  `ring[swapped].page`，否则 `sub_183EFA330` 从 page 池取 `refcount==0` 页；停顿后 CA 把帧画回仍在屏的 canvas。
- 根因：直扫（scanout）模式下，CA 停顿后复用刚在屏的 canvas；BoardGPU submit 发现写 BO 的 `shownReading!=0`
  只能等 200 ms（199.9 ms）超时后照常提交，GPU 在面板直接扫描该 surface 期间写入 → 半帧闪烁。
- 修复（`drivers/iokit/MiniIOMobileFramebuffer.cpp`、`drivers/iokit/BoardGPU.cpp`）：
  - BoardGPU submit 等待循环在 `shownReading!=0` 期间每 10 ms 调 `hakios_display_freeze_written(shownSid)`
    （`waited==0` 起，避免 flip 锁存中或其它 surface 请求覆盖导致漏冻结）。
  - presenter 线程处理 `fFreezeSid` → `freezeFront(sid)`：仅当 `fPending==FLIP_NONE && fPendingSurface==NULL &&
    fFrontSurface->sid==sid` 时，保存/清零 `fScanTarget/fComposing/fBackBuffer/fOver/fBase`，用 `drawLayer()`
    把在屏帧画进 `flipBack()` 缓冲（`fFlipCount==1` 时即固件缓冲 0，耗时实测 4.7~21.6 ms），恢复字段后
    `flipShow(b,0)`；`pollFlipSettle()` 锁存时递减旧 `fFrontSurface->shownReading` 释放 GPU。
  - 面板任何时刻不扫描 GPU 正在写的内存；新 swap 到来后 `show()` 照常 scanout 新帧。
- 真机（`run-freeze3.bin`）：battery 100%→bootmenu-final.img→`marsauto run freeze3`（diag.auto）。
  health PASS `refused=0, system_app_restart=0, gpu_closed=0, gpu_client_refused=0, underruns_total=0, crash=14`；
  presents 826，BoardGPU TIMEOUT **0**（freeze/freeze2 为 1），`freeze refused` 0，`kept on a copy` 日志
  （上限 16）含 5.7~13.0 ms 拷贝耗时；`0 swaps came before the GPU work`（19 份统计全零）、
  `0 flushes not taken in 25 ms; 0 underruns`、`Cannot allocate`/`refused: a texture` 0。
  同 sid 连续 present 29 次（gap 33~201 ms）：freeze 消除了 200 ms 阻塞后 CA 复用链更快（一次停顿可能连续 2~3 帧
  同 canvas），每次写入都在 freeze 副本生效后，无半帧扫描。
  - 注意：`oem stop` 后留在 xnuloader 的状态不能直接再次 `marsauto run`（两次均 boot 失败回 Android）；
    必须 `adb reboot bootloader` → `bootmenu-final.img` → 等 xnuloader 再 run。
- 设备现状：`run-freeze3.bin` + `final-home.auto` 已留 iOS 桌面运行态；health PASS
  `refused=0, system_app_restart=0, gpu_closed=0, gpu_client_refused=0, underruns_total=0, crash=8`，
  留机日志无 `System shell connected`/`No system apps remain`/`submissions closed`/`AnnibaleGPU client refused`。
- 构建：Mac kernel `tmp-gpu/kernel-freeze3.bin` 22,258,928 B md5 `1e68a2a08991dc1687d5fb1abfa26e26`；
  payload `tmp-gpu/run-freeze3.bin` 53,721,040 B md5 `6b82ee83c88e1137fee98a54f093c8b8`。
- 保留证据：`tmp-gpu/live-freeze3/{freeze3.log,diag-maps.png,diag-maps2.png}`、
  `tmp-gpu/live-freeze3home/{freeze3home.log,freeze3-home.png}`、`tmp-gpu/kernel-freeze3.bin`、
  `tmp-gpu/run-freeze3.bin`。中间产物 kernel-freeze/2、run-freeze/2、live-freeze/2、md5 临时表已删。
