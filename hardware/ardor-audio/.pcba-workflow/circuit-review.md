# Ardor audio circuit review

- Revision `A0`
- Status `USER_REVIEW`
- Evidence includes the [architecture](architecture.md), the existing [guitar buffer schematic](../../../buffer/buffer.kicad_sch), the [Pi control overlay](../../../buildroot/external/board/ardor-pedal/ardor-controls.dts), and the [TI codec datasheet](https://www.ti.com/lit/ds/symlink/tac5212.pdf).

## Proposed implementation

| Block | Candidate and review |
| --- | --- |
| Input protection and buffer | Use a protected, AC-coupled high-impedance input. OPA2320 is a starting point for the buffer and differential drive on a filtered 5 V branch. Its rail-to-rail input and low input bias suit this supply and source impedance. Verify noise across the full audio band and swing at the actual load. [TI op-amp data](https://www.ti.com/product/OPA2320) |
| Codec | TAC5212, 24-pin VQFN with four grounded corner lands and a grounded exposed pad. The input driver is differential and AC-coupled. R8 selects I²C address 0x51. Check sleep and clock behavior against the driver. [Reference schematic](https://www.ti.com/lit/ug/slau902a/slau902a.pdf#page=38) |
| Line receivers and mute | U3 uses 20 kΩ and 10 kΩ 0.1% resistor pairs for a 0.5× differential receiver on each channel. U6 selects midrail VBIAS while GPIO10 is low. C20/C21 block DC and R26/R27 set the unloaded output reference. Measure rapid restart and the loaded mute transient. |
| Power | R1/C1 filter the Pi 5 V feed. U4 regulates codec analog power to 3.3 V. U5 buffers midrail. Codec IOVDD follows the Pi 3.3 V rail. Check dropout, partial power, rail rise, inrush and mute ordering on the assembled stack. |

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

The [A0 schematic](../Ardor_Audio.kicad_sch) defines the circuit. BOM qualification,
physical fit and prototype measurements are pending.
