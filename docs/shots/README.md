# Screenshots

Raw framebuffer captures from the phone's display, taken over USB while the
kernel ran: `fastboot getvar screen` (geometry), `fastboot oem screenshot`
(stages the raw BGRA framebuffer), `fastboot get_staged fb.raw`, then
`tools/fb2png.py fb.raw out.png <width> <height> <stride>`.

| File | What it shows |
| --- | --- |
| `ios26-boot-apple-logo-1440x3200.png` | 2026-12-14, non-RAM boot (HS-G3 UFS, disk root) at `first_frame`: the white Apple logo on black, 1440x3200. The loader's own command log lines are drawn over the top and bottom (the loader still writes its status to the same framebuffer while serving the probes). |
| `ios26-boot-apple-logo-kernel-recording.png` | 2026-12-14, run185: the same boot screen taken from the kernel's own screen recording (`rec_secs=900 rec_ring=1 rec_step=3`, `oem recording` after `oem stop`, decoded with hackios-mars `tools/recording.py`). 375x812 (one pixel of every 3), no loader overlay: black with the white Apple logo. |
| `ios26-lock-screen-375x812.png` | 2026-12-15, run196: iOS 26 lock screen (Wed 31 Dec, 4:03, status bar, "Swipe up to open", home indicator) from the same kernel recording, frame at 201.0 s kernel time. First run with the iPhone12,1 loader identity (`out/mars30.hkub.gz`), cache5 (SIL abort bypassed), `langid.inv` present; first_frame 171.7 s, lock screen ~200 s, no abort. |
| `ios26-home-screen-375x812.png` | 2026-12-15, run199 (frame at 217.58 s kernel time): the iOS 26 home screen — dock, Search pill, black wallpaper, status bar — after `libannibale-touch` replayed bottom-edge swipes to unlock. Run200 (N104 EventTimingProfiles added) shows the same home screen with no Misconfigured Device dialog. |
| `ios26-misconfigured-dialog-375x812.png` | 2026-12-15, run199 (frame at 236.72 s): the UIKit *Misconfigured Device* alert (`Default Event Timing Profile is missing (/System/Library/EventTimingProfiles/N104.Default.plist)`) caused by the iPhone12,1 (N104) loader identity; fixed in run200 by copying the V54 profiles to N104 names. |
| `ios26-live-lock-screen-1440x3200.png` | 2026-12-15, run203: live `tools/iosctl.py shot` through the host control channel (loader `oem screenshot` + kernel shadow framebuffer), after `iosctl.py sh "button 1"` woke the display. Full 1440x3200, no loader overlay. |
| `ios26-live-home-screen-1440x3200.png` | 2026-12-15, run203: live home screen (dock, Search, black wallpaper, status bar) at 1440x3200 from the same control channel after `iosctl.py sh "swipe 562 2350 562 600 12 8"` unlocked the phone. Clean: the kernel's shadow copy of the panel hides U-Boot's `[oosexgang]` fastboot status lines. |
| `ios26-live-home-trollstore-1440x3200.png` | 2026-12-15, run204 (`cl77`, `mars34`, `ufs_write=1`): home screen after the new root image with `/Applications` restored, `/jb` and `/annibale` (`TrollStore.app`, `trollstorehelper`); icons **Sileo**, **TrollStore** and **SileoTest** (an IPA installed by TrollStore) are on the page. |
| `ios26-trollstore-installed-sileotest-1440x3200.png` | 2026-12-15, run204: `/bin/trollstorehelper install /private/var/tmp/ipa/test2.ipa`, where the IPA was pushed from the host through `oem push` + `kern.annibale.inbox` + annagent `pull`; the installed bundle (`com.annibale.sileotest` in `/private/var/containers/Bundle/Application/E2847E61-…/Sileo.app`) is opened with `trollstorehelper open` and shows Sileo's notification prompt. |
| `ios26-sileo-featured-1440x3200.png` | 2026-12-15, run204: the TrollStore-installed `SileoTest` running its main UI (Featured / New / Sources / Packages / Search) after the notification prompt is dismissed. |
| `ios26-home-persisted-var-1440x3200.png` | 2026-12-15, run205: second boot of the same kernel + root image after `iosctl.py stop`; `/private/var` was loaded from ANNFS on the darwin tail (`var_disk_loaded=1`) — app icons rendered from the persisted icon cache, the installed dpkg package and TrollStore containers were still present. |
