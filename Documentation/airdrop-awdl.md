# AirDrop over AWDL (static analysis)

AirDrop (隔空投送) on this phone rides on AWDL: Apple's Wi-Fi peer link. Darwin's own daemons do
the talking — `wifip2pd` browses and publishes, `sharingd` decides who may see whom — and what they
need from the port is an `awdl0` interface that behaves like Apple's: a second, AWDL-flavoured
interface under the same Wi-Fi controller, a dwell loop that puts the radio on the social channels
in time slices, an event pipe for their peer frames, and the service records (`_airdrop` and its
kin) put on the air exactly as Apple's stack writes them.

This document is the static analysis of that path as the tree carries it: what each file implements,
how a frame gets from `wifip2pd` to the WCN6855 firmware and back, what the test scripts ladder up
to, and what is known only from the sibling workspace where it first worked. Nothing has been
changed, built or run for it.

Claims are marked as in `speaker-cs35l41.md` and `microphone-wcd938x.md`:

* **[from the sources]** — read out of this tree (`kernel/lx/`, `drivers/board/`,
  `drivers/iokit/`), the patch files, the automation scripts or the sibling workspace's analysis
  documents, quoted with file and line or function;
* **[inferred]** — follows from those sources but is not written in them as such;
* **[needs the phone]** — cannot be settled without a run; it belongs on the ladder in "What to
  check on the phone".

The repository state it describes: `7674becd` plus the uncommitted in-flight changes of the working
tree (station power save in `sta.c`/`sta.h`/`apple80211.c`/`lx_80211.c`, auto-lock in
`inject_backlight.c`, other pending edits in `adreno.c`, `cpufreq.c`, `gic_v3_irq.c`,
`psci_smp.c/h`, `kernel/patches/0002-platform-arm64.patch`, `userland/userland/mkjobs.py` and
`Documentation/README.md`) — those are read here as they stand and are not part of the AWDL design.

---

## 1. The shape of the thing [from the sources]

```
sharingd / wifip2pd / mDNSResponder / SFAirDrop UI        (Darwin, original binaries)
   │  Apple80211 ioctls on awdl0: set 120 (services), set 415 (presence),
   │  get 96/97/117/134 (virtual-if role/parent/sync)          drivers/board/apple80211.c
   │  HakiosAWDL user client: event 46 (sync role), event 48 (action frame)
   │  entitlement com.apple.wifi_awdl.event_monitor            drivers/iokit/BoardWLAN.cpp
   ▼
awdl0 — the BSD interface                                     drivers/board/net.c
   │  IPv6 only, time-tagged TX queue, service store (D2D TLVs in, wire TLVs out)
   │  peer table → ifnet_notice_node_presence on req 415
   ▼
the station thread asks for a dwell                            drivers/board/sta.c
   │  asked_awdl = 2437 / 5745, 192 ms re-ask, yield when a station request waits
   ▼
lx_awdl_listen(frequency) — the dwell loop                     kernel/lx/src/lx_awdl.c
   │  P2P_DEVICE vif + remain_on_channel(56 ms) + monitor filter
   │  PSF/MIF built by the pinned UniXNU protocol core (nw_awdl_proto)
   │  ≤6 data frames a round, backpressured by pending WMI
   ▼
ath11k (WCN6855) off-channel TX/RX                             kernel/lx/ath11k-patches/*.patch
      P2P_DEVICE + TX_OFFCHAN → WMI management TX path; unicast data →
      WMI_OFFCHAN_DATA_TX_SEND; monitor RXDMA filters → lx_awdl_receive(monitor=true)
```

Three properties the design turns on:

- **The radio is shared with the station.** AWDL never owns the chip: every dwell is a window the
  station thread asks for while nothing else wants the radio (`lx_os_awdl_yield` gives it up the
  moment a power/leave/join/scan request waits, or the link/services are gone, sta.c 115–124),
  and a power, leave or join request cancels the dwell ask outright (sta.c 255–258).
- **The protocol core is not ours.** Election, sync, channel-sequence, PSF/MIF, service TLVs are
  UniXNU/Ath12kWifi's `nw_awdl_proto`, fetched at build time pinned to
  `AWDL_REV=1846d2db…` with sha256 checks (kernel/lx/build.sh 91–115) and patched once:
  the sync-parent RSSI floor −65 → −95 dBm (kernel/lx/awdl-patches/0001-sync-parent-rssi-floor.patch,
  because monitor RSSI swings low). Our code is the glue: the dwell loop, the interface, the
  records, the event pipe.
