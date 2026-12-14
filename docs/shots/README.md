# Screenshots

Raw framebuffer captures from the phone's display, taken over USB while the
kernel ran: `fastboot getvar screen` (geometry), `fastboot oem screenshot`
(stages the raw BGRA framebuffer), `fastboot get_staged fb.raw`, then
`tools/fb2png.py fb.raw out.png <width> <height> <stride>`.

| File | What it shows |
| --- | --- |
| `ios26-boot-apple-logo-1440x3200.png` | 2026-12-14, non-RAM boot (HS-G3 UFS, disk root) at `first_frame`: the white Apple logo on black, 1440x3200. The loader's own command log lines are drawn over the top and bottom (the loader still writes its status to the same framebuffer while serving the probes). |
