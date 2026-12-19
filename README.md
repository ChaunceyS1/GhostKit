# GhostKit 👻
> Physical penetration testing toolkit for the Flipper Zero — one FAP, five modules, one findings report.

![Version](https://img.shields.io/badge/version-1.0.0-red)
![Platform](https://img.shields.io/badge/platform-Flipper%20Zero-orange)
![Firmware](https://img.shields.io/badge/firmware-official%20%2F%20Momentum-blue)
![Language](https://img.shields.io/badge/language-C-lightgrey)
![Build](https://img.shields.io/badge/build-passing%20(ufbt%20API%2088.2)-brightgreen)
![Status](https://img.shields.io/badge/status-operational-brightgreen)

---

## ⚠️ Legal disclaimer
GhostKit is for **authorized penetration testing and security research only.**
Use it exclusively on systems and environments you own or have explicit written
permission to test. Unauthorized use is illegal under the CFAA and applicable
state laws. The author assumes no liability for misuse.

---

## What is GhostKit?

GhostKit is a Flipper Zero application written from scratch in C. It isn't a
firmware fork or a folder of someone else's scripts — it's a single FAP that
unifies five physical-assessment modules behind one shared findings pipeline.

The point isn't just to *run* an attack. Every module turns what it observes
into a documented finding: a severity derived from the actual weakness, a MITRE
ATT&CK technique, an indicative CVSS base score, and a timestamp — all appended
to a structured CSV report on the SD card. That's the artifact a real engagement
produces, generated on the device.

### Why this is different from a typical Flipper project

Most Flipper repos fall into three buckets: a rebuilt firmware fork, a single
gadget app, or a pile of `.txt` payloads. GhostKit is built to show something
those don't:

- **Firmware engineering, not tool-running.** Hand-written C against the Flipper
  HAL — view/model lifecycle, a NFC worker thread and a BadUSB injection thread
  that hand results back to the GUI thread through the view dispatcher's custom
  events (no cross-thread UI access).
- **Analyst judgement, not a flat "detected."** GhostAccess rates a card by how
  weak its protocol actually is — MIFARE Classic (broken Crypto1 cipher) scores
  HIGH, DESFire (AES) does not. The severity reflects the real risk.
- **A deliverable, not a log.** Findings export as a timestamped, MITRE-mapped,
  CVSS-banded CSV — the shape of an assessment report, not a line dump.
- **Honesty about hardware limits.** The stock Flipper BLE stack can advertise
  but has no central-scan API, so GhostBLE doesn't fake a scanner — it runs a
  rogue-beacon detection test instead (see below).

---

## Modules

| Module | What it does | Status | MITRE |
|---|---|---|---|
| **GhostAccess** | Passive RFID/NFC recon — detects the contactless protocol(s) a card speaks and rates severity by real protocol weakness | ✅ Working | T1078 |
| **GhostSignal** | SubGHz RF recon — receive-only sweep across ISM bands (300–915 MHz), finds the strongest active carrier by RSSI | ✅ Working | T1040 |
| **GhostDrop** | BadUSB launcher — lists DuckyScript payloads from the SD card and injects over USB HID on a worker thread | ✅ Working | T1200 |
| **GhostBLE** | Rogue BLE beacon / detection test — broadcasts a spoofed-MAC advertisement to test the target's BLE monitoring coverage | ✅ Working | T1200 |
| **GhostLog** | On-device findings logger — timestamped, CVSS-banded, MITRE-mapped CSV export | ✅ Working | — |

---

## Findings report

Every module appends to:

```
/ext/ghostkit/findings.csv
```

Format (header written automatically on first run):

```csv
timestamp,module,severity,cvss_base,mitre,finding
2026-12-19T14:02:11,GhostAccess,HIGH,7.5,T1078,"RFID/NFC Card Detected: MIFARE Classic - Crypto1 cipher is broken, card is clonable"
2026-12-19T14:05:44,GhostSignal,MEDIUM,5.3,T1040,"SubGHz carrier present at 433.92 MHz (-71 dBm) - RF exposure / sniffable control signal"
2026-12-19T14:09:02,GhostDrop,HIGH,7.5,T1200,"BadUSB payload injected: demo_notepad.txt (84 keystrokes) - HID keystroke injection"
2026-12-19T14:12:30,GhostBLE,MEDIUM,5.3,T1200,"Rogue BLE beacon broadcast - spoofed MAC C2:9A:... - tests BLE monitoring coverage"
```

Severity is assigned from the observed weakness; `cvss_base` is an indicative
CVSS v3.1 band for that severity (HIGH 7.5 / MEDIUM 5.3 / LOW 3.1).

---

## Build & run

GhostKit builds with **ufbt** (the standalone Flipper app build tool). This is
the verified path — the FAP builds clean against the official SDK (target 7,
API 88.2).

```bash
python3 -m pip install ufbt

git clone https://github.com/ChaunceyS1/GhostKit
cd GhostKit

ufbt            # builds dist/ghostkit.fap
ufbt launch     # build + install to a connected Flipper over USB
```

Copy payloads for GhostDrop to the SD card at `/ext/ghostkit/payloads/`
(a sample is in [`payloads/`](payloads/)).

<details>
<summary>Alternative: build inside a firmware tree (official or Momentum)</summary>

```bash
git clone --recursive https://github.com/Next-Flip/Momentum-Firmware
cd Momentum-Firmware
git clone https://github.com/ChaunceyS1/GhostKit applications/external/ghostkit
./fbt fap_ghostkit
./fbt launch APPSRC=applications/external/ghostkit
```
</details>

### Manual install
1. Build (above) or download `ghostkit.fap` from Releases.
2. Copy to the Flipper SD card: `/apps/Tools/ghostkit.fap`.
3. On the Flipper: **Apps → Tools → GhostKit**.

---

## Demo

> _Demo GIF coming — menu walkthrough, an NFC card scan logging a HIGH finding,_
> _and the resulting `findings.csv` opened on a host._

Main menu:

```
GhostKit
├── GhostAccess   → RFID/NFC protocol recon
├── GhostSignal   → SubGHz RF sweep
├── GhostDrop     → BadUSB payload launcher
├── GhostLog      → findings report
├── GhostBLE      → rogue BLE beacon test
└── About
```

---

## How it's built

```
Language:   C (Flipper HAL, no external deps)
Build:      ufbt / fbt   →   target 7, API 88.2
Target:     Flipper Zero (STM32WB55)
Radios:     CC1101 (SubGHz), ST25R3916 (NFC), STM32WB BLE
```

```
GhostKit/
├── application.fam        app manifest
├── ghostkit.c             app lifecycle, menu, view dispatcher, custom events
├── ghostkit.h             shared types + declarations
├── modules/
│   ├── ghost_access.c     NFC/RFID recon + per-protocol severity
│   ├── ghost_signal.c     SubGHz RSSI sweep
│   ├── ghost_drop.c       BadUSB launcher + DuckyScript interpreter
│   ├── ghost_ble.c        rogue BLE beacon test
│   └── ghost_log.c        findings report writer
└── payloads/              sample DuckyScript payloads for GhostDrop
```

### Engineering notes
- **Thread safety.** NFC detection (GhostAccess) and USB HID injection
  (GhostDrop) run on worker threads. Neither touches views directly; both post a
  `ViewDispatcher` custom event so all UI and teardown happen on the GUI thread.
- **No leaks on exit.** Radios, scanners and the injection thread are torn down
  in both the module's back-navigation and the app's `free`, so bailing mid-scan
  or mid-injection leaves nothing running.
- **DuckyScript interpreter.** GhostDrop parses `STRING`/`STRINGLN`,
  `DELAY`/`DEFAULTDELAY`, modifiers and combos (`GUI r`, `CTRL ALT DELETE`),
  arrows and F-keys, built on the SDK's ASCII→HID map.

---

## MITRE ATT&CK coverage (implemented)

| Technique | Name | Module |
|---|---|---|
| T1078 | Valid Accounts | GhostAccess |
| T1040 | Network Sniffing (RF) | GhostSignal |
| T1200 | Hardware Additions | GhostDrop, GhostBLE |

---

## Roadmap

- [x] App skeleton, main menu, findings report (GhostLog)
- [x] GhostAccess — NFC/RFID protocol detection with per-protocol severity
- [x] GhostSignal — SubGHz RSSI sweep across ISM bands
- [x] GhostDrop — BadUSB launcher with DuckyScript interpreter
- [x] GhostBLE — rogue-beacon detection test
- [x] Timestamped, CVSS-banded, MITRE-mapped CSV export
- [ ] GhostAccess — key recovery / clone / emulate
- [ ] GhostSignal — signal capture + replay, protocol decode
- [ ] Demo GIF + screenshots
- [ ] Custom app icon
- [ ] Tagged v1.0 release with prebuilt `.fap`

---

## About

Built by **Chauncey** — Cybersecurity student at Nova Southeastern University,
working toward penetration testing and red teaming.

- LinkedIn: https://www.linkedin.com/in/chaunceysaintgermain
- GitHub: [github.com/ChaunceyS1](https://github.com/ChaunceyS1)

---

*GhostKit is an independent project, not affiliated with Flipper Devices Inc. or
the Momentum firmware team.*
