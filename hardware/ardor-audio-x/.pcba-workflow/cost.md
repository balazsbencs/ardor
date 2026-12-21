# X1 prototype sourcing • 20 December 2026

[Public JLCPCB catalogue snapshot](../review/catalogue.csv) · [Full SMT lock in progress](sourcing-lock.csv) · [Cost arithmetic](../review/cost.csv) · [JLCPCB fee guide](https://jlcpcb.com/help/article/pcb-assembly-price) · [Capabilities](https://jlcpcb.com/capabilities/pcb-assembly-capabilities)

All 36 SMT codes covered both two and five assembled boards at the recorded UTC checks, including modeled attrition. Stock is unreserved. Limiting lines were K1 C231390 (362), U1 C44853694 (521), BAT54H C426769 (7,670) and C14 C527201 (12,557). U301 C37593 had 48,326. Manual U201 onsemi H11L1M C16587 showed 37,802 in the assembly catalogue. Verify separate retail purchase availability. Never add U201 to the top SMT upload.

## Choose a matched pair

- **Default** [BOM](../JLCPCB_BOM.csv) and [CPL](../JLCPCB_CPL.csv) have 101 placements across 24 Basic and 12 Extended codes. All protection is assembled. Hand-fit the items in [the manual list](../hand-assembly.csv).
- **Hand finish** [BOM](../hand-finish/JLCPCB_BOM.csv) and [CPL](../hand-finish/JLCPCB_CPL.csv) have 93 placements and nine Extended codes. Also buy and fit [these eight components per board](../hand-finish/fit-by-hand.csv) before use. C202/C203 are 1 kV C0G. D203/D204 are bidirectional. On D303–306 the band goes to pad 1. This saves $9.21 in feeder charges per order, before separate parts and freight. Use only if comfortable soldering SOD-323 parts. Do not omit protection.

The new circuits share A0's bypass, ESD, switching diode and resistor codes. C367316, C69324, C426769, C37593 and C2877861 add Extended feeders. The first three move to hand assembly in the second option. FB1 and C26 reuse Basic parts. U6 (C2877861) had 2,425 available. Its five-piece minimum at $0.3299 plus one $3.07 feeder costs $4.72 on the two-board order. Separating headphones avoids a second setup on the default build. Both TPA6132A2RTER C69901 and RTET C2863070 returned zero. The THT board's exact OPA1656ID C1346368 showed 66. Other headphone components, sockets and panel hardware need a separate retail stock check. No alternate is authorized.

## Model in USD, not a quote

For two boards the full SMT model is $31.76 parts + $36.84 loading + $10.56 setup, stencil and joints + $3.28 assumed QFN inspection = **$82.43** using unrounded line items. Five total **$124.71**. The hand-finish supplier subtotal is about **$70.90** for two or **$111.26** for five before buying the eight parts per board separately. The comparable A0 two-board model is $60.05. The previous $105.19 cart result was for A0 and its itemized charges were unavailable. Do not budget from the model alone.

Each code uses max(minimum quantity, placements × boards + loss) and the applicable price break. The lock includes parts and feeders only. Economic assumptions are $8.18 setup, $1.53 stencil, $3.07 per Extended type, $0.0016 per numbered SMT pad and $1.64 per codec for X-ray. Excludes PCBs, manual parts, freight, VAT, panel/fixture or other supplier fees. Recheck stock, tier, price, inspection and assembly class in the actual cart. Start with single design, four-layer 1.6 mm FR-4, green, standard stack, 1 oz outer copper, lead-free HASL, top only. The [advertised prototype price](https://jlcpcb.com/ads/pcb-prototype) starts at $2 for five boards. Confirm eligibility with assembly in the cart. Review exposed-pad vias and stencil with the supplier before choosing a via process.

CPL uses KiCad absolute coordinates with negative Y and native CCW rotations. Check Gerber alignment and every supplier model, particularly U1, K1, U6, U301 and diodes. A matching code and quantity cannot establish rotation. The sourcing validator remains BLOCKED for incomplete lifecycle and model qualification. The lock records inherited footprint and electrical mappings, not supplier model approval.
