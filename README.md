# D-PDU Passthru

A 32-bit **ISO 22900-2 (D-PDU API)** to **SAE J2534** shim. It lets D-PDU diagnostic applications talk to J2534-compatible pass-thru interfaces by implementing the D-PDU API in a standalone `DPDUPassthru.dll`.

The primary validated host is **GM Tech2Win**, but the implementation follows ISO 22900-2 and SAE J2534-1/-2 rather than hard-coding Tech2Win behaviour.

**Current version: 1.2.5.2**

## Status

| Area | State |
|---|---|
| D-PDU API (29 exports) | Implemented: construct/destruct, modules, resources, CLLs, ComParams (active/working buffers), CoPs, event queue/callbacks, IOCTLs |
| K-Line / ISO14230 / ISO9141 / KW82 | Working with Tech2Win on real vehicles (Fast Init, Five-Baud Init, tester-present workarounds) |
| CAN / ISO15765 / Single-Wire CAN | Implemented with J2534-2 pin selection, CAN mixed-format frames and GMLAN semantics (SW-CAN high-voltage wakeup, extended addressing, baud by pin pair: 33.333k pin 1, 95.238k pins 3/11, 500k pins 6/14); real-hardware validation in progress |
| J1850 VPW / PWM | Implemented (`J1850VPW_PS`/`J1850PWM_PS` pin selection, 10.4k/41.666k); bench validation in progress |
| J2534-2 pin selection (`_PS` + `J1962_PINS`) | Implemented for dual-wire CAN (6/14, 3/11, 12/13, …), SWCAN (pin 1), J1850 (pin 2, pins 2/10) and non-default K-Line pins; falls back to J2534-1 defaults. A central channel manager refcounts shared pin channels and switches the single physical CAN controller between buses on demand for single-transceiver adapters; J2534-2 discovery (`GET_DEVICE_INFO`/`GET_PROTOCOL_INFO`) is logged at connect |
| MDF | `MDF_DPDU.xml` ships with the driver (module `DPDU_PASSTHRU`, standard ISO 22900-2 Annex B protocol names) |
| Trace & config tools | Dedicated trace window with error/warning highlighting, CSV/JSON export, abortable auto-close; GUI settings editor with desktop shortcut |
| Virtual vehicle | `VirtualVehicle.exe` (in the release zip) turns a second J2534 adapter into a Saab NG ECU responder (HS-CAN engine/transmission, SW-CAN body module) for bench testing without a car |
| Unique Response ID Table | Implemented for CAN/ISO15765 (working/active tables, result stamping by response CAN ID, expected-response filtering); K-Line/J1850 return `PDU_ERR_ID_NOT_SUPPORTED` |
| Not implemented | DoIP, SCI, CAN FD, strict P1/P2/P3 timing enforcement, CDF files |

J2534 implementations differ in which protocols, filters and pin mappings they support; the trace log reports any rejected J2534 call along with the driver's error text.

## Supported interfaces

Any 32-bit J2534 interface with K-Line (pin 7) support; J2534-2 `_PS` pin-switching is used when available. Tested with:

* Mongoose Pro GM II / Mongoose Pro JLR (recommended)
* Scanmatik SM2 Pro / SM3 (`J1962_PINS` pin switching supported)
* XHorse Mini-VCI J2534
* Rockway / RKW VNCI Nano
* Godiag GD101 (J2534-1 fallback path)

> **32-bit only:** Tech2Win and J2534 pass-thru drivers are 32-bit, so the shim must be built as a 32-bit DLL even on 64-bit Windows.

## Install

1. Download a release zip or build locally (see below).
2. Run `Install-DPDUPassthru.exe` (UAC elevation is requested on click), or use `make install` from an Elevated Command Prompt (Right click -> Run as Administrator).

The installer (`Install-DPDUPassthru.exe`)
* Installs `DPDUPassthru.dll`, `DPDUConfig.exe` and `MDF_DPDU.xml` to `C:\Program Files (x86)\D-PDU Passthru`.
* Appends/updates the `DPDU_PASSTHRU` entry in `C:\Program Files (x86)\D-PDU API\pdu_api_root.xml` **with a timestamped backup**, preserving other vendors' entries and removing stale `DPDU_J2534` entries.
* Sets `HKLM\SOFTWARE\WOW6432Node\D-PDU API\Root File`.
* Creates a default `%USERPROFILE%\.config\DPDUPassthru.ini` only if none exists (your settings are preserved on upgrades).
* Creates a **D-PDU Passthru Config** desktop shortcut.
  
## Configuration

Settings live in `%USERPROFILE%\.config\DPDUPassthru.ini` and can be edited manually or with the **D-PDU Passthru Config** utility:

