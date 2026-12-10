# Experimental Rust NAM backend

**Adoption requirement:** parametric model support is mandatory. The experimental
backend now includes ConcatWaveNet/ConcatLSTM, schema-1 FiLM and supported dense
A2 HyperWaveNet inference, including their parametric containers. Ardor retains
its existing C++ controllers, smoothing, hypernetwork and DC filter. The
[parametric integration report](nam-rust-parametric-support.md) tracks the
qualification and remaining limits. C++ fallback does not qualify as Rust support.

C++ remains the default, and `ARDOR_ENABLE_RUST_NAM` defaults to OFF. Unsupported
layouts fall back as whole model trees and report C++; this includes A1 runtime
HyperWaveNet updates, grouped/projected weight updates, ordinary snapshot
SlimmableContainers and nested condition DSPs. The prototype adds no manager
setting and changes no saved presets.

The experimental backend pins upstream NeuralAmpModeler-rs at
[`c412eaa`](https://github.com/fabiohl/NeuralAmpModeler-rs/commit/c412eaaaa7bfb989b32a2660719526a53eb13d5d), which includes merged PRs
[#9](https://github.com/fabiohl/NeuralAmpModeler-rs/pull/9),
[#10](https://github.com/fabiohl/NeuralAmpModeler-rs/pull/10),
[#12](https://github.com/fabiohl/NeuralAmpModeler-rs/pull/12),
[#13](https://github.com/fabiohl/NeuralAmpModeler-rs/pull/13),
[#14](https://github.com/fabiohl/NeuralAmpModeler-rs/pull/14),
[#15](https://github.com/fabiohl/NeuralAmpModeler-rs/pull/15), and
[#16](https://github.com/fabiohl/NeuralAmpModeler-rs/pull/16). The earlier
parametric qualification used fork commit
[`d4fe53328c4c6f06a9a24f84c72b857a5423c32d`](https://github.com/balazsbencs/NeuralAmpModeler-rs/tree/d4fe53328c4c6f06a9a24f84c72b857a5423c32d).
The newer upstream pin still needs matched Pi timing. The two local NEON
optimizations in the combined Pi experiment are separate from this pin.
The historical snapshot results below used upstream commit
[`7de6fe17ea7238d8905d7c918214fcbf77cc3328`](https://github.com/fabiohl/NeuralAmpModeler-rs/tree/7de6fe17ea7238d8905d7c918214fcbf77cc3328).
Cargo.lock pins its transitive dependencies. The C++ reference remains Ardor's
existing `4c0ee78b71abd5eb20aec58562e7540f43caac3b` with `NAM_ENABLE_A2_FAST`
and `NAM_SAMPLE_FLOAT`.

## Build and selection

The bridge currently supports Linux x86-64-v3 and AArch64, including Buildroot cross builds. It requires Rust
1.99 or newer, Cargo, and the usual Ardor C++ dependencies. The upstream
mirrored buffers require Linux 6.3 or newer. Other platforms are rejected by
this prototype's CMake integration. Leaving the option off requires no Rust.

```sh
cmake -S . -B build-nam-rust \
  -DARDOR_UI_BACKEND=none -DARDOR_ENABLE_RUST_NAM=ON
cmake --build build-nam-rust --target \
  pedal-nam-bench pedal-nam-chain-bench pedal-nam-backend-smoke \
  pedal-nam-rust-parametric-smoke pedal-nam-parametric-bench
ctest --test-dir build-nam-rust -R 'pedal-nam-(backend|rust-parametric)-smoke' --output-on-failure

build-nam-rust/pedal-nam-bench --backend cpp --cpu 2 \
  --block-sizes 32,64,128 --warmup 500 --iterations 10000 SNAPSHOT.nam
build-nam-rust/pedal-nam-bench --backend rust --cpu 2 \
  --block-sizes 32,64,128 --warmup 500 --iterations 10000 SNAPSHOT.nam

build-nam-rust/pedal-nam-chain-bench --backend rust --cpu 2 \
  --block-sizes 32,64,128 --counts 1,2 --warmup 500 --iterations 10000 \
  --amp AMP-SNAPSHOT.nam --cab PEDAL-SNAPSHOT.nam
```

If Cargo is outside PATH, set `ARDOR_CARGO_EXECUTABLE` to its absolute path.
For rustup, keep its RUSTUP_HOME and CARGO_HOME environment available to the
build. The implementation session used a portable Rust 1.100.0 under `/tmp`;
it did not change the system Rust 1.85.1 installation.

For cross compilation, provide the ordinary CMake target toolchain plus
`ARDOR_RUST_TARGET=aarch64-unknown-linux-gnu`,
`ARDOR_RUST_LINKER=/absolute/path/to/the/target-gcc`, and optionally
`ARDOR_RUST_CPU=cortex-a72`. Install that target's Rust standard library first.
The linker and sysroot must match the device libc. This is not wired into the
production Buildroot package; use a separate benchmark build. The Cortex-A72
archive was linked with the existing Buildroot SDK and tested on the physical
Pi, as reported below.

Both benchmarks reject `--backend rust` when the feature was not compiled.
CSV rows append an actual `backend` column. The chain benchmark also reports
`amp_backend` and reports `mixed` if repeated processors chose different
backends. Its diagnostics inspect the loaded engine blocks, not a separate
probe. `--backend rust` expresses a preference: always inspect these columns
before attributing a timing to Rust. Existing CSV columns are retained.

Code can select individual processors with `NamProcessor(NamBackend::Rust)`.
`NamProcessor::setDefaultBackend` selects the preference for subsequently
constructed processors, including full chains. It does not modify already
loaded processors. Loading, selection and destruction remain control-thread
operations; ordinary processing and unchanged-size resets use prepared state.

## Preserved behavior and boundaries

Ardor still owns input calibration, normalization to -18 dB loudness, mono
input/output validation, sample-rate checks and splitting large calls into
prepared chunks. The bridge uses the model parser/builder directly and runs
one inference instance. It does not enable the upstream stereo pipeline,
resampling, oversampling, noise gate, adaptive quality reduction or automatic
model switching. The host must retain its existing denormal guard.

Preparation/prewarm happens once during loading. Subsequent WaveNet resets
clear temporal buffers without renegotiating scratch capacity. For LSTM, the
bridge preserves recurrent history on cheap reset, matching Ardor's pinned
C++ implementation: its inherited DSP::Reset with prewarm disabled only sets
the maximum buffer size. Calling the upstream Rust LSTM reset directly would
clear that history and change bypass behavior.

The private C ABI uses opaque, uniquely owned model handles. C++ supplies
disjoint input/output buffers and serializes access. Rust unwinds are caught
at the boundary; a processing panic latches the handle as failed and the C++
adapter emits silence until reload. This exceptional path is not a realtime
recovery guarantee: the standard Rust panic hook may log/allocate. Ordinary
processing/reset are covered by the Linux allocation/free audit.

The upstream libm symbol visibility guard is applied at the final Linux C++
link, because an upstream Cargo dependency's link arguments do not propagate
to Ardor's executable. Its Apache-2.0 license and NOTICE accompany the copied
linker script in `rust/nam-bridge`. Plugin packaging and export-map interaction
remain outside this prototype's validation.

## Validation

`pedal-nam-backend-smoke` checks reference LSTM, A1 Standard and both A2 tiers
at 32, 64 and 128 frames. It compares C++/Rust outputs, checks sample/block
equivalence including calls larger than the prepared block size, compares
cheap resets, checks calibration, rejects rate mismatches and malformed
reloads, and verifies snapshot-container fallback and backend selection.
`pedal-nam-rust-parametric-smoke` separately checks actual Rust parametric
dispatch, trainer references, moving/restored controls, tiers, resets, 25 input
planes, fault latching/reload and allocation/free behavior across full controllers.
Linux builds wrap malloc/calloc/realloc/free/aligned_alloc/posix_memalign to
audit processing and reset. This is a finite healthy-path heap audit, not a
proof about every model or exceptional path.

Optional CLI paths let the same test check additional fixed snapshots.
The ten tiers from the five local model bundles were extracted under `/tmp`
and checked separately; private model weights are not added to the repo.
Those extracted snapshots benchmark inference only. They do not demonstrate
that a production SlimmableContainer bundle uses Rust: it still uses C++.

The private C ABI was also linked into a small C harness on x86-64 and
AArch64. Under qemu-aarch64, LSTM, A1 Standard and compact/full A2 each
matched the native Rust output bit for bit over 32,768 samples, with a cheap
reset halfway through. See the [harness](../benchmark-results/nam-rust-host-20261124/ffi-check.c)
and [emulation results](../benchmark-results/nam-rust-host-20261124/aarch64-emulation.json).
Emulation checks the bridge and instruction path; it supplies no Pi timing,
target-libc compatibility or live-audio stability evidence.

A separate build with the Rust feature off passed the existing NAM processor
smoke and rejected a Rust benchmark request with an explicit error. Physical
Pi checks and measurements are reported below; live candidate audio
qualification remains. The guarded device procedure restores the installed
audio service after each offline pass.

## Historical snapshot measurements — host, 24 November 2026

This is an exploratory comparison on the workspace Intel Core i3-8100T, not a Pi 4 capacity qualification. C++ used GCC 14.2.0, `-O3 -DNDEBUG -march=x86-64-v3`; Rust used 1.100.0, opt-level 3, thin LTO, one codegen unit and x86-64-v3. Both used the same executable wrapper, float input, exact model weights and 48 kHz sample rate. Each case had 500 warm-up and 10,000 measured blocks, pinned to CPU 2. C++ then Rust ran sequentially. The host retained normal background services; no CPU isolation, realtime scheduling or fixed-frequency qualification was introduced.

All 36 single-model cases per backend loaded on the requested backend. Five local bundles supplied ten independently extracted A2 snapshots; the other two models were the core LSTM and A1 Standard reference models.

At 64 frames, median per-model p50 processing speedup (C++ time / Rust time):

| Group | Models | Speedup | Per-model range |
|---|---:|---:|---:|
| LSTM reference | 1 | 1.27× | 1.27–1.27× |
| WaveNet A1 Standard | 1 | 3.35× | 3.35–3.35× |
| A2 compact snapshots | 5 | 1.17× | 1.17–1.18× |
| A2 full snapshots | 5 | 3.70× | 3.61–3.74× |

The full-chain run included one or two LSTM blocks, the extracted Deluxe Reverb full A2 snapshot and an 8,192-sample synthetic cabinet. All six cases per backend produced finite output. At 64 frames:

- 1 LSTM + A2 full amp + cabinet: mean 133.90 → 58.70 µs, p99.9 150.87 → 84.15 µs
- 2 LSTM + A2 full amp + cabinet: mean 144.33 → 66.38 µs, p99.9 166.69 → 86.88 µs

The separate container-fallback run reported C++ for both tiers. The mixed parametric-pedal/amp/cab run reported a C++ pedal and Rust amp. These are compatibility checks, not claims of Rust acceleration for parametric or container models.

Evidence: [environment](../benchmark-results/nam-rust-host-20261124/environment.json), [comparison CSV](../benchmark-results/nam-rust-host-20261124/comparison.csv), [C++ raw CSV](../benchmark-results/nam-rust-host-20261124/cpp.csv), [Rust raw CSV](../benchmark-results/nam-rust-host-20261124/rust.csv), [C++ chain](../benchmark-results/nam-rust-host-20261124/chain-cpp.csv), [Rust chain](../benchmark-results/nam-rust-host-20261124/chain-rust.csv), [tests](../benchmark-results/nam-rust-host-20261124/ctest.log), and [resident-model parity](../benchmark-results/nam-rust-host-20261124/resident-parity.log).

These host measurements motivated the physical Pi comparison below. Host timings alone do not establish a speedup on NEON, Pi latency, live stability, production bundle coverage, or a benefit from switching languages by itself.

## Raspberry Pi 4 measurements — 24 November 2026

The physical Pi confirms a useful gain for the larger WaveNet models. The
improvement remains when the C++ reference uses `-O3`. This supports adding a
selective backend, with container/tier dispatch still needed before the normal
bundled model files can benefit.

Hardware was the user's Pi 4 Model B Rev 1.5, nominal 1 GB RAM, Buildroot
2025.02.15, AArch64 Linux 6.18.37-v8, and 1.5 GHz performance governor. GCC
13.4.0's configured CPU is Cortex-A72. One build used the SDK's default `-O2`;
a second appended `-O3 -DNDEBUG` (the last optimization option wins). Rust
1.100.0 used opt-level 3, thin LTO, one codegen unit and Cortex-A72 tuning.
The Rust archive was the same for both builds. No fast-math option was added.

The tests ran from a dedicated `/tmp` directory, with a temporary copy of the
single-precision FFTW 3.3.10 shared library required by the current full engine.
No dependency was installed into the device root filesystem. Both backend
choices used the same executable for each compiler variant. Timing ran on
CPU 2, FIFO priority 60, with successful memory locking, at 48 kHz and 32/64/128
frames, after 500 warm-up blocks and for 10,000 measured blocks per case.
There was no CPU isolation configured. The audio service was stopped under
an independent 15-minute restore guard for each pass; the manager stayed up.
Sampled frequency remained 1.5 GHz; recorded temperatures reached 52.6°C.

There were 1,686,000 measured blocks across both passes, including full chains
and the short fallback checks. This was accelerated offline DSP work, not a
live candidate audio soak or a count of ALSA XRUNs.

At **64 frames**, grouped median per-model p50 processing times were:

| Model group | Models | C++ SDK `-O2` | C++ `-O3` | Rust / `-O3` wrapper | Speedup over C++ `-O3` |
|---|---:|---:|---:|---:|---:|
| Full A2 snapshots | 5 | 453.30 µs | 456.76 µs | 206.96 µs | **2.20×** |
| A1 Standard reference | 1 | 895.82 µs | 872.95 µs | 479.15 µs | **1.82×** |
| Compact A2 snapshots | 5 | 105.76 µs | 99.94 µs | 89.96 µs | **1.11×** |
| Small LSTM reference, 1×3 | 1 | 29.96 µs | 30.20 µs | 29.02 µs | **1.04×** |

The speedup column is the median of per-model ratios, rather than a ratio
of the grouped timing medians. Full A2 ratios ranged from 2.19× to 2.22×;
compact A2 ratios ranged from 1.09× to 1.20×. The LSTM result covers the small
reference model and should not be generalized to larger LSTM networks.

For **one LSTM → full A2 amp → 8,192-sample synthetic cabinet**, at the device's
usual **128-frame** quantum, the matched `-O3` full-engine comparison was:

| Measurement | C++ | Rust |
|---|---:|---:|
| Mean processing time | 1,034.80 µs | 562.96 µs |
| p99.9 processing time | 1,139.37 µs | 633.50 µs |
| Mean share of the 2,666.67 µs deadline | 38.81% | 21.11% |
| p99.9 share of deadline | 42.73% | 23.76% |

That is about **46% less mean DSP time** for this chain. The variant with two
LSTM blocks plus that amp/cab measured 1,102.79 → 623.31 µs mean and
1,203.87 → 699.78 µs p99.9. These are measured chains; they do not establish
how many arbitrary NAM or parametric models will fit in a live rig.

Both compiler variants passed numerical, calibration, reset, chunking and
healthy-path allocation/free checks on the reference models and all ten
local snapshot tiers. The largest reported absolute output difference was
2.28×10⁻⁶. All timed full-chain outputs were finite. Neither Rust timing run,
nor the C++ `-O3` run, had an observed deadline miss. The C++ `-O2` microbenchmark
had one miss in the A1 Standard 32-frame case. These finite samples do not
guarantee live stability.

The container checks reported C++ for both tiers. The mixed parametric-pedal
and snapshot-amp checks reported a C++ pedal and Rust amp, as intended. The
five normal local model files are containers: the measurements above use
independently extracted child snapshots, not an already accelerated container
implementation. Parametric and tiered playback must keep its existing path
until the corresponding integration has been implemented and validated.

The installed release and binary checksum were verified after restoration;
telemetry reported zero overruns, gaps, nonfinite blocks, block mismatches and
bypass. The first restoration inherited the benchmark's temporary library
path. A final clean service restart removed that environment setting, and
`final-restoration.txt` records the correction. The executed helper scripts
are retained as evidence; the `*-clean-env.sh` copies correct that behavior
for reruns. The temporary remote benchmark directory and its restore helpers
were removed after collection.

Evidence and reproduction:

- [Grouped and per-model data](../benchmark-results/nam-rust-pi4-20261124/summary.json)
  and [paired comparison CSV](../benchmark-results/nam-rust-pi4-20261124/comparison.csv).
- [C++ SDK baseline](../benchmark-results/nam-rust-pi4-20261124/cpp.csv),
  [C++ -O3](../benchmark-results/nam-rust-pi4-20261124/cpp-o3.csv),
  [Rust with -O3 wrapper](../benchmark-results/nam-rust-pi4-20261124/rust-o3.csv),
  [C++ chain](../benchmark-results/nam-rust-pi4-20261124/chain-cpp-o3.csv), and
  [Rust chain](../benchmark-results/nam-rust-pi4-20261124/chain-rust-o3.csv).
- [Numerical/heap checks](../benchmark-results/nam-rust-pi4-20261124/resident-parity-o3.csv),
  [source hashes](../benchmark-results/nam-rust-pi4-20261124/source-sha256.txt),
  [binary hashes](../benchmark-results/nam-rust-pi4-20261124/binary-sha256-o3.txt),
  [compiler target](../benchmark-results/nam-rust-pi4-20261124/compiler-target.txt),
  [final restoration](../benchmark-results/nam-rust-pi4-20261124/final-restoration.txt),
  and [clean service verification](../benchmark-results/nam-rust-pi4-20261124/final-check.txt).
- [Analysis script](../benchmark-results/nam-rust-pi4-20261124/analyze.py) rebuilds
  the comparison CSV, JSON and HTML from the frozen raw results.

Before production use, add and validate ordinary snapshot-container dispatch,
provide a reproducible Rust toolchain in release builds and complete the
remaining parametric/live qualification gates. Latched Rust fault telemetry
now propagates through the routing engines; it is separate from nonfinite blocks.
Desktop plugin packaging and non-Linux bridge support remain unvalidated.
The experimental backend stays opt-in and C++ stays the default.
