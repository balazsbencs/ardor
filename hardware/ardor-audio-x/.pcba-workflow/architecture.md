# X1 architecture

The Pi owns I²C, audio clocks, UART4 RX and GPIO10. [Panel pin map and startup](../README.md) and [circuit review](circuit-review.md) define the connections. The A0 high-impedance buffer and differential driver feed the TAC5212. Differential receivers feed the output capacitors and default-grounded K1. The J5 branch is downstream of K1. No headphone amplifier or volume control is fitted on X1.

The Pi supplies all rails. Additional design allocations above A0 are 10 mA at 5 V and 5 mA at 3.3 V for MIDI, 15 mA at 3.3 V for expression, and optionally 150 mA at 5 V plus about 5 mA GPIO drive for THT headphones. Allow these loads during startup as well as play, plus unmeasured capacitor inrush. Budget separately for Pi, A0, display and USB. Off means no external drive. No power injection, live header insertion or independent amplifier supply. During reset R23 holds the relay drive low. Linux controls unmute, restart and orderly shutdown. Loss of 5 V releases K1 mechanically. Dropout timing is unverified.

Internal harnesses use 3.3 V logic, passive contacts or analog line levels. Reserve the existing Pi I²S pins 12/35/38/40 and damping network. Keep panel leads short and separate MIDI and switches from pickup wiring. Edge rates, noise, return currents and enclosure clearances require measurement. The owner should check actual stack dimensions and builder access before releasing the board.

## Four-layer audio supply

FB1 replaces X0's R1. The 120 Ω rating is at 100 MHz. C1 (22 µF) and C2 (1 µF) bypass FILT_5V. U4 LP5907 supplies CODEC_3V3. In parallel, U6 [TPS7A2042PDBVR](https://www.ti.com/lit/ds/symlink/tps7a20.pdf) supplies ANA_4V2 to U2, U3 and U5 with C26 (4.7 µF) at its output. R2/R3 and U5 establish the 2.1 V reference. K1, U201 and J4 stay on PI_5V. This arrangement targets conducted supply noise. Ground loops and electromagnetic coupling remain possible.

The 1.6 mm board uses F.Cu for components and signals, In1.Cu for a continuous ground reference under the audio circuitry, In2.Cu for the 4.2 V island surrounded by ground, and B.Cu for routing and ground. The isolated MIDI loop excludes pours on all four layers. Use a standard fab stack and confirm dielectric thicknesses before release.

As a design check, at 4.75 V on J1 and an assumed combined 100 mA through 50 mΩ, FB1 drops 5 mV. That leaves 245 mV above 4.50 V at U6 before trace losses or transients. Verify with a scope during boot and high Pi load. Confirm capacitance under DC bias and check for ringing on FILT_5V.