- **Apple's daemons are the original binaries.** Nothing AirDrop-shaped is reimplemented in
  userland: `wifip2pd` is started as a job (darwin/userland/root26-darwin.sh 34), and the whole
  point of the kernel side is that Apple's own code finds its own interfaces.

---

## 2. What each file implements [from the sources]

### 2.1 The dwell loop — `kernel/lx/src/lx_awdl.c` (462 lines)

`lx_awdl_listen(frequency)` (237–462) is the whole AWDL session:

* **Entry guards** (240–252): the radio up, a station joined with a channel, `remain_on_channel`
  and `cancel` present in the ops, and the target frequency ≠ the home channel (else `EBUSY`).
* **Setup** (255–323): a window and an aligned `ieee80211_vif`; the P2P MAC derived from the
  station MAC (`nw_p2p_derive_mac`), overridden by awdl0's own address when it exists; the protocol
  core created once per association (`set_enabled(AUTO)`, country from the regulatory domain,
  `omit_mask = NW_AWDL_OMIT_VERSION` — the Version TLV would identify a macOS sender); hostname and
  service TLVs copied in while awdl0 exists; vif type `NL80211_IFTYPE_P2P_DEVICE`; the monitor
  prepared (`lx_ath11k_awdl_monitor_prepare`).
* **The round** (326–399): `dwell = 56 ms`, `listen_ms = dwell − 16` (16 ms reserved for
  teardown); `remain_on_channel(channel, 56, sync ? ROC_TYPE_MGMT_TX : ROC_TYPE_NORMAL)` where
  `sync` means awdl0 has an address and the channel is not `NO_IR`; monitor up and filtered; then,
  under `sync`, peers expired, up to 24 ms of wait for a first rx slot with its ingest, and — if a
  peer is known or services are registered and less than 30 ms has passed — one control frame
  (MIF when hostname and services exist, otherwise PSF) followed, while a peer is known and before
  the same 30 ms deadline, by a burst of **≤6 data frames** from `lx_os_awdl_dequeue` with
  `lx_ath11k_awdl_pending_tx()` as backpressure and `deliver_data` as frames arrive; the rest of
  `listen_ms` is slept out (unless an error).
* **Teardown per round** (400–419): filter off, `radio->awdl` cleared, ROC cancelled.
* **Between rounds** (423–446): `consume_actions()` runs with the wiphy dropped (peers expired,
  sync role published, every action frame handed up, data delivered); the loop goes on only while
  awdl0 has an address, `service_tlv_len` is non-zero and `setup_ms < listen_ms` (stopping with
  `ETIMEDOUT` when the last fails, 0 otherwise). Then `next_channel()` picks the next frequency —
  returning 0 (ending the session) when station work waits. Without a master it pauses 64 ms and
  alternates 2437↔5745 (staying on the previous one rather than moving to the home channel); with
  a master it looks `NW_AWDL_SLOT_US` slots ahead through `nw_awdl_proto_current_freq_mhz` (with
  `nw_awdl_proto_slot_offset_us`), accepts any sequence frequency in 2412–5825 except home,
  sleeping in ≤32 ms yielding steps until the chosen slot is at most 36 ms away.

`lx_awdl_receive` (52–95) classifies what the radio hears: monitor frames are counted; data frames
(`0x08/0x88`) are decapped into a 32-frame window; beacons counted; **everything else goes into the
protocol core's rx ring** (sync, PSF, MIF, action frames). The RX hooks in `lx_80211.c` feed it from
the station path too — beacon (996), action `0xd0/0xe0` (1003), and data while listening (1010).

### 2.2 The interface — `drivers/board/net.c` (awdl0)

* `awdl_attach` (818–901) allocates `awdl0`, `IFEF_AWDL` + `IFEF_NOACKPRI`, a random locally
  administered MAC, and calls `HakiosWLANStart("awdl0", …)` so IOKit publishes it (§2.4).
