# Bluetooth LE on Darwin (static analysis)

`bluetooth.md` covers how a Qualcomm controller on a UART becomes something `bluetoothd` can
open. This document is about what happens **above** that H4 stream on the LE side: what
`bluetoothd` (Darwin's own, unmodified) sends when it scans, connects and advertises, what the
kernel answers, changes or translates on the way, and where the LE-specific contract between
Apple's host stack and a Broadcom-flavoured controller actually lives.

Nothing has been changed, built or run for it. Claims are marked as in the other static analyses:

* **[from the sources]** — read out of this tree, quoted with file and line;
* **[inferred]** — follows from those sources but is not written in them as such;
* **[needs the phone]** — cannot be settled without a run.

---

## 1. The position of LE in this port [from the sources]

**The kernel does not implement Bluetooth LE — it makes Apple's implementation work on this
controller.** There is no ATT/GATT/connection code anywhere in the tree (a grep for `gatt` over
`drivers/`, `kernel/lx/` and `darwin/userland/` returns nothing); every LE decision — scanning,
advertising sets, pairing, encryption, GATT — is `bluetoothd`'s, running unmodified against a
controller that answers H4. The kernel's whole LE role is a set of **quirks**: answers given
locally, commands rewritten, event bits patched, so that a Broadcom-trained host stack accepts and
drives a Qualcomm controller.

```
CoreBluetooth / Settings / apps
   ▼  XPC
bluetoothd (Darwin's own, MobileBluetooth-27xx)
   │  believes it talks to an iPhone 11's Broadcom controller
   │  sends Broadcom's multi-core scan commands, expects Broadcom's vendor answers,
   │  gives advertising sets their random addresses before the sets exist
   ▼  H4 over the Skywalk channel (bt_host.c's bridge thread)
┌─ kernel: bt_hci.h — the LE contract ──────────────────────────────────────┐
│ bt_translate   0xfe37→0x2041, 0xfe29→0x2042   (scan, Broadcom → HCI)     │
│ bt_untranslate the answer's opcode rewritten back to 0xfe37/0xfe29        │
│ bt_answer_here 0x204a, 0x0c5a/0x0c5b, 62 vendor-answer entries handled   │
│ bt_rewrite     0x1002 answer gets the LE command bits; vendor events and  │
│                the controller's debug ACL dropped                         │
│ bt_adv_*       0x2035 before 0x2036: refusal 0x42 absorbed, address       │
│                replayed when the set is made                             │
└───────────────────────────────────────────────────────────────────────────┘
   ▼  H4 at 115200 (mars) / 3.2 Mbit/s (redwood)
the controller (WCN-series on a SoC UART) — no LE logic of its own
```

Everything in the box is one header, `drivers/board/bt_hci.h` (477 lines), driven from the bridge
thread in `bt_host.c` (`carry()`, 707–844) and covered by host tests (`workbench/bt_hci_test.c`,
`workbench/bt_wcn6750_test.c`).

## 2. The LE contract, opcode by opcode [from the sources]

All of it is behind `bt_quirks=` (default `BT_Q_DEFAULT` = **all eight bits**, bt_hci.h 43–44):

| Bit | Name | What it does for LE |
| --- | --- | --- |
| 0x04 | `BT_Q_LE_COMMANDS` | patches the Read Local Supported Commands answer so the host believes LE is there (§2.4) |
| 0x10 | `BT_Q_LEGACY_LE` | answers 0x204a locally so the controller never sees the extended-advertising init command (§2.2) |
| 0x40 | `BT_Q_SCAN` | Broadcom's multi-core scan carried out as HCI's extended scan (§2.1) |
| 0x80 | `BT_Q_ADV_ADDRESS` | the advertising set's random address dance (§2.3) |
| 0x01/0x02/0x08/0x20 | vendor, errdata, vendor events, debug log | not LE-specific but on every LE run: vendor commands answered, 0x0c5a/0x0c5b answered, the controller's 0xff events and its debug ACL (handle 0x2edc) dropped |

### 2.1 Scanning: 0xfe37/0xfe29 → 0x2041/0x2042 (`bt_translate`, bt_hci.h 286–331)

`bluetoothd` takes the phone for an iPhone 11 and scans with Broadcom's multi-core commands
(senders `bluetoothd+0xe9db8`, `+0xeab04`):

* **0xfe37** `OlympicLESetScanParametersMultiCore` → **0x2041** `LE Set Extended Scan
  Parameters`: keeps own-address type, filter policy and PHY mask; per PHY emits the 5 bytes
  (scan type, interval, window); **drops the two core bytes and each core's third 16-bit value**.
* **0xfe29** `OlympicLESetScanEnable` → **0x2042** `LE Set Extended Scan Enable`: enable bit,
  duplicate filter, duration, period (the comment records that `bluetoothd` writes duration before
  period).

The answer's opcode is rewritten back to 0xfe37/0xfe29 (`bt_untranslate`, 334–352) so the host
sees its own command completed; the pending pair is tracked four deep (bt_host.c 697–700, 749–775,
800–806). **The reports themselves pass through untouched**: LE Meta (0x3e) with subevent 0x02
(legacy) or 0x0d (extended advertising report) go to `bluetoothd` as the controller said them —
they are only filtered out of `bt_trace` output when the trace was armed through the sysctl after
boot (`trace_some`, bt_host.c 109).

### 2.2 Staying legacy: 0x204a answered here (bt_hci.h 234–236)

The one extended-advertising command in `bluetoothd`'s initialisation, **0x204a** `LE Read
Periodic Advertiser List Size`, is answered locally with status 0 and the value **16** ("what one
such controller said itself"). The controller therefore never receives it, and per Core 5.x Vol 4
E 3.1.1 a controller that *has* received an extended-advertising command may then refuse legacy LE
scanning — which is exactly the refusal the code exists to prevent. `bluetoothd`'s later legacy
scan sequence (0x2007/0x200b/0x200c) keeps working. Test: `bt_hci_test.c` scenario `legacy_le`
(111–119) — answered with the quirk on, sent with it off.

### 2.3 Advertising sets: 0x2035 before 0x2036 (`bt_adv_*`, bt_hci.h 382–475)

At its start `bluetoothd` gives five advertising sets (handles 0, 1, 2, 4, 5) their random
addresses (**0x2035** `LE Set Advertising Set Random Address`) **before** any set exists
(**0x2036** `LE Set Extended Advertising Parameters`). Core 5.x Vol 4 E 7.8.52 makes a controller
refuse that with **0x42 Unknown Advertising Identifier** — seen five times at every start (the
observation that produced this quirk). The sequence the code runs instead:

1. 0x2035 → the controller refuses 0x42 → the refusal is rewritten to **status 0**, and the
   address is **kept** (452–457).
2. 0x2036 for a kept set, status 0 → the answer is **HOLD**ed; the kernel sends its own 0x2035
   (set + the kept address) first (458–473), and when that completes, the held 0x2036 answer is
   delivered — so `bluetoothd`, which waits for it before enabling the set, proceeds.
3. 0x203c (set removed), 0x203d (all removed) or 0x0c03 (reset) forget the kept addresses
   (420–428).

The bridge holds one command at a time in each direction, so the last 0x2035/0x2036 sent are the
ones answered (the comment at 388–391). This closes the redwood "Not yet" line
`advertising: … refused as it should (0x42)` in `bluetooth.md` 252–253 — **the code now answers
it** [from the sources]; whether mars's controller has been *seen* to go through the dance is
§6.

### 2.4 Making the host believe in LE: the 0x1002 patch (bt_hci.h 366–378)

`Read Local Supported Commands` (opcode 0x1002) is answered by the controller honestly — and this
controller's honest answer lacks the bits a Broadcom-trained host counts on. On an otherwise
untouched, status-0, ≥71-byte answer the kernel ORs in:

* **octets 25–28 |= `f7 ff ff 7f`** — "the LE commands of 4.0 to 4.2";
* **octet 24 |= `0x60`** — LE Read Buffer Size, LE Read Local Supported Features;
* **octet 18 |= `0x0c`** — Read/Write Default Erroneous Data Reporting (with quirk 0x02), which
  `bt_answer_here` then answers (230–233).

Only ORs: the controller's own bits survive; a failed or short answer is left alone. Host test:
`bt_hci_test.c` `supported_commands` (161–186).

### 2.5 Vendor commands the LE path leans on (62 entries, bt_hci.h 133–216)

Every OGF 0x3f command (with `BT_Q_VENDOR`) is answered locally with status 0: mostly zeros sized
by a table read off `bluetoothd`'s parsers (the length audit `bluetooth.md` describes), plus
0xfd1b's first byte (the command's first parameter, or 0x51 if it is zero, then 63 zeros) and the
echoed first parameter (sub-command) of 0xfd23, 0xfce9 0x37/0x38 and 0xfe2c (bt_hci.h 247–268). The
LE-heavy ones: 0xfce9's
LE-Meta sub-commands (tracking/matching), 0xfe2c's advertising buffers and match tables, 0xfd48
`CreateMultipleAdvInstance`, 0xfce2's extended scan/adv limit setters, 0xfff2/0x04 connection-event
counter. **[inferred]** the consequence: whatever those offload features would have done
advertising- or scan-matching-wise is silently no-op'd — acceptable because `bluetoothd` falls back
to host-side behaviour, but it is why nothing may be concluded from their absence without a trace.

## 3. What carries the stream (mars) [from the sources]

* **Board**: `arch/arm64/boot/dts/mars/board.dts` — feature `bluetooth-wcn-uart` (line 12),
  `bluetooth { }` (41–58): QUP UART `0x890000`, pins 68–71, `enable-gpio = 65`, `sw-ctrl = 153`,
  supplies and `rf-clock = "rfclka1"`, firmware **`hpbtfw10.tlv` + `hpnv10.b25`** (the phone's
  own, from its Android). **[inferred]** the controller is the Wi-Fi/BT companion of the
  WCN6855 (`wifi-wcn6855` on the same board) — a QCA6490-class part on the SoC's UART.
* **Driver**: `drivers/board/bt_uart.c` — bring-up at 115200, patch and NVM sent, then
  `board_bt_start(&qualcomm_uart)` hands the H4 stream to the bridge. Its `mode == 2` path
  publishes the `bluetooth` IOService **early** (1402–1411) — the fix recorded in `RESULTS.md`
  911–917 for bluetoothd racing the service's publication.
* **Host side**: `BoardBluetooth.cpp` publishes `local-mac-address` (from `/chosen`
  `mac-address-bluetooth0`) and `transport-encoding = 3` (H4BC); `bt_host.c` gives `bluetoothd`
  the Skywalk channel and the kernel control `com.apple.uart.sk.bluetooth`; opening the Skywalk
  channel clears the previous session's queued RX packets and TX bytes (`pipe_connected`,
  157–166), and the debug socket's first connect clears stale TX bytes (`control_connect`,
  458–472).
* **Session identity**: the Bluetooth address derives from the loader's `identity=SEED`; without a
  stable seed the address changes every boot and pair records stop matching (`RESULTS.md` 930–937).

## 4. What has actually been seen [from the sources — `RESULTS.md` 906–937, 2026-12-24]

The `bluetooth.md` "Not yet" lines predate this run; mars has since shown:

* single `bluetoothd` (pid 38) with the early-publish fix; BlueTool's boot/init answered with
  state 2; channel opened;
* **the translations on the wire**: `0xfe37 → 0x2041`, `0xfe29 → 0x2042` completing, no
  `No bluetooth` errors;
* Settings > Bluetooth **ON by default after boot**, "可被发现为 iPhone", a scan finding nearby
  devices (headphones, a MacBook, two others), normal inquiry/scan-enable results;
* **end-to-end pairing with a Windows PC** — matching 6-digit codes both sides, device listed
  under 我的设备, and **surviving a reboot** once `identity=SEED` was pinned.

Still without a recorded result anywhere in `mars-data`: **advertising** (`blue_test adv` —
`bluetoothd`'s 0x2035/0x2036/0x42 dance seen live, the set enabled, a PC hearing the phone's
advertisement) and **an LE connection with GATT** (`blue_test connect`, which reads services and
characteristics). Both are code-complete; neither has an on-device line in the record.

## 5. The tools and tests [from the sources]

| Where | What |
| --- | --- |
| `workbench/bt_hci_test.c` | the LE contract as data: lengths, what is answered here, `legacy_le` (0x204a), `supported_commands` (the three OR-patches, controller's own bits kept), vendor answers |
| `workbench/bt_wcn6750_test.c` | 0xfe37→0x2041 / 0xfe29→0x2042 byte-exact, the un-translate round trip, the **0x2035/0x2036 address state machine** (refusal → keep → hold → replay → release), event/debug drops |
| `workbench/bt_host_test.c` | the kernel control: one socket at a time (a second refused while `bluetoothd` is half-way through a packet, and that packet still reaches the controller whole; a foreign unit's write/settings refused) — host-runnable |
| `darwin/userland/blue_test.m` | **CoreBluetooth end-to-end**: `blue_test adv [SEC]` (CBPeripheralManager advertises `HakiOS` + service FFF0), `scan` (CBCentralManager lists LE devices), `connect UUID` (GATT: services + characteristics). Built at `root26-darwin.sh` 88–92, copied to `$T/bin/blue_test` at 120 |
| `darwin/userland/cb_barrier.c` | bounds `-[CBXpcConnection _sendBarrier]` to 100 ms so Settings does not hang when bluetoothd answers "No bluetooth on this device" — a workaround-shaped hook in the tree, documented as such, `cb_barrier=1` reverts it |
| `darwin/userland/inject_bluetool.c` | answers BlueTool's boot/init XPC with `kern.hakios.bt_state` |
| `mars-data/hakios-port/tools/ble_scan.py` | PC-side observer (bleak): whether anyone hears LE advertisements, Apple's 0x004c manufacturer data among them — the far end of `blue_test adv` |
| `mars-data/hakios-port/tools/win_bt_scan.py` | Windows-side watcher: whether Windows sees the phone as classic+LE, paired flag, RSSI — used in the pairing round |
| `bt1..bt5.auto` | bring-up/state rounds around `bt-uart` (`bt1` waits for `bt-uart: done`): `log`, `ps`, `tail oslog-boot.txt`; no Settings UI or `bt_trace` |
| `bt-test1.auto`, `bt-pair1.auto` | `bt_trace 600`/`500`, open the Bluetooth settings, screenshots (`bt-test1` greps oslog for `bluetoothd`, `bt-pair1` takes the scan/pair series), then `log bt` |
| `bt-verify.auto`, `bt-final.auto` | open the Bluetooth settings, take the `verify_bt*`/`final_bt*` screenshots and battery check, `log`; no `bt_trace` |

## 6. What is settled and what is not

### Settled statically [from the sources]

- The complete LE command/event contract, opcode by opcode, in one auditable header with host
  tests for each clause.
- The scan path is proven on mars's own controller (translations on the wire, scan results,
  pairing with a Windows PC, persistence across reboot with a pinned identity).
- The advertising path's design — absorb 0x42, replay the address when the set is made — is
  code-complete and tested off-device.

### Not settled — the ladder [needs the phone, nothing to run before approval]

1. **Advertising out.** `blue_test adv 60` + `ble_scan.py` on a PC: does an LE advertisement from
   the phone appear, does it carry Apple's 0x004c data, and does the log show
   `advertising set %u made: given the random address` (bt_host.c 814–817) — i.e. did the
   0x2035/0x2036 dance actually run on this controller, or does mars's `bluetoothd` skip it?
2. **LE connection + GATT.** `blue_test connect <uuid>` against a known peripheral: services and
   characteristics listed, no disconnect loop. This exercises LE connection-complete events
   (0x3e subevents 0x01/0x0a) and ACL flow through the bridge at connection speeds.
3. **Scan under load.** A busy place's back-to-back extended reports vs the bridge's
   eight-packets-a-turn turn-taking (bt_host.c 791–797): any visible lag stopping/restarting a
   scan from Settings while devices pour in.
4. **The full default-quirk set on this controller** (`BT_Q_DEFAULT = 0xff`): with every quirk on,
   confirm no user-visible feature silently no-ops — the §2.5 consequence, observable only on air.
5. **Reconcile `bluetooth.md`** after 1–2: its quirk table (84–90) lists only bits 0x01–0x10 and
   its "Not yet" (128–138, 248–259) predates both `BT_Q_ADV_ADDRESS` and the 2026-12-24 pairing
   run. That is a doc edit, made only when you say so.

### Open risks

- **`cb_barrier` is workaround-shaped** (a method swizzle with a timeout) — permitted today
  because it is bounded, opt-out (`cb_barrier=1`) and documented, but it is the first thing to
  replace with a root-cause fix if bluetoothd's barrier behaviour is understood better.
- **Vendor-command blanket answers** mean an LE feature that lives behind a Broadcom vendor command
  is faked rather than implemented; the failure mode is silence, not error — traces are the only
  instrument.
- **Privilege** (`bluetooth.md` "Not yet"): the kernel control is not `CTL_FLAG_PRIVILEGED` and the
  nodes are 0666 — any process the sandbox lets through could drive the controller, including its
  LE advertising. What bluetoothd's sandbox actually requires is a phone question.
- **115200 baud** carries keyboards, mice and LE (the doc's line); an LE audio (LC3) profile or
  heavy GATT traffic would want the faster UART and in-band sleep, neither of which this port runs.

---

## 7. Source index

* The contract: `drivers/board/bt_hci.h` (quirks 28–44, answers 222–270, translate 286–352,
  rewrite 357–380, advertising address 382–475, vendor table 133–216).
* The bridge: `drivers/board/bt_host.c` (trace filter 99–117, pipe 129–419, kernel control
  421–592, `carry()` 707–844, start 852–896).
* Service and MAC: `drivers/iokit/BoardBluetooth.cpp` (properties 51–89).
* mars's controller: `arch/arm64/boot/dts/mars/board.dts` 41–58, `drivers/board/bt_uart.c`
  (early publish 1402–1411), firmware `firmware/mars/fw/hpbtfw10.tlv`.
* Host stack hooks: `darwin/userland/blue_test.m`, `cb_barrier.c`, `inject_bluetool.c`;
  jobs in `darwin/userland/root26-darwin.sh`.
* Tests: `workbench/bt_{hci,wcn6750,host,uart,qca,queue}_test.c`; device/host tools under
  `mars-data/hakios-port/tools/` (`ble_scan.py`, `win_bt_scan.py`, `bt*.auto`).
* Proven run: `mars-data/hakios-port/RESULTS.md` 906–937 (2026-12-24); the earlier redwood
  observations and the general architecture: `Documentation/bluetooth.md`.
* The other tree: `subrepos/mars26/kernel/xnu/files/bsd/dev/annibale/annibale_bt_*.c` — the K90's
  own, separate implementation (no translate/adv-address/supported-command patch; its own legacy
  `le_scan()` and a blanket vendor responder); see `subrepos/README.md`.
