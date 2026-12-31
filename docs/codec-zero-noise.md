# Codec Zero hiss and ADC/DAC alternatives

## What we verified

In issue #185, a builder heard steady hiss through a high-gain A2 NAM capture
with the gate off, even with the guitar volume at zero. The Ardor buffer restored
the guitar's highs. On the same Pi 5, OpenRig 0.31.0 and preset, an Antelope Zen
Tour USB interface was audibly quieter. The swap makes the audio hardware path
a useful lead. It changed capture, playback and potentially the gain staging,
so the noise source within that path is still open. [GitHub issue #185](https://github.com/balazsbencs/ardor/issues/185)

Renesas specifies 90 dB typical A-weighted ADC SNR for the DA7212 with no input
selected. An AUX recording also includes noise from the input path and its gain
stages. The reporter used AUX at −18 dB and Mixin at 0 dB, with hard strums near
−6.5 dBFS. Ardor's stored Codec Zero state uses AUX at 0 dB, Mixin at +6 dB,
and ADC digital volume at 0 dB. The two setups need separate measurements at
matched signal levels. A steady hiss can also come from analog circuitry or
power, so listen for it and inspect the spectrum. [DA7212 datasheet, table 7](https://www.renesas.com/en/document/dst/da7212-datasheet?r=1563326#page=14) · [Ardor mixer state](../buildroot/external/board/ardor-pedal/codec-zero.state)

The recorded Ardor bench addresses did not respond over SSH during this
investigation. We have no measured Pi 4 noise floor or alternative-board
latency from this check.

## Which boards to try

For a custom replacement that combines the converter and guitar buffer, see
the [Ardor audio board concept](../hardware/ardor-audio/.pcba-workflow/architecture.md).

| Board | Published audio specs | Ardor fit |
| --- | --- | --- |
| **HiFiBerry DAC2 ADC Pro** | Stereo in/out at 48 kHz. Typical ADC/DAC SNR 110/112 dB. | First HAT to bench. Keep the guitar buffer and adapt the line wiring. The ALSA mixer can adjust input gain to match the Codec Zero test. Audiophonics listed it in stock at €99. [Datasheet](https://www.hifiberry.com/docs/data-sheets/datasheet-dac2-adc-pro/) · [EU listing](https://www.audiophonics.fr/fr/modules-dac-et-interfaces/hifiberry-dac2-adc-pro-p-19984.html) |
| **HiFiBerry DAC+ ADC** | Stereo in/out at 48 kHz. Typical ADC/DAC SNR 110/112 dB, with ADC THD+N specified at −85 dB versus −90 dB for the DAC2 ADC Pro. | Lower-cost HAT. Gain is jumper-selectable at 0, 12 or 32 dB. The vendor listed it at $49.90. [Datasheet](https://www.hifiberry.com/docs/data-sheets/datasheet-dac-adc/) · [Vendor shop](https://www.hifiberry.com/shop/) |
| **Blokas Pisound** | Stereo in/out at 48 kHz, with 110 dB from Blokas's analog loopback test. Its input is 100 kΩ, so keep the buffer for passive pickups. | The original Pisound uses GPIO17 for its button, which conflicts with Ardor's encoder. At 100 × 56 mm it also needs an enclosure fit check. Blokas listed it out of stock. [Audio tests](https://blokas.io/pisound/docs/audio/) · [Specs](https://blokas.io/pisound/docs/specs/) · [Button](https://blokas.io/pisound/docs/the-button/) · [Vendor listing](https://blokas.io/store/product/pisound/) |
| **Blokas Pisound Micro** | Stereo codec, 8–96 kHz, vendor SNR >98 dB. | Requires soldered connectors and reserves GPIO16, which Ardor uses for footswitch 4. Consider it for a revised control layout. [Specs and pinout](https://blokas.io/pisound-micro/docs/detailed-specs/) · [Setup](https://blokas.io/pisound-micro/docs/getting-started/) |
| **HEStore PCM1802-M + GY-PCM5102** | TI specifies 105 dB typical A-weighted ADC SNR at 44.1 kHz and 112 dB typical DAC SNR at the chip level. | HEStore listed both modules in stock. A carrier would need a single 48 kHz duplex ALSA card for shared I²S clocks, followed by analog and latency qualification. [ADC module](https://www.hestore.eu/en/prod_10047638.html) · [DAC module](https://www.hestore.eu/en/prod_10043341.html) · [TI ADC datasheet](https://www.ti.com/lit/ds/symlink/pcm1802.pdf#page=6) · [TI DAC datasheet](https://www.ti.com/product/PCM5102A) |

For a USB reference, use a class-compliant interface already on hand. One
specific candidate is the Scarlett Solo 4th Gen, which offers 48 kHz I/O and a
1 MΩ instrument input with a published 112 dB A-weighted dynamic range. Its
instrument input is channel 1. Disable direct monitoring during the Ardor A/B
and verify the capture channel. Focusrite confirms class compliance and
provides official support for macOS and Windows. [Focusrite specs](https://userguides.focusrite.com/hc/en-gb/articles/17505454908562-Scarlett-Solo-4th-Gen-Specifications) · [User guide](https://fael-downloads-prod.focusrite.com/customer/prod/downloads/scarlett_solo_4th_gen_user_guide-pdf-en.pdf) · [Linux statement](https://support.focusrite.com/hc/en-gb/articles/208530735-Is-my-Focusrite-Product-compatible-with-Linux)

### Ardor image checks for HiFiBerry and USB

- The pinned Pi 4 kernel defconfig enables both HiFiBerry drivers and USB
  audio as modules. For a HAT trial use `hifiberry-dacplusadcpro` for DAC2 ADC
  Pro or `hifiberry-dacplusadc` for DAC+ ADC in place of `rpi-codeczero`. Check
  that the matching `.dtbo` is on the boot partition. Ardor stages overlays
  from the firmware package and explicitly rebuilds the Codec Zero overlay
  from the kernel tree. Check the version and binding of the selected overlay
  on the trial image. [Kernel defconfig](https://github.com/raspberrypi/linux/blob/256d6b4bc33527fae9967773b2a0d3b92e1bd000/arch/arm64/configs/bcm2711_defconfig) · [Boot image staging](../buildroot/external/board/ardor-pedal/post-image.sh)
- Select the new ALSA card for both streams. The pedal service currently
  defaults to `ALSA_CARD=Zero` and restores a Codec Zero mixer profile. Check
  the replacement's mixer state, capture channel and hardware 48 kHz duplex
  before running the pedal. [Pedal environment](../buildroot/external/board/ardor-pedal/rootfs-overlay/etc/ardor-pedal.env) · [Service startup](../buildroot/external/package/ardor-pedal/S99ardor-pedal)
- HiFiBerry documents I²C on GPIO2/3 and audio on GPIO18–21. Compare the exact
  board revision with the Ardor pin table, verify I²C sharing with the ADS1115
  on companion builds, and check header and enclosure clearance. The HiFiBerry
  candidates can put out 2.1 V RMS against Codec Zero's 1 V RMS AUX OUT rating.
  Set the playback level before connecting the existing output stage or an amp.
  [HiFiBerry pin use](https://www.hifiberry.com/docs/hardware/gpio-usage-of-hifiberry-boards/) · [Codec Zero audio docs](https://www.raspberrypi.com/documentation/accessories/audio.html)

## Pi 4 bench comparison

1. Use the same Pi 4, power supply, buffer and 48 kHz Ardor build. Save the
   mixer state for every run. Use a fixed test tone at the buffer input to
   match each card's recorded level without clipping, and separately match
   the analog playback levels using a fixed digital tone and a common recorder.
2. With the gains fixed, short tip to sleeve at the buffered guitar input and
   capture 10 seconds of raw audio on the guitar channel. Repeat with the
   guitar plugged in and its volume at zero. For line-input candidates, also
   capture with the AC-coupled line input terminated by a known low-impedance
   source to check the contribution of the buffer and its supply. Report
   20 Hz–20 kHz RMS in dBFS and keep the spectrum for each capture.
3. Use the same recorder and load on each board's analog output. Record digital
   silence to check playback noise, then compare the same clean and high-gain
   presets with the gate off. Replay each raw capture through the same preset
   and playback chain at the calibrated level to isolate capture differences.
4. On the candidates with lower measured noise, verify the existing 64-frame
   setting, record round-trip latency and xruns under a real preset, and check
   headroom, boot mute and all controls.
