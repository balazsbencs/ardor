# Ardor Audio X1

A 73 × 56 mm four-layer Pi 4 prototype built from Audio A0 at `0a7877e5` and the M1 MIDI and expression circuits. The audio path, relay and Pi header stay in their A0 positions. The optional headphone amplifier lives on its own board. No headphone parts or links are required for normal line output.

[KiCad 10 project](Ardor_X.kicad_pro) · [Schematic PDF](review/Ardor_X.pdf) · [Assembly drawing](review/assembly.svg) · [Underside](review/bottom.png) · [Module review](.pcba-workflow/circuit-review.md) · [Costs and stock](.pcba-workflow/cost.md)

![X1 component side with all optional headers shown](review/top.png)

**Prototype only.** Check mechanical fit before buying boards. The extra 8 mm on the right can sit over Pi USB/Ethernet hardware. Measure header stack height including solder tails, standoffs, display flex, cooler, enclosure and cable exits. Use an extended-height underside socket or a suitable riser. H1/H2 use the Pi's 58 mm spacing. H3 now aligns with the lower Pi hole at (3.5, 52.5) mm. H4 at (34.8, 52.5) mm is an auxiliary support over the Pi, so use an insulating spacer only where there is clearance. Do not drill the Pi. All four holes are 2.7 mm. Use insulating hardware. The render shows the nominal socket and all headers, including optional and probe positions.

## Audio power

Pi 5 V passes through FB1 to separate regulators for the op-amps and codec. The Pi and analog circuits share ground. The new 4.2 V rail reduces available input swing. Check loud pickups for clipping before evaluating noise. See the [power design](.pcba-workflow/architecture.md) and [bench procedure](.pcba-workflow/circuit-review.md).

With the optional headphone board disconnected, measure relative to TP4. Expect 4.2 V at TP1, 3.3 V at TP2 and about 2.1 V at TP3 after settling. TP1 is no longer a 5 V point.

## Reading the board

With the Pi connector along the top edge, the right column runs from FS1 through FS4, then HP PWR and HP OUT. Each switch has its own ground. The MIDI header sits one column inward with DIN 5 (tip) above DIN 4 (ring) for TRS MIDI Type A. The expression header at the left runs tip, ring, ground from top to bottom. The two central four-pin rows are probe points.

The underside lists physical Pi pin numbers with their assigned functions. CAP and PLAY are capture and playback from the Pi’s perspective. EN controls the audio relays. IO numbers are BCM GPIO numbers. The underside also has the test point key and JP301 polarity map. WIP and EXC mean wiper and excitation, SEL selects the ADC address, and PU is the resistor side of a pull-up jumper.

Use the current placement files. The 80 × 68 mm prototype positions and lower hole pattern are obsolete.

## Panel wiring

Use pad numbers, with the square pad as 1 on the added headers. Wire with power off. All added headers use 2.54 mm pitch. J2/J3 retain JST PH 2 mm pitch.

| Header | Pins in numerical order | Connection |
|---|---|---|
| J1 | Pi 40-way, underside | Pi supplies 5 V and 3.3 V. No separate supply |
| J2 | Tip, ground | Guitar input |
| J3 | L, ground, R | Muted stereo line output, nominal 1 Vrms |
| J6, J7, J8, J9 | Signal, ground | FS1–4 normally open momentary contacts. GPIO5, 6, 13, 16 respectively, Pi pins 29, 31, 33, 36 |
| J202 | DIN 4 (ring), DIN 5 (tip) | Isolated MIDI input. Leave DIN 1, 2, 3 and shell open. Insulate the shell. For TRS Type A use an insulated jack and leave sleeve disconnected (SLV NC). For Type B swap tip and ring. Neither loop wire is ground |
| J203 | Chassis, ground | Bond pin 1 to metal case. R101 joins it to ground |
| J302 | Tip, ring, sleeve | **Passive 10–100 kΩ expression pedal only**. No powered CV or audio |
| J201 | 5 V, 3.3 V, ground, MIDI RX | Probe only. Leave empty |
| J301 | 3.3 V, ground, SDA, SCL | Probe only. Leave empty |

Use short twisted signal/return pairs for internal switches. Do not feed voltage to the contacts or route them to external jacks without protection. The existing controls overlay supplies pull-ups and 20 ms debounce. Do not stack another MIDI receiver or another ADC at 0x48.

- Fit **two** JP301 shunts. Tip wiper uses 1–3 and 2–4. Ring wiper uses 3–5 and 4–6. Change only with power off.
- Fit JP302 1–2 for 0x48. Leave JP303 and JP304 open. The Pi supplies I²C pull-ups.
- Use the TAC5212-enabled image and overlay from the audio branch, plus Ardor controls, uart4, midi-uart4 and ADS1115 channel A at 0x48. Select the TAC5212 sound card instead of Codec Zero. Check the codec at 0x51. Calibrate heel and toe in settings for each pedal.

## Optional stereo headphones

Use the existing [THT headphone board](../ardor-modules-tht/headphones/README.md) with its [separate BOM](../ardor-modules-tht/headphones/BOM.csv). Its OPA1656ID is hand-solderable. The smaller [SMT module](../ardor-modules/headphones/README.md) has the same harness but its amp was out of stock. Build one or neither.

| X1 | Module | Straight-through harness |
|---|---|---|
| J4 | J101 | 1 Pi 5 V, 2 ground, 3 GPIO10 enable |
| J5 | J102 | 1 post-relay L, 2 ground, 3 post-relay R |

**Do not swap the two three-pin leads.** Key or mark both ends before fitting. Only the module's J602 drives headphones, in L, R, ground order. The amp follows master volume and mute. J3 remains active. With the THT board's 20 kΩ inputs use at least 20 kΩ per external line channel to keep the parallel load at or above 10 kΩ. Start with J3 unplugged.

For the THT amp apply [headphone-delay.patch](headphone-delay.patch) to the TAC5212 firmware tree before building, and set `ARDOR_THT_HEADPHONES=1` in `/etc/ardor-pedal.env`. The patch adds five seconds after audio readiness on every start before either relay can close. The default adds no delay. It was checked against both local and A0 supervisor sources and tested with mocked sleep. It has not been installed on a Pi. An abrupt power cut can still produce a transient.

Test with **32 Ω dummy loads** and scope both channels at startup, restart, shutdown and unexpected loss of power before connecting headphones. Check DC, clipping, oscillation and relay operation. Use 32–300 Ω headphones only after bench verification, starting at minimum volume.

## Assembly and verification

Use [hand-assembly.csv](hand-assembly.csv) with either matched BOM/CPL pair in the [cost notes](.pcba-workflow/cost.md). The optional and probe headers are shown in CAD for clearance. U201 is required, hand-fit pin 1 to the marked pad at the lower right of the DIP in the top view. Inspect QFN orientation, relay, diode bands and ADC pin 1 before power.

Run `python3 check-assembly.py` in this directory to reconcile both placement options with the saved KiCad positions and dated sourcing data. Regenerate positions after any PCB change. The CSV files are review candidates. Supplier placement, fit, lifecycle and bench tests remain open. No Gerber release or order is implied.
