# Ardor Audio A0

Ardor Audio is a 65 × 30 mm, two-layer GPIO add-on for the Raspberry Pi 4.
It combines a high-impedance mono guitar input with a TAC5212 stereo codec
and a default-muted stereo line output. The top side carries the analog
components and harness connectors. Fit the 2 × 20 female socket from the
underside. Use a tall stacking socket if another Ardor board needs access to
the header above it. The two 2.7 mm holes use the Pi's 58 mm spacing on the
GPIO edge. Check the socket height, display flex and enclosure with the
physical Pi before committing to an enclosure or a production run.

Open [Ardor_Audio.kicad_pro](Ardor_Audio.kicad_pro) in KiCad 10. The native
[schematic](Ardor_Audio.kicad_sch) and [board](Ardor_Audio.kicad_pcb) are the
editable design sources. Keep the local symbol and footprint libraries beside
the project.

[Schematic PDF](review/Ardor_Audio.pdf) · [Board render](review/iso.png) ·
[Layout review](.pcba-workflow/layout-review.json)

KiCad reports zero schematic ERC violations, PCB DRC violations, unconnected
items and schematic-to-PCB mismatches. The board remains a prototype pending
Pi enclosure fit, codec driver bring-up, and analog measurements.

## Connections

| Connector | Wiring |
| --- | --- |
| J2 guitar | 1 tip, 2 sleeve/ground. Use a short shielded lead from the panel jack. |
| J3 stereo line | 1 left, 2 ground, 3 right. Nominally 1 V RMS at full scale into a line input. Use a load of at least 10 kΩ per channel. |
| J1 Pi | Physical pins 1/17 supply 3.3 V logic, 2/4 supply 5 V, 3/5 carry I²C. Pin 12 is BCLK, 35 is LRCLK, 38 is capture into the Pi, and 40 is playback from the Pi. Pin 19 is the existing GPIO10 output-enable signal. |

Match J1 pin 1 to the Pi's square pad on the inner row. The design uses the
Pi's I²C pull-ups. The 4.7 kΩ ADDR strap selects codec address `0x51`. Firmware
must register the codec and sound card explicitly. The board leaves the HAT ID
pins free and uses the existing controls. The J3 harness maps by signal when
replacing Codec Zero AUX OUT.

## First power and audio checks

1. Check both Pi rails and the regulated codec rail for shorts before mating
   the connector. Inspect the QFN corner grounds and exposed pad. The exposed
   pad has a 0.30 mm grounding via in the center of the four paste apertures.
   Agree the via closure and stencil process with the assembler to control
   solder wicking. Check analog 5 V, codec 3.3 V and midrail VBIAS at power-up.
2. With GPIO10 low and the amp disconnected, configure the codec at `0x51`.
   Verify stable rails before I²C access, wake the codec, and run primary I²S
   with the Pi providing 48 kHz LRCLK and nominal 3.072 MHz BCLK. Use ADC1 in
   AC-coupled differential mode and disable ADC2. Use differential DAC line
   mode for both outputs. The TAC5212 ASoC driver, overlay and mixer profile
   are still required for Ardor.
3. Keep the outputs muted until the streams and analog bias settle. GPIO10
   low makes U6 select VBIAS. High selects audio from the two line receivers.
   Monitor the analog outputs for transients on unmute, shutdown and rapid
   power cycling. Start with a recorder or dummy line load.
4. Compare the board with buffered Codec Zero using the same input sensitivity,
   output level and high-gain preset. Measure raw capture noise, clipping and
   round-trip latency at 48 kHz and 64 frames. Repeat with the display active
   and the board mounted in the enclosure. The design goal is 10 dB lower raw
   noise in the matched test. [Noise validation procedure](../../docs/codec-zero-noise.md#pi-4-bench-comparison)

Primary references include the [TAC5212 datasheet and RGE0024R land pattern](https://www.ti.com/lit/ds/symlink/tac5212.pdf),
the [TAC5212 evaluation board schematic](https://www.ti.com/lit/ug/slau902a/slau902a.pdf#page=38),
and the [Pi 4 GPIO and mechanical drawings](https://pip-assets.raspberrypi.com/categories/545-raspberry-pi-4-model-b/documents/RP-008341-DS/raspberry-pi-4-datasheet.pdf).
