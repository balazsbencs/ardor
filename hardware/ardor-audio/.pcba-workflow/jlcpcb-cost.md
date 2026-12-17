# Ardor Audio A0 — JLCPCB Cost Analysis & Optimization

This document summarizes the JLCPCB fabrication and single-sided **Economic PCBA** cost analysis for `Ardor Audio A0` (65 × 30 mm, 2-layer, 1.6 mm FR-4) and the BOM optimizations applied with **zero PCB footprint or routing changes**.

See the ready-to-upload [JLCPCB_BOM.csv](../JLCPCB_BOM.csv) (28 unique SMT lines, 62 placements) and [hand-assembly.csv](../hand-assembly.csv) (3 THT connectors).

## Summary (Before vs. After)

Prices are USD estimates excluding shipping/VAT and hand-soldered THT connectors (`J1`, `J2`, `J3`, ~$1.50–$2.50/board). JLCPCB minimum PCB quantity is 5 boards; Economic PCBA supports assembling 2 or 5 boards.

| Cost item | Before (2 PCBA) | After (2 PCBA) | Before (5 PCBA) | After (5 PCBA) |
| --- | ---: | ---: | ---: | ---: |
| Bare PCB (5 pcs, 2-layer 65 × 30 mm, Lead-Free HASL) | $4.50 | $4.50 | $4.50 | $4.50 |
| Economic PCBA setup + stencil | $9.50 | $9.50 | $9.50 | $9.50 |
| Solder joints (~176 SMT joints/board × $0.0017) | $0.60 | $0.60 | $1.50 | $1.50 |
| Extended part feeder fees ($3.00 / unique Extended part) | $45.00–$75.00 | **$21.00** (7 parts) | $45.00–$75.00 | **$21.00** (7 parts) |
| SMT components | ~$37.10 | **~$19.60** | ~$92.70 | **~$49.00** |
| **Total JLCPCB order (Lead-Free HASL)** | **$97–$127** | **~$55** | **$153–$183** | **~$86** |
| **Effective cost per assembled board** | **$48–$63** | **~$27.60** | **$31–$37** | **~$17.10** |

- **Total savings**: ~43–56% on 2 assembled boards (~$42–$72 saved) and ~44–53% on 5 assembled boards (~$67–$97 saved).
- **ENIG finish option**: Upgrading the 5 bare PCBs from Lead-Free HASL to ENIG adds ~$13–$15 total (~$2.70/PCB), which provides flatter pads for the 0.5 mm-pitch `TAC5212` VQFN-24 if desired.
- After optimization, `U1` (`TAC5212IRGER`, ~$7.79/pc at qty 1–9, ~$6.78 at 10+) accounts for **~79% of total SMT component cost**.

## Optimizations Applied