* **TX**: `awdl_start` only wakes the station thread (715–719); packets wait in XNU's own queue,
  time-tagged at `pre_enqueue` (693–711) because FQ-CoDel would clear the timestamp;
  `lx_os_awdl_dequeue` (721–752) returns one packet per call after inspecting at most 16 queued
  ones, dropping anything for a link that is down, queued before this link came up, older than
  2 s, or not IPv6 (`0x86dd` — AWDL on this port carries IPv6 and nothing else).
* **RX**: `lx_os_awdl_input` (779–787) accepts only IPv6 to a multicast or our own address, and
  `awdl_input_frame` puts it on the interface. Peers heard over sync are recorded by
  `lx_os_awdl_seen` (446–469) and announced to the IPv6 stack with
  `ifnet_notice_node_presence` **only after wifip2pd confirms them** with Apple80211 set 415
  (`hakios_awdl_presence`, 471–499) — the ND6ALT neighbours are not ours to invent.
* **Services**: `hakios_awdl_services` (553–653) takes Apple80211 set 120 — the raw D2D dictionary
  wifip2pd writes — refuses non-local peers and fragments (`EOPNOTSUPP`, the first 16 logged),
  keeps the raw bytes for exact removal, and re-encodes on every change (§2.5). Add wakes the dwell
  loop (648); remove-to-empty clears the peers and the sync role (650).

### 2.3 The records — `drivers/board/awdl_services.h` (169 lines)

`awdl_encode_services` converts wifip2pd's D2D dictionary into on-air AWDL service TLVs:

* the five services the file knows: `_airdrop` (pointer code 7), `_appsvcprepair` and
  `_applicationservicepairing` (10), `_airplay` (1), `_raop` (4) — the compressed-label bases
  `0xc007/0xc00a/0xc001/0xc004`;
* browse requests (TLV type ≠ 2) are local filters and are not put on the air (61–64);
* labels are rewritten from the local dictionary's `c00c` = `_tcp.local` to AWDL's implicit local,
  the reverse-IPv6 PTR gets its `ip6.arpa` suffix (80–95), and only a label ending `c0 0c` with a
  known service name is emitted (96–111);
* a CRC-8 (poly 0x07) service-hash bitmap over name + `_tcp.local` (112–119), then PTR, SRV, TXT in
  that order with the trailing `0xc00c` fixup (120–151), under a header with type 6, a bumped SUI
  and the compacted bitmap (153–165).

