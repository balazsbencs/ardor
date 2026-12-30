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
[Layout review](.pcba-workflow/layout-review.json) ·
[JLCPCB BOM](JLCPCB_BOM.csv) · [Hand assembly](hand-assembly.csv) ·
[JLCPCB cost analysis](.pcba-workflow/jlcpcb-cost.md)

KiCad reports zero schematic ERC violations, PCB DRC violations, unconnected
items and schematic-to-PCB mismatches. The SMT BOM is optimized for JLCPCB
single-sided Economic PCBA (21 Basic + 7 Extended parts; `J1`–`J3` are
hand-soldered THT). The board remains a prototype pending Pi enclosure fit,
on-board audio bring-up, and analog measurements.

## Connections

| Connector | Wiring |
| --- | --- |
| J2 guitar | 1 tip (`T`), 2 sleeve/ground (`G`). Use a short shielded lead from the panel jack. |
| J3 stereo line | 1 left (`L`), 2 ground (`G`), 3 right (`R`), labeled on `B.SilkS`. Nominally 1 V RMS at full scale into a line input. Use a load of at least 10 kΩ per channel. |
| J1 Pi | Physical pins 1/17 supply 3.3 V logic, 2/4 supply 5 V, 3/5 carry I²C. Pin 12 is BCLK, 35 is LRCLK, 38 is capture into the Pi, and 40 is playback from the Pi. Pin 19 is the existing GPIO10 output-enable signal. |

### Bring-up test points

| Test point | Net | Purpose |
| --- | --- | --- |
| `TP1` | `ANALOG_5V` | Filtered 5 V analog rail |
| `TP2` | `CODEC_3V3` | Local 3.3 V codec analog rail (`U4` output) |
| `TP3` | `VBIAS` | Buffered 2.5 V midrail bias (`U5` output) |
| `TP4` | `GND` | Analog ground reference |
| `TP5` | `GTR_BUF` | Guitar buffer output (`U2A` output) |
| `TP6` | `AMP_READY` | Pi `GPIO10` relay-enable signal |
| `TP7` | `SCL` | I²C clock |
| `TP8` | `SDA` | I²C data |
| `TP9` | `BCLK` | Codec-side I²S bit clock |

Match J1 pin 1 to the Pi's square pad on the inner row. The design uses the
Pi's I²C pull-ups. The 4.7 kΩ ADDR strap selects codec address `0x51`. The
board leaves the HAT ID pins free and uses the existing controls. The J3
harness maps by signal when replacing Codec Zero AUX OUT.

## Enable the A0 audio card

Build the Pi 4 SD image with `./scripts/build-image.sh`. With power off, fit
the A0 in place of Codec Zero. At boot Ardor checks I²C1 and loads the overlay
for A0 at `0x51` or Codec Zero at `0x1a`. Leave `dtoverlay=ardor-controls`
enabled for the GPIO10 relay. If neither address or both addresses respond,
the pedal service leaves the relay muted and logs the result as `ardor-audio`.

To force a board or troubleshoot detection, uncomment the matching
`dtoverlay=ardor-tac5212` or `dtoverlay=rpi-codeczero` line in `config.txt`.
Remove any explicit `ALSA_CARD=Zero` override from `/etc/ardor-pedal.env` when
switching to A0.

The card runs 48 kHz I²S with two 32-bit slots. The Pi supplies the clocks.
Guitar input is on capture channel 0 (left), and playback uses both line
outputs.

## First power and audio checks

1. Check both Pi rails and the regulated codec rail for shorts before mating
   the connector. Inspect the QFN corner grounds and exposed pad. The exposed
   pad has a 0.30 mm grounding via in the center of the four paste apertures.
   Agree the via closure and stencil process with the assembler to control
   solder wicking. Check analog 5 V, codec 3.3 V and midrail VBIAS at power-up.
2. With the amp disconnected, verify `ArdorA0` appears in `arecord -l` and
   `aplay -l`. Check for 48 kHz LRCLK and nominal 3.072 MHz BCLK while
   streaming. To check raw capture with Ardor stopped, use
   `arecord -D hw:ArdorA0 -f S32_LE -r 48000 -c 2 -d 5 /tmp/a0.wav`.
   Check that the guitar signal appears on the left channel.
3. Keep the outputs muted until the streams and analog bias settle. When
   unpowered or while GPIO10 is low, the post-cap DPDT signal relay `K1`
   (`G6K-2F-Y-DC5`) physically shorts `LINE_L` and `LINE_R` to ground while
   `R26`/`R27` bleed `C20`/`C21` to 0 V. Driving GPIO10 high switches `Q1`
   (`AO3400A`) to energize `K1` from `PI_5V` and connect the line receivers.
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
