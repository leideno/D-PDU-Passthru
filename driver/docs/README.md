# Reference documents

This directory is for **local, untracked** copies of the standards used while developing the shim.
`*.pdf` here is ignored by git (`driver/docs/*.pdf`) so they are never committed or published.
Obtain copies from [ISO](https://www.iso.org/) or [SAE](https://www.sae.org/).

Currently present:

* ISO 22900-2:2009 — modular vehicle communication interface (MVCI) / D-PDU API
* SAE J2534-2:2020 — Pass-Thru (device interface; pin-select/_PS protocols)
* ISO 15765-2:2016 — ISO-TP transport; ISO 15765-4:2016 — emissions-related diagnostics on CAN
* ISO 14230-1:1999, ISO 14230-2:2016, ISO 14230-4:2000 — KWP2000 physical/session/emission requirements
* ISO 9141-2:1994 — CARB KWP (five-baud init reference for our ISO9141 path).
  The base copy is scanned page images with no text layer;
  `ISO 9141-2-1994_OCR.pdf` is the same scan with an OCR text layer added —
  searchable, but OCR is imperfect (garbled headers/small print), so confirm
  critical values (key bytes, timings) against the page images.
* ISO 11898-2:2016 — CAN high-speed physical layer; ISO 11898-3:2006 — fault-tolerant CAN (MS-CAN)
* ISO 14229-1:2013 — UDS (host-side in our architecture; reference for VirtualVehicle services)
* SAE J1850 (1994-02-15) — Class B network interface: VPW 10.4 kbit/s / PWM 41.6 kbit/s,
  frame format (SOF/EOD/IFR/EOF/IFS), CRC-8 (poly x8+x4+x3+x2+1, init all-ones,
  ones-complement byte; test vectors in Table 1) — reference for our J1850 pass-through
* SAE J2411 (2000-02) — single-wire CAN (SWCAN) physical layer: 33.333 kbit/s normal mode,
  high-voltage wakeup frames (≥3 dominant bit times, §5.3.5.3), 83.333 kbit/s high-speed
  download mode with tool resistor — reference for our SW_CAN_PS / SW_CAN_HV_TX handling

Text-searchable (ISO 9141-2 via the OCR copy, with the caveat above).
Extraction used for searching during development lands in
`%TEMP%\opencode\refs\` when present.
