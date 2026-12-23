# AYUL Kiosk — Offline BIA Scan Controller

An offline embedded scan controller written in C (`controller.c`) with a Python replay harness (`replay.py`) for AYUL's bioelectrical impedance analysis (BIA) kiosk assignment.

The firmware manages one scan session at a time using a non-blocking state machine in bounded static RAM, ensures all 27 distinct `(path, frequency)` readings are collected for the active session, saves complete results locally before transmitting, and recovers cleanly across power cuts and lost acknowledgements.

---

## Project Structure

```text
.
├── controller.c          # C11 firmware state machine (static RAM, no malloc)
├── replay.py             # Python testbench: CSV replay, virtual clock, simulated app
├── events.csv            # Synthetic event log (clean, handover, missing, restart)
├── clean_C01_result.json # Generated complete session output for inspection
├── replay_output.log     # Saved terminal log from a full replay run
└── hardware_diagram.pdf  # 1-page hardware block diagram (power, isolation, data paths)
```

---

## Quick Start (One-Command Replay)

**Requirements:** `gcc` and `python3` (Linux / WSL / macOS).

Compile the C controller and run all replay cases (plus the explicit `cancel_test`) in one command:

```bash
gcc -std=c11 -Wall -Wextra controller.c -o controller && python3 replay.py
```

To also save the full log to a file:

```bash
gcc -std=c11 -Wall -Wextra controller.c -o controller && python3 replay.py > replay_output.log
```

*(Note: On native Windows PowerShell/CMD without WSL, change `CONTROLLER_BIN` in `replay.py` to `"controller.exe"`.)*

---

## How It Works

The C firmware (`controller.c`) acts as the microcontroller (DUT) communicating over text-framed `stdin`/`stdout` (emulated UART), while `replay.py` acts as the external kiosk host, sensors, power supply, and idempotent app.

### State Machine
1. **`idle`** — Ready for a new `START` event. On `BOOT`, checks `saved_session.bin` for any un-ACKed session and jumps to `awaiting_ack` if found.
2. **`waiting_sensor`** — Waits until all preconditions pass: `stable == 1`, `height_mm > 0`, `weight_g > 0`, and `contacts == 8`.
3. **`acquiring`** — Starts the 60-second acquisition timer (`60000 ms`) and collects the 27 required `(path, frequency)` readings into fixed slots.
   - Rejects and logs packets with wrong `session_id`, bad `quality`, unknown pairs, or duplicates.
   - Aborts immediately to `idle` on mid-scan contact loss (`contacts < 8`), `STEP_OFF`, `CANCEL`, or 60 s timeout (logging any missing pairs and releasing no result).
4. **`awaiting_ack`** — Once all 27 distinct readings arrive, saves the full session to `saved_session.bin` *before* sending JSON to the app. Retries with the same `session_id` on `LINK_UP` after a reboot, and clears storage once `ACK` arrives.

---

## Replay Test Summary

| Case | Scenario | Delivery Attempts | Unique App Results | Key Verified Behaviour |
| :--- | :--- | :---: | :---: | :--- |
| `clean` | Normal out-of-order scan (`C01`) | 1 | 1 (`C01`) | Accepts all 27 pairs in any order; preserves signed `x_ohm`, `origin`, and metadata; saved to `clean_C01_result.json`. |
| `handover` | Two people (`A02` $\to$ `B02`) | 1 | 1 (`B02`) | Cancels `A02` on contact loss (`1800 ms`); rejects late `A02` packet (`6750 ms`) during `B02`. |
| `missing` | Duplicate + missing pair (`M03`) | 0 | 0 | Rejects duplicate `(TR, 5000Hz)`; times out at `60600 ms`, reports missing `(TR, 20000Hz)`, sends nothing. |
| `restart` | Power cut before ACK (`P04`) | 2 | 1 (`P04`) | Process killed on `POWER_CUT`; reloads `P04` from `saved_session.bin` on `BOOT`, retries on `LINK_UP`, app deduplicates to 1. |
| `cancel_test` | Explicit host cancel (`X01`) | 0 | 0 | Aborts active scan on `CANCEL`; handles repeated `CANCEL` cleanly while already `idle`. |

