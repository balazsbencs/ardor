# Ardor audio board concept

## Proposed first board

```mermaid
flowchart LR
  Guitar[Mono guitar jack] --> Buffer[Protection and 1 MΩ buffer]
  Buffer --> Driver[Differential ADC driver]
  Driver --> Codec[Stereo codec]
  Codec <-->|48 kHz duplex I²S| Pi[Raspberry Pi 4]
  Codec --> Outputs[Stereo line receivers and mute]
  Outputs --> Line[Existing L/R/GND harness]
```

The [A0 prototype](../README.md) uses two copper layers in a 65 × 30 mm
outline. Keep the guitar lead short and shielded. Ground pours on both faces
provide the return paths around the routed signals. The board replaces the
Codec Zero and the separate buffer.
It uses the panel jacks and keeps the existing footswitch, encoder, MIDI and
expression wiring. Use one ADC channel for guitar, with a defined state for the
other channel. Verify the left channel maps to Ardor's default input. Derive a
mono amp output in the existing companion board where fitted. Check loaded
stereo line output around 1 V RMS at full scale for compatibility with the
existing Codec Zero AUX path. [Hardware assembly guide](../../../docs/hardware-assembly.md)

### Codec shortlist

**A0 codec is the TI TAC5212.** Its 119 dB ADC and 120 dB DAC
dynamic ranges are typical A-weighted results under the datasheet's respective
differential test conditions. Direct single-ended DAC output is rated at 111 dB
at 3.3 V. Use a single-ended-to-differential ADC driver and two differential
line receivers for the existing single-ended output harness. The nameplate
figures describe the codec. The board's noise also depends on the input source,
buffer, resistor network, bias supply and output stages. [TAC5212 datasheet](https://www.ti.com/lit/ds/symlink/tac5212.pdf#page=8)

**Fallback: PCM1863 + PCM5122.** TI specifies 110 dB ADC and 112 dB DAC SNR.
This is the converter pair declared in the HiFiBerry DAC+ ADC Pro kernel overlay,
so there is an existing single-card design and mixer implementation to evaluate.
It remains a two-chip layout with a separate ADC driver and input buffer.
[PCM1863](https://www.ti.com/product/PCM1863) · [PCM5122](https://www.ti.com/product/PCM5122) · [Pinned Pi overlay](https://github.com/raspberrypi/linux/blob/256d6b4bc33527fae9967773b2a0d3b92e1bd000/arch/arm/boot/dts/overlays/hifiberry-dacplusadcpro-overlay.dts)

## Interfaces and power

| Interface | Initial implementation |
| --- | --- |
| Guitar input | 1 MΩ nominal with low-capacitance protection. AC-couple and bias a low-input-current buffer on the filtered 5 V rail. Check gain and overload recovery with representative passive and active pickups. |
| Codec input | AC-coupled differential drive, with matched impedance on both legs. Start without gain automation. Size the gain and RC network for the actual codec input impedance and headroom. |
| Codec output | Differential DAC into two single-ended line receivers. Provide AC coupling or controlled DC offset, hot-plug protection and a default-muted output controlled by Ardor readiness. |
| I²S, 3.3 V logic | Pi drives BCLK and LRCLK on GPIO18/19. Codec capture drives GPIO20. Pi playback drives GPIO21. At 48 kHz with two 32-bit slots the initial BCLK target is 3.072 MHz. Verify clock mode and simultaneous streaming before fixing the design. Keep all traces short with a continuous return, and check ringing on the assembled stack. |
| I²C, 3.3 V open drain | Pi controls the codec on GPIO2/3. The 4.7 kΩ ADDR resistor selects 0x51 and the companion ADS1115 remains at 0x48. Start at 100 kHz and check the Pi pull-ups on the full stack. HAT ID pins are unused. |

Feed the board from Pi 5 V. Use a filtered branch for the op-amps and a quiet
local 3.3 V regulator for codec analog supply. Use the Pi's 3.3 V domain as the
starting point for codec logic supply so bus levels follow the host. Verify
sequencing and reverse current before connecting any independently powered
bench fixture. Reserve test access for both audio rails, ground, I²C, I²S,
the ADC driver and mute. Keep the unbuffered input away from clocks, regulator
current loops, display flex and relay return currents.

| Mode or rail | Preliminary budget |
| --- | --- |
| Codec 3.3 V analog, active | Reserve 40 mA. TI quotes 28.5 mA typical in a different 48 kHz duplex headphone mode with the PLL and mic bias on. Measure the selected line-output mode and startup surge. |
| Pi 3.3 V logic, active | Reserve 5 mA for codec I/O and control. TI quotes 0.3 mA typical IOVDD in the referenced mode, excluding board loads. |
| Filtered 5 V, active | Reserve a further 15 mA for buffer, ADC drive and line receivers. Verify output load and regulator dropout at the lowest host supply. |
| Pi 5 V relay coil, unmuted | Reserve ~22 mA for `K1` (`G6K-2F-Y-DC5`, 100 mW nominal at 5 V) directly on `PI_5V`, kept off the filtered `ANALOG_5V` rail. |
| Off and fault | Keep outputs muted. Measure any current through I²S/I²C while either side powers down. Startup peak and muted idle current are bench measurements. |

## Bring-up order

1. Prove the codec as one full-duplex ALSA device on the Pi 4 with the Ardor
   kernel. The pinned source has no TAC5x1x codec selection in ASoC Kconfig.
   TI provides driver source. Test it with a prototype overlay, fixed I²S
   format and automatic gain controls disabled. TI's evaluation board exposes
   an external secondary serial port. Confirm the driver can route that port
   and that the Pi owns the control and audio buses before using the EVM. A
   small codec breakout wired like the proposed primary port is the other
   path. [Pinned codec Kconfig](https://github.com/raspberrypi/linux/blob/256d6b4bc33527fae9967773b2a0d3b92e1bd000/sound/soc/codecs/Kconfig) · [TI driver](https://www.ti.com/tool/TAC5X1X-LINUX-DRIVER) · [EVM guide](https://www.ti.com/lit/ug/slau902a/slau902a.pdf#page=14)
2. Bench the fitted buffer and differential ADC driver. Measure noise and
   clipping both with a shorted instrument input and a
   representative pickup source. Set levels using a fixed calibration tone.
3. Keep the output muted through power-up, codec configuration and clock lock.
   Unmute after the stream starts and the analog output settles. Test service
   restart, normal shutdown, abrupt power loss and hot-plug with a recorder
   connected. Verify that mute depends on readiness and has a safe hardware default.
4. Compare the first PCB with buffered Codec Zero and a USB or HiFiBerry
   reference. Hold input sensitivity and playback voltage constant. Measure
   capture and playback separately at 48 kHz. With the gate off, check raw
   20 Hz–20 kHz RMS, a representative high-gain preset, round-trip latency and
   xruns at 64 frames. Repeat with the display, Wi-Fi and normal pedal power
   in use. The initial capture goal is at least 10 dB less noise than Codec
   Zero in the matched test. [Baseline procedure](../../../docs/codec-zero-noise.md#pi-4-bench-comparison)