This encoder is the fix for one of the recorded failure rungs: `wifip2pd: Failed to parse
event[48]` — raw D2D records had been mirrored to it, and only this conversion made its parser
accept them (sibling workspace's RCA §12, failure at line 253). Its host test lives only in the
K90 copy (`subrepos/mars26/kernel/tools/tests/test-annibale-awdl-services.c`).

### 2.4 What Darwin sees — `apple80211.c` and `BoardWLAN.cpp`

* **IO80211**: `HakiosWLANStart("awdl0", …)` (BoardWLAN.cpp 492–593) publishes an
  `IO80211P2PInterface` with role **`"AirLink"`** under the radio controller — the name `wifip2pd`
  looks for — plus a `HakiosAwdlClient` user client gated by the entitlement
  `com.apple.wifi_awdl.event_monitor` (199). wifip2pd probes the client (selector 0 answers the
  DRIVER_VERSION string), declares the event channel (selector 5 returns 1), sets up the ring and
  cursor page (selector 3), registers its async notification (selector 2) and stops it with
  selector 4; memory type 1 is the 64 KiB ring mapped read-only, type 2 the cursor/state page
  read-write (selectors 1/7 just report no socket/kernel-driver request path). The kernel posts
  **event 46 = sync role** and **event 48 = AWDL action frame** (341–457), layout asserted against
  UniXNU-sheng's `WifiAwdlIoucRing.h`.
* **Apple80211**: the awdl branch of `hakios_apple80211_ioctl` (1165–1223) answers only what an
  AWDL virtual interface answers — get 96 `VIRTUAL_IF_ROLE` → 6, get 97 → `"en0"` (needs
  `req_len ≥ 4`), get 117 `AWDL_SYNC_ENABLED` → whether a sync role is held (`{1, 0, role != 0}`),
  get 134 → `{1, role}`, set 120 (services), set 415 (presence), get 12/19 — everything else
  `EOPNOTSUPP`. The capability bitmap (429–437) sets **bit 32, the AWDL bit, only when awdl0
  exists** — the bit whose absence produced `wifid: AWDL is not supported` on an earlier rung.

### 2.5 The scheduling — `drivers/board/sta.c`

`asked_awdl` is set by `hakios_sta_awdl_wake` (96–107: awdl0 has services or IPv6 waiting →
2437 MHz) and re-asked automatically at the deadline; the thread prefers power/leave/join over it,
then scan, then powersave, then the dwell (sta.c 255–286). After a dwell returns 0 or `EBUSY`
while joined and still requested, it alternates `awdl_social` 2437↔5745 (any other requested
frequency becomes 2437) and re-asks after 192 ms (393–396). The sysctl
`kern.hakios.wifi_awdl_listen` (128–157) is write-only (`CTLFLAG_WR`) and accepts only **2437 /
5220 / 5745** (`EINVAL` otherwise, `ENXIO` without a radio, `EBUSY` while another request is
pending): writing it is how the ladder's first rung forces one diagnostic dwell without any daemon.

### 2.6 The driver patches — `kernel/lx/ath11k-patches/`

Against `linux-7.0.14`'s `drivers/net/wireless/ath/ath11k/`:

* **`awdl-p2p.patch`** (generated by `mars-data/hakios-port/tools/mk_awdl_patch.py`) — off-channel
  TX: P2P_DEVICE frames with `IEEE80211_TX_CTL_TX_OFFCHAN` route into the WMI management-TX path;
  the ROC arg builder sets promisc/offchan flags and bounds the dwell to the requested duration;
  unicast off-channel data is switched to `WMI_OFFCHAN_DATA_TX_SEND_CMDID` **only if the firmware
  advertises `WMI_TLV_SERVICE_OFFCHAN_TX_WMI` or `WMI_TLV_SERVICE_OFFCHAN_DATA_TID_SUPPORT`, else
  `-EOPNOTSUPP`**; plus the flush and pending helpers the dwell loop calls while still on-channel.
* **`zz-awdl-monitor.patch`** (recorded from the working-tree monitor edits, RESULTS.md 938–940;
  its `mac.c` helper block is what `patch_mac_filter.py` writes) — RX: the RXDMA buffer-ring filter
  rework (station subscription kept, beacon + action + station data filters added during a dwell);
  a single-skb monitor frame (no skb chain) is fed to `lx_awdl_receive(monitor=true)` unless its
  FCS failed, then freed rather than passed on to mac80211, while multi-skb chains continue on the
  normal path; `lx_ath11k_awdl_monitor_prepare`/`_up` are no-op stubs returning 0 while
  `_filter`/`_delete` do the ring reconfiguration and drain; plus the RXDMA-error tolerance the
  monitor frames would otherwise trip.
* **`awdl-patches/0001-sync-parent-rssi-floor.patch`** — the protocol core's −95 dBm floor.

### 2.7 The two trees — `subrepos/mars26` [from the sources]

`subrepos/README.md`: `mars26/kernel/` is a preserved copy of the **sibling
`hackios-redmi-k90-annibale` (annibale, SM8750, ath12k) tree** — the workspace where AWDL was first
proven on a phone. Relation to this tree:

* `annibale_awdl_services.h` ≡ `drivers/board/awdl_services.h` except the include guard — one
  file, two ports;
* `lx_awdl.c` is a driver-flavoured fork: ath12k vs ath11k hooks, a second derived MAC for the
  monitor vdev, `data[8]` vs `data[32]`, monitor-only decap vs both, 2437/5745-only sequencing vs
  all social channels, and the debug prints stripped here (RESULTS.md 938–943);
* the host tests (`test-annibale-awdl-services.c`, `test-annibale-awdl-queue.py`) exist only there;
* its userland carries `inject_sb26_airdrop.inc` (at
  `subrepos/mars26/userland/userland/src/inject/`) — `SFAirDropDiscoveryController`'s `-init`
  returns an offline singleton when awdl0 is missing so the SpringBoard runloop does not deadlock
  — which the active `darwin/userland` tree here does not have [inferred: relevant only if mars
  hits the same first-boot deadlock].

**[from the sources]** the proven run lives in the sibling workspace:
`hackios-redmi-k90-annibale/docs/analysis/2026-12-01-rca-p17-airdrop-awdl.md` records a native
Mac→phone AirDrop completing on 2026-12-14 (PNG byte-identical both ways) and the 2026-12-16
default-config acceptance (160 663 B in 6.477 s). Mars has never completed one:
`README.md` 47 says 隔空投送 ❌ "AWDL 时序问题未解决，已暂停", and `RESULTS.md` 908–909 records the
pause at the user's request on 2026-12-24 ("把蓝牙搞定就好了").

---

## 3. The test ladder the scripts encode [from the sources]

`mars-data/hakios-port/tools/*.auto` — each rung one boot, all after
`wait-log … bt-uart: identification complete` (AWDL rides on the same `wifi=1` payload):

| Rung | Script | What it does |
| --- | --- | --- |
| 1 | `awdl1/3.auto` | write/read the `kern.hakios.wifi_awdl_listen` sysctl (2437) — a forced dwell with no daemon — and tail `oslog-boot.txt` (with `ps`) |
| 2 | `awdl4.auto` | open Photos — a browse context that makes the stack want AWDL |
| 3–7 | `awdl5..9.auto` | Control Center: swipe down, long-press connectivity, tap the AirDrop tile, tap the receiving-mode row (screenshots cc1–cc5) |
| 8–9 | `awdl-airdrop(.2).auto` | the full sequence + 45 s wait; only `airdrop2` adds `ps` and a scrape of `AirDrop\|airdrop\|sharingd\|wifip2pd\|mDNSResponder` from `oslog-boot.txt` |
| 10–16 | `awdl-airdrop3..9.auto` | the full sequence plus staged screenshots and per-script log scrapes: 3–5 also tap the Bluetooth toggle (`bt_trace 520` in 4, `160` in 5); greps cover `sharingd`, `CoreBluetooth\|CBXpc`, `_airdrop\|AWDLBrowse\|SFAirDrop`, `rapportd\|RPPairing\|AirDropNW` (8 has none) |
| — | `awdl-diag.auto` | no interaction: wait-log, 25 s wait, `log diag` |
| — | `mdns_watch.py` | listens on awdl0 UDP 5353 and prints the Bonjour exchange — the direct observation of `_airdrop._tcp` on the air |

The ladder's shape is: **radio dwell → UI discoverability → daemon activity → service records on
the air.** Its tap coordinates are UI-build-dependent and must be re-checked against the current
build's screenshots **[needs the phone]**.

---

## 4. What is settled and what is not

### Settled statically [from the sources]

- The full path exists in the tree, layer by layer, with the contract points (req 120/415, events
  46/48, bit 32, role `AirLink`, the entitlement) written into the code and the header comments.
- The protocol core is pinned and checksummed; the one protocol patch is one line (RSSI floor).
- The K90 sibling proves the *design* end to end with the same daemons and the same record
  encoder; the deltas to mars are the driver patches (ath11k vs ath12k) and the fork's line items
  in §2.7.

### Not settled — the ladder [needs the phone]

1. **Timing.** The stated blocker ("AWDL 时序问题"): how long the WCN6855 takes from
   `remain_on_channel` to actually being on-channel (the K90's known ~1 s scan→channel wait has
   no mars number), and whether 56 ms minus that is enough to send a PSF and hear an answer.
2. **Firmware services.** Whether the WCN6855's firmware advertises
   `WMI_TLV_SERVICE_OFFCHAN_TX_WMI` / `WMI_TLV_SERVICE_OFFCHAN_DATA_TID_SUPPORT` — decides if
   unicast AWDL data works or returns `-EOPNOTSUPP` (the K90's ath12k had it; the QCA service
   bitmap is read at init and can be logged).
3. **`awdl0` and the event pipe.** Whether `wifip2pd` finds `HakiosAWDL`, opens the user client and
   reads event 46/48 without a parse failure (`ifconfig awdl0`, oslog greps in §3's scripts).
4. **`sharingd`.** Not in the default `JOBS`; whether launchd's on-demand start brings it up on
   this rootfs, and whether it needs the K90's SpringBoard guard hook.
5. **The service exchange itself.** Whether `mdns_watch.py` ever sees `_airdrop._tcp` from a Mac —
   no mars evidence exists in the repository.
6. **The RSSI floor and the channel sequence** as tuned for K90's monitor RSSI — re-confirm on
   mars's radio.

### Open risks

- **Two forks of `lx_awdl.c`** (mars/ath11k here, K90/ath12k in subrepos) will drift; a fix in one
  is not a fix in the other, and the service-encoder header is duplicated with different guards.
  Any future fix should be landed deliberately in both, or the duplication collapsed.
- **IPv6 only.** Anything Darwin tries to send over awdl0 that is not IPv6 is dropped at dequeue
  (net.c 721–752) — correct for AWDL, but a reminder that the interface is narrower than a real
  one.
- **Security surface.** The user client is entitlement-gated but the Apple80211 awdl ioctls are
  reachable by anything that can open the interface — the same "who may talk to it" question the
  bluetooth.md "Not yet" section raises for the controller.
- **The pause is a decision, not a defect.** Per RESULTS.md the AWDL timing work is out of scope
  until it is picked up again; this document is the map for when it is.

---

## 5. What to check on the phone [needs the phone — nothing to run before approval]

One rung per boot, from the scripts of §3:

1. **Dwell without daemons**: `wifi=1` + write `kern.hakios.wifi_awdl_listen = 2437`. `sta.c`
   prints `wifi: AWDL listen 2437 MHz failed: …` only on error and the current `lx_awdl.c` prints
   no per-dwell summary — the `setup_ms`/`off_channel`/`beacons` counters land in the window
   struct, the K90 fork's per-dwell `lx_tell` lines are absent here, and RESULTS.md 938–940
   records the temporary AWDL debug logging removed from `lx_awdl.c`. So a successful request
   shows only by that line's absence; add or restore a dwell summary print to read the setup time
   and close the timing question's first half.
2. **awdl0 present**: `ifconfig awdl0` up with its address, capability bit 32, `HakiosAWDL`
   published (IORegistry), and wifip2pd's first contact in oslog.
3. **The event pipe**: grep for `awdl0 user client`, `AWDL sync role`, `AWDL action event` while a
   Mac is nearby with AirDrop open — events 46/48 flowing.
4. **Service records out**: our `_airdrop` in an MIF (bt/wifi trace or a monitor capture) and
   `mdns_watch.py` seeing the peer's `_airdrop._tcp` answer.
5. **The UI ladder**: awdl-airdrop*.auto through the Control Center sequence, screenshots re-taken
   against the current build, greps per §3.
6. **A transfer** — only after 1–5: a file both ways, the way the K90's RCA doc records it.

---

## 6. Source index

* Dwell loop and glue: `kernel/lx/src/lx_awdl.c`, `kernel/lx/src/lx_80211.c` (RX hooks 996/1003/
  1010, `boundary_awdl_listen` 2389–2393), `kernel/lx/src/lx_80211.h` (radio `awdl` fields),
  `kernel/lx/build.sh` (pinned UniXNU rev, 91–115), `kernel/lx/awdl-patches/0001-…rssi-floor.patch`.
* Driver patches: `kernel/lx/ath11k-patches/awdl-p2p.patch` (generated by
  `mars-data/hakios-port/tools/mk_awdl_patch.py`), `zz-awdl-monitor.patch` (recorded from the
  working-tree monitor edits; `mac.c` helper block from `patch_mac_filter.py`).
* Board side: `drivers/board/net.c` (awdl0, req 120/415, dequeue/input), `drivers/board/sta.c`
  (dwell scheduling, sysctl 128–157), `drivers/board/apple80211.c` (awdl ioctl branch 1165–1223,
  capability bit 32 at 429–437), `drivers/board/awdl_services.h`, `drivers/board/wifi.c`
  (`wifi_awdl` default, 346–371), `include/board/lx.h` (the nine `lx_os_awdl_*` entry points).
* IOKit: `drivers/iokit/BoardWLAN.cpp` (`IO80211P2PInterface` "AirLink", `HakiosAwdlClient`,
  events 46/48, header comment 1–42).
* Jobs: `darwin/userland/root26-darwin.sh` (wifip2pd in JOBS, no sharingd).
* Tests and ladders: `mars-data/hakios-port/tools/awdl*.auto`, `mdns_watch.py`; host tests only in
  `subrepos/mars26/kernel/tools/tests/test-annibale-awdl-{services.c,queue.py}`.
* Sibling proven run: `E:\hackios\hackios-redmi-k90-annibale\docs\analysis\2026-12-01-rca-p17-airdrop-awdl.md`;
  this tree's status: `README.md` 47, `mars-data/hakios-port/RESULTS.md` 908–909, 938–955;
  subrepo provenance: `subrepos/README.md`.