| Setting | Default | Meaning |
|---|---|---|
| `DisableTesterpresent` | `0` | `1` = simulate tester-present responses locally instead of sending them to the ECU |
| `FixTesterpresentDestination` | `1` | `1` = redirect tester-present messages to the active ECU address |
| `AutoRestartComm` | `1` | `1` = restart communication automatically when the destination address changes |
| `ShowDebugWindow` | `1` | Show the trace window |
| `DebugTrafficEnabled` | `0` | `1` = also log raw RX/TX hex to `DPDUPassthru.log` |
| `AllowSwCanPinFallback` | `0` | `1` = if J2534-2 pin selection fails for SW-CAN (pin 1), fall back to the hardwired default pins instead of failing the connection (pins 6/14 — only correct with a suitable adapter/cable) |
| `TraceCloseTimeout` | `10` | Seconds the trace window stays open after the D-PDU session ends; `0` = keep open; click the window or press a key to cancel the countdown |

### Trace window
* Errors are prefixed with a red **✗**, warnings with an orange **\***.
* **Export CSV** / **Export JSON** save the structured trace (`timestamp, level, message`) to `%USERPROFILE%`; **Clear** empties the view.
* Full activity log: `%USERPROFILE%\DPDUPassthru.log`.

Vehicle note: Some vehicles will require **OBD-II 7 and 8 Pins** connected to reach all diagnostic modules. Mainly Saab but may include GM/Holden vehicles too.

## Build

MinGW-w64 i686 is the default toolchain and produces a self-contained DLL (C/C++ runtime linked statically; only Windows system DLL dependencies). Download it [here:](https://github.com/brechtsanders/winlibs_mingw/releases/download/16.2.0posix-23.1.3-14.0.0-ucrt-r3/winlibs-i686-posix-dwarf-gcc-16.2.0-mingw-w64ucrt-14.0.0-r3.7z) or,

```bash
# MSYS2 MinGW 32-bit shell
pacman -S mingw-w64-i686-gcc make
make            # build/DPDUPassthru.dll + DPDUConfig.exe + Install-DPDUPassthru.exe + VirtualVehicle.exe
make test       # 20 unit tests
make stage      # copy binaries into installer/ (for packaging)
make release_pkg # D-PDU_Passthru_<branch>.zip with all release files
make install    # launch Install-DPDUPassthru.exe (GUI)
```

`ARCH=64 make` builds a 64-bit DLL for testing only — Tech2Win cannot load it.
`make help` lists all targets and variables.

**LLVM-MinGW alternative:** with [LLVM-MinGW](https://github.com/mstorsjo/llvm-mingw/releases/download/20261215/llvm-mingw-20261215-ucrt-x86_64.zip) installed and its `bin` directory on `PATH`, `make USE_LLVM=1` builds with clang/lld/libc++ instead of GCC (the compiler is also auto-selected from `PATH` when no `g++` is present). Binaries come out roughly 40% smaller (statically linked libc++ vs libstdc++); GCC remains the default and CI toolchain. (`USE_LLVM_MINGW=1` is accepted as a legacy alias.)

## Bench testing with a virtual vehicle

`VirtualVehicle.exe` (included in the release zip, not installed) uses a second J2534 adapter as a software ECU, so the full Tech2Win → DPDUPassthru → adapter path can be exercised without a car:

1. Wire the adapters: HS-CAN pins **6↔6, 14↔14** (+ ground 4/5), or SW-CAN **pin 1↔1** (+ ground). Keep the cable short; add a 120 Ω resistor across 6–14 if communication is flaky.
2. On the "vehicle" adapter: run `VirtualVehicle.exe` — pick the J2534 device (or Browse for a DLL), HS/SW-CAN bus and options in the GUI, press **Start**, and watch the live RX/TX log (Clear / Save log… included). The original headless mode still works with arguments: `VirtualVehicle.exe --list`, then e.g. `VirtualVehicle.exe --dll=1 --bus=hscan` (index or full DLL path, `--id-le`, `--log-all`, `--duration=SEC`).
3. Run Tech2Win through DPDUPassthru on the other adapter as usual. The tool logs every frame and answers `$3E/$10/$20/$22…` as an NG engine (`0x7E0`), transmission (`0x7E2`) or SW-CAN body module (`0x245`, extended addressing).

Note a lone adapter on the bench cannot ACK CAN frames, so write timeouts with nothing connected are expected.

## Credits

This project is based on the initial D-PDU-to-J2534 implementation by **John Jocke** ([github.com/JohnJocke/dpdu-passthru](https://github.com/JohnJocke/dpdu-passthru)) — the original K-Line engine and core D-PDU structure are his. Since then it has been extended with J2534-2 pin selection, central channel management with bus switching, GMLAN SW-CAN/HS-CAN support, SAE J1850 VPW/PWM, Unique Response ID Table support, J2534-2 discovery, the GUI installer, and CI/release tooling.

## Known issues

* Some J2534 drivers (and certain ECU/power wiring setups) may reject non-default pin pairs even with `J1962_PINS`; check `DPDUPassthru.log` for the driver's exact error text.
* Tech2Win can still freeze if several menus are opened in rapid succession in one session; restarting Tech2Win resolves it.