---

## Hardware & Firmware Decisions

* **Target Microcontroller:** **STM32G474** (ARM Cortex-M4F, 128 KB SRAM, internal Flash, hardware CRC, IWDG). Provides deterministic bare-metal execution, native SPI/I²C/UART peripherals, and plenty of headroom.
* **RAM Estimate (Bounded, Zero Heap):**
  * `static Controller ctrl`: **1,448 bytes** (verified via `sizeof(ctrl)` at boot; zero `malloc`/`free`).
  * UART/SPI ring buffers + main/ISR stack: ~5 KB.
  * Total estimated SRAM usage: **~6.5 KB** out of 128 KB (~5%).
* **Local Interface & Stalled-Board Detection:**
  * **BIA Board $\leftrightarrow$ MCU:** SPI (across a digital isolator) plus a `DRDY` interrupt pin and a hardware `NRST` reset line.
  * **Stalled-Board Detection:** Two-tier timeout — (1) an inter-sample silence timer (~2 s during `acquiring`, since nominal readings arrive every ~140 ms) that polls the BIA status register and toggles `NRST` if unresponsive, backed by (2) the hard 60 s acquisition timeout.
* **Galvanic Isolation:** Because 8 electrodes contact a human subject while the kiosk runs on AC mains, an **IEC 60601-1 (2×MOPP)** isolation barrier separates the BIA front-end from the MCU/kiosk rails using an isolated medical DC-DC converter and a digital isolator.
* **Watchdog Strategy:** Use the STM32 **Independent Watchdog (IWDG)** (~1.5 s timeout) refreshed *only* at the end of the non-blocking main loop (never inside an ISR). If firmware locks up, IWDG resets the MCU and `event_boot()` restores any un-ACKed scan from non-volatile storage.
* **First Bench Test (Known Load):** Before any human contact, connect a passive **2R1C tissue phantom** (0.1% metal-film $R_e = 500\,\Omega$ in parallel with $R_i = 1000\,\Omega$ in series with a $10\text{ nF}$ C0G/NP0 capacitor) via 4-wire Kelvin clips, sweep all 5 frequencies (`5–200 kHz`), and verify measured $R$, $X$, $|Z|$, and $\phi$ match theoretical values within $\pm 1\%$.

---

## Electrical Bench Check

Using one valid sample from `clean` (`C01`, `RA @ 50 kHz`) under the sign convention $Z = R + jX$ (capacitive tissue gives negative reactance $X = -X_c$):

* **Raw values:** $R = 282.864\,\Omega$, $X = -20.932\,\Omega$
* **Capacitive Reactance ($X_c$):** $X_c = -X = 20.932\,\Omega$
* **Impedance Magnitude ($|Z|$):** $|Z| = \sqrt{R^2 + X^2} = 283.6374\,\Omega$
* **Phase Angle ($\phi$):** $\phi = \operatorname{atan2}(X, R) = -4.2322^\circ$ (clinical BIA magnitude $|\phi| = 4.2322^\circ$)
* **Conductance ($G$):** $G = \operatorname{Re}(1/Z) = \frac{R}{R^2 + X^2} = 0.00351601\text{ S} = 3.5160\text{ mS}$

---

## Assumptions & Simplified Scope

* All data is synthetic (`synthetic = 1`) and replayed offline using virtual millisecond timestamps (`t_ms`); no personal data or live hardware is used.
* Persistent storage is simulated with a single binary file (`saved_session.bin`). On production hardware, this would be upgraded to **double-buffered (A/B) Flash sectors with a CRC-32 checksum** to protect against power loss mid-write.
* On `POWER_CUT`, `replay.py` kills the `controller` process (`proc.kill()`) and spawns a fresh instance on `BOOT` to guarantee zero volatile RAM survives.