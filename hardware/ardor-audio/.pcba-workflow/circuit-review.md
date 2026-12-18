# Ardor audio circuit review

- Revision `A0`
- Status `USER_REVIEW`
- Evidence includes the [architecture](architecture.md), the existing [guitar buffer schematic](../../../buffer/buffer.kicad_sch), the [Pi control overlay](../../../buildroot/external/board/ardor-pedal/ardor-controls.dts), and the [TI codec datasheet](https://www.ti.com/lit/ds/symlink/tac5212.pdf).

## Proposed implementation

| Block | Candidate and review |
| --- | --- |
| Input protection and buffer | Protected, AC-coupled high-impedance input (`D1` `PESD5V0S1BA`, `R9` 1 kΩ, `C14` 10 nF C0G, `R10` 1 MΩ; 15.9 Hz HPF). `U2` (`TLV9062IDR`, pin-compatible with `OPA2320AIDR`) on filtered 5 V buffers the pickup at +1× (`U2A`), feeds a +0.5× divider (`R13`/`R29` 1 kΩ 1%, 500 Ω source impedance), and inverts −0.51× (`U2B`, `R11` 10 kΩ 1%, `R12` 5.1 kΩ 1%, `R14` 510 Ω 1%) for nominal +0.09 dB unity differential gain into `C16`/`C17` (`10 µF / 50 V X5R`). Verify noise across the full audio band and hot-pickup headroom. [TI op-amp data](https://www.ti.com/product/TLV9062) |
| Codec | TAC5212 (`TAC5212IRGER`), 24-pin VQFN with four grounded corner lands and a grounded exposed pad. `DREG` is decoupled with 1 µF (`C8`), `VREF` with 1 µF (`C12`), and `R8` (4.7 kΩ) selects I²C address `0x51`. Source-side 33 Ω damping resistors sit near `J1` (`R4`, `R5`, `R7`) and `U1` DOUT (`R6`). Check sleep and clock behavior against the driver. [Reference schematic](https://www.ti.com/lit/ug/slau902a/slau902a.pdf#page=38) |
| Line receivers and mute | `U3` (`TLV9062IDR`, pin-compatible with `OPA2320AIDR`) uses 20 kΩ and 10 kΩ 1% resistor pairs (upgradeable to 0.1% thin-film with zero layout changes) with matched `100 pF C0G` capacitors (`C22`–`C25`) for a 0.5× differential receiver with a 159 kHz out-of-band reconstruction LPF (−0.07 dB at 20 kHz). `C20`/`C21` (`10 µF / 50 V X5R`) block DC with `R26`/`R27` (100 kΩ) bleeding the cap outputs to GND before the post-cap DPDT signal relay `K1` (`G6K-2F-Y-DC5`). `Q1` (`AO3400A`), `D2` (`1N4148W`), `R23` (47 kΩ), and `R28` (1 kΩ) energize `K1` from `PI_5V` (bypassed by `C19`) when `GPIO10` is high; unpowered or low `GPIO10` physically shorts `LINE_L`/`LINE_R` to GND. |
| Power | `R1` (10 Ω 0805) and `C1` (22 µF / 25 V) filter the Pi 5 V feed (`ANALOG_5V ≈ 4.64 V` typical at 36 mA). `U4` (`LP5907MFX-3.3/NOPB`) regulates codec analog power to 3.3 V with `5.8 µF` total output capacitance (`C3` 1 µF, `C10` 100 nF, `C11` 4.7 µF), within LP5907's 10 µF max limit. `U5` (`TLV9061IDBVR`, pin-compatible with `OPA320AIDBVR`) buffers midrail `VBIAS`. Codec `IOVDD` follows `PI_3V3`. `TP1`–`TP9` expose rails, bias, buffer, mute, I²C, and `BCLK` for bring-up. Check dropout, partial power, rail rise, inrush and mute ordering on the assembled stack. |

## Open design checks

| Severity | Finding | Evidence needed |
| --- | --- | --- |
| Major | A low-noise codec can be limited by pickup impedance, buffer, bias network or protection capacitance. The existing buffer schematic is a reference for the jack interface. | Calculate noise with realistic pickup impedance and with the input shorted, check bias and high-pass corners, simulate stability with the ADC input and input cable, and verify 20 Hz–20 kHz noise and hot-input headroom on a prototype. |
| Major | The proposed 64× BCLK clock mode and Pi driver have no duplex test on Ardor. | Capture I²S timing on the Pi 4 and confirm that a single card captures and plays simultaneously. Record 64-frame latency and xruns before locking the codec. |
| Major | The input TVS and biased output switch are implemented. Their behavior during hot-plug and abnormal power events needs measurement. | Test output on power interruptions, cable insertion, and service crashes. Verify input and output when driven with the Pi unpowered. |
| Major | The board's noise improvement and headphone or low-impedance load behavior are unmeasured. The current concept exposes line outputs. | Use the actual line and companion loads, verify loaded voltage and noise, and measure possible interference from the display and power converter. |
| Information | QFN assembly and enclosure clearances await the exact outline and assembly process. | Confirm assembly capability for the exposed pad and dry-fit the header, DSI flex, jacks and fasteners before routing. |

[TARGET] Keep the codec reference and analog decoupling tight to the IC. Route
the differential signals symmetrically and the I²S traces over continuous
ground, with enough separation to keep clock returns out of the guitar input.
[TBD-MEASURE] Check ringing and crosstalk at the assembled header and reserve
space for series damping near the selected clock driver.

The [A0 schematic](../Ardor_Audio.kicad_sch) defines the circuit, and [jlcpcb-cost.md](jlcpcb-cost.md) documents the JLCPCB Economic PCBA BOM optimization. BOM qualification,
physical fit and prototype measurements are pending.