| Change | Before | After (LCSC #) | Fee / BOM impact | Electrical tradeoff |
| --- | --- | --- | --- | --- |
| Dual op-amps `U2, U3` | `OPA2320AIDR` (~$3.50/pc) | `TLV9062IDR` (`C398355`, ~$0.12/pc) | −$6.77/board | Pin-for-pin SOIC-8 drop-in (10 nV/√Hz, 0.5 pA $I_b$, RRIO 1.8–5.5 V). Adds ~1.1 dB input-referred noise (~116.5 dB vs 117.6 dB SNR), still quieter than passive pickups and >25 dB quieter than Codec Zero. |
| `VBIAS` buffer `U5` | `OPA320AIDBVR` (~$0.80/pc) | `TLV9061IDBVR` (`C398358`, ~$0.05/pc) | −$0.75/board | Pin-for-pin SOT-23-5 drop-in (`1=OUT, 2=V-, 3=IN+, 4=IN-, 5=V+`). Identical DC bias buffering. |
| Precision resistors (`R11–R22, R29`) | 0.1% thin-film (Extended, 6–7 unique types) | UNI-ROYAL 1% Basic (`C21190`, `C23186`, `C23193`, `C25804`, `C4184`) | −$18.00 feeder fees + lower unit cost | `R12` 4.99 kΩ → 5.1 kΩ and `R14` 499 Ω → 510 Ω give nominal diff gain +0.09 dB (`1.010×`). Line-receiver CMRR becomes ~40 dB worst-case (vs ~60 dB with 0.1%); `R15–R22` can be upgraded back to 0.1% thin-film (+$6 total) with zero PCB changes if needed. |
| Supply filter `R1` | `2.2 Ω 0805` (Extended) | `10 Ω 0805` Basic (`C17415`) | −$3.00 feeder fee | Drops 0.36 V typical at 36 mA (`ANALOG_5V ≈ 4.64 V`, >1.1 V above `LP5907` dropout) while improving 5 V RC supply filtering by 4.5×. |
| DAC LPF caps `C22–C25` | `150 pF C0G 0603` (Extended) | `100 pF C0G 0603` Basic (`C14858`) | −$3.00 feeder fee | Moves reconstruction LPF from 106 kHz to 159 kHz (−0.07 dB at 20 kHz), still strong out-of-band attenuation. |
| AC coupling caps `C16, C17, C20, C21` | `4.7 µF / 25 V` + `10 µF / 25 V` (2 reels) | Unified `10 µF / 50 V X5R 1206` Basic (`C13585`) | −1 reel / Basic | Shared with `ardor-io-revc`; 50 V rating reduces DC-bias capacitance derating at 2.5 V bias. |
| Input cap `C14` | `100 nF C0G 0805` (unstocked at LCSC) | `10 nF / 50 V C0G 0805` Yageo `CC0805JKNPO9BN103` (`C527201`, Extended, 12,962 in stock) | Resolves stockout | $f_c = 15.9\text{ Hz}$ into `1 MΩ` (`R10`), well below 82 Hz low-E (and 41 Hz bass), while retaining zero-microphonic C0G dielectric. |
| Remaining passives & discretes | Generic MPNs | Verified JLCPCB Basic parts (`C12891`, `C15849`, `C15850`, `C14663`, `C1779`, `C81598`, `C20917`, `C23140`, `C23162`, `C22935`, `C25819`, `C22775`, `C25803`) | $0 feeder fees | Matches `ardor-io-revc` Basic library wherever shared. |

## Remaining 7 Extended Parts ($21.00 total feeder fees)

Live JLCPCB SMT stock verified via `cart.jlcpcb.com` (all 21 Basic parts have 1.3M–41.6M units in stock):

| Ref | Part | LCSC # | Live stock | MOQ | Unit price | Why kept |
| --- | --- | --- | ---: | ---: | ---: | --- |
| `U1` | `TAC5212IRGER` | `C44853694` | 584 | 1 | $7.77 | Core audio codec |
| `U2, U3` | `TLV9062IDR` | `C398355` | 163,531 | 1 | $0.11 | Low-noise RRIO CMOS dual op-amp (10 nV/√Hz, 0.5 pA $I_b$) |
| `U5` | `TLV9061IDBVR` | `C398358` | 210,554 | 5 | $0.09 | Single RRIO CMOS buffer for `VBIAS` |
| `U4` | `LP5907MFX-3.3/NOPB` | `C80670` | 33,487 | 5 | $0.16 | Ultra-low-noise LDO (6.5 µVrms) for `CODEC_3V3` |
| `K1` | `G6K-2F-Y-TR DC5` | `C231390` | 818 | 1 | $1.14 | Low-power DPDT signal relay for click-free hard mute |
| `D1` | `PESD5V0S1BA,115` | `C19224` | 32,862 | 20 | $0.07 | Low-capacitance (35 pF) bidirectional ESD diode on guitar input |
| `C14` | `CC0805JKNPO9BN103` | `C527201` | 12,962 | 5 | $0.08 | 10 nF / 50 V C0G/NP0 input coupling cap (avoids piezoelectric microphonics) |

## JLCPCB Order Settings to Avoid Extra Fees

1. **Keep `J1`, `J2`, `J3` out of JLCPCB assembly** (hand-solder via [hand-assembly.csv](../hand-assembly.csv)): assembling THT parts or bottom-side `J1` forces **Standard PCBA** (+$17–$25 setup + THT hand-soldering fees).
2. **Single-sided Top SMT Economic PCBA**: all 62 SMT placements are on `F.Cu`.
3. **Via covering = Tented** (do **not** select Epoxy Filled & Capped / POFV): the single 0.30 mm via in `U1`'s exposed pad is already tented on `B.Mask`; selecting POFV adds ~$30–$50+ and forces Standard PCBA.
4. **Future volume lever (optional PCB revision)**: replacing `U5` (`TLV9061IDBVR`, SOT-23-5) with a third `TLV9062IDR` (SOIC-8, one spare channel tied as unity follower) would eliminate 1 Extended feeder fee (−$3.00/order), requiring a minor layout update not warranted for A0.
