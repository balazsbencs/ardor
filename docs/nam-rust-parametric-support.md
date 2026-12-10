# Parametric NAM support: feasibility and adoption contract

Upstream architecture proposal:
[fabiohl/NeuralAmpModeler-rs#8](https://github.com/fabiohl/NeuralAmpModeler-rs/issues/8),
published 25 November 2026. The [submitted body](upstream/nam-rs-parametric-proposal.md)
and [publication record](upstream/nam-rs-parametric-proposal.json) are retained locally.
The proposal requests agreement on reusable APIs versus native extension-format
support before implementation PRs.

Parametric support is required for adoption. A snapshot-only Rust backend, a
frozen-knob export, or a parametric file silently processed by C++ does not
satisfy this requirement. The earlier Pi measurements establish potential in
the inference kernels; they do not establish performance for learned controls.

The original feasibility assessment below refers to upstream 4.0.0 commit
`7de6fe17ea7238d8905d7c918214fcbf77cc3328`. Its native-loading and off-thread
`set_weights` findings remain historical evidence. The first parametric
qualification used the combined APIs at fork commit
[`d4fe53328c4c6f06a9a24f84c72b857a5423c32d`](https://github.com/balazsbencs/NeuralAmpModeler-rs/tree/d4fe53328c4c6f06a9a24f84c72b857a5423c32d).
The experimental bridge now pins upstream at
[`c412eaa`](https://github.com/fabiohl/NeuralAmpModeler-rs/commit/c412eaaaa7bfb989b32a2660719526a53eb13d5d).

## Runtime update implementation progress (25 November 2026)

[Upstream PR #9](https://github.com/fabiohl/NeuralAmpModeler-rs/pull/9)
adds allocation-free, state-preserving weight updates for canonical static A2
and dense dynamic A2 arrays, including multichannel heads and atomic cascades. The dynamic path covers the small
noncanonical HyperWaveNet fixture, differing bottlenecks, arbitrary loaded
kernels/dilations, gating/blending and multichannel coefficient packing. Shared
preflight/packing refreshes every active generic/specialized representation;
unsupported topologies and invalid streams fail before mutation.

The [development probe](../benchmark-results/nam-rust-hyper-updates-20261125/README.md)
uses the existing C++ hypernetwork to regenerate full/low-rank deltas while Rust
performs inference. Across 200 varied blocks with moving Gain/Mode targets,
maximum absolute error against the C++ HyperWaveNet was about 2.02e-7. The Rust
update/inference regions made no observed heap calls; repeated targets skipped
installation. This does not audit the C++ generator or qualify the full adapter.

A second development case exercises full/low-rank live updates across two
arrays, normal loader dispatch, intermediate head seeding and temporal
convolution. Maximum sample error was about 5.59e-9, with zero observed Rust
heap calls. Cascade updates preflight every array before writing any of them;
model-level head scale is explicit and separate from array streams.

[Independent FiLM PR #10](https://github.com/fabiohl/NeuralAmpModeler-rs/pull/10)
adds cached final gamma/beta overrides, atomic activation-pre updates across
static/dynamic models and cascades, and resuming the loaded condition projection.
The [FiLM development probe](../benchmark-results/nam-rust-film-updates-20261125/README.md)
checks widths 3–9, 100 ms smoothing, restored controls, live targets, variable
blocks and a midstream reset. The largest sample error against C++ was below
1e-6; Rust modulation/inference/reset/DC regions made zero observed heap calls.
The normal loader currently routes the converted FiLM envelopes to dynamic A2,
so the old snapshot speedup does not establish this path's Pi performance.

## Ardor adapter implementation (25 November 2026)

The complete host paths now retain Ardor's C++ controllers and run their inner
networks through Rust. Concat uses prepared raw planar pointers (including the
25-plane fixture). FiLM computes final gamma/beta once per chunk with the
existing smoother and DC blocker. HyperWaveNet retains the existing generator,
low-rank/full updates and unchanged-target optimization, installing weights
through PR #9. Conditioned prewarm and cheap resets preserve each family's
existing behavior. Parametric containers prepare all children and retain tier,
control and gain semantics. A tree is reported as Rust only if every leaf uses
Rust inference; otherwise construction falls back entirely to C++.

`pedal-nam-rust-parametric-smoke` passes on the host and physical Pi: trainer
outputs, actual backend dispatch, restored/non-default controls, moving targets,
switches, tier changes, 32/64/128 frames and allocation/free audits covering C++
controllers as well as Rust. Host trainer references additionally use partial
13-frame chunks. Fault injection confirms fail-closed output, a latch retained
through reset, clearing on reload and separate engine fault telemetry.
Snapshot smoke and the C++-only trainer/HyperWaveNet regressions also pass.
The combined upstream branch passes 348 A2 tests and four heap audits.

Still unsupported: generic A1 HyperWaveNet runtime updates and grouped/projected
weight updates. A valid A1 HyperWaveNet explicitly falls back and reports C++.
Ordinary snapshot SlimmableContainers are outside this parametric adapter.
Rust remains opt-in and the production default remains C++. Both upstream PRs
have merged. Review follow-up
in PR #9 (`5ce612f`) moves runtime weight layout validation into model loading.
PR #10 (`312cfb8`) clears FiLM scratch on resume so grouped projections recover
their original output. The Pi results below use the earlier combined pin.

Pi moving-control benchmarks and muted live checks are recorded separately in
[the qualification evidence](../benchmark-results/nam-rust-parametric-pi4-20261125/README.md).
All 240 Pi runs completed. At 128 frames with every-block target changes,
ConcatLSTM used about 19% less mean time and full-tier FiLM about 41% less.
Other tested parametric cases were slower. The A1 switch case missed every
measured Rust deadline at all three sizes and all four control modes; C++ had
zero misses throughout the matrix. Three 20-second Rust NAM/cabinet live
sweeps passed, but these do not cover simultaneous parametric pedal/amp blocks
or live tier changes. The installed C++ service was restored and temporary
files removed. **The performance gate does not pass for general adoption.**

Later Pi profiling identified the switch fixture's dynamic A2 convolution and
the 24-control fixture's input mixin as separate costs. A local candidate with
both ARM64 patches recorded zero misses in the 60,000-block follow-up matrix,
and the live 24-control pedal → FiLM amp → cabinet chain passed both prepared
tier changes. The heavier switch chain still overran with the full amp tier.
See the [combined candidate results](../benchmark-results/nam-rust-pi4-combined-20261125/README.md).

A finite fixture suite does not establish universal layout support or production
realtime stability. The required-work section below describes the original gap;
the adapters above implement it for the supported scope.

## What the executable probe establishes

The [probe](../rust/nam-bridge/examples/parametric_api_probe.rs) runs against
the pinned dependency with a scoped Rust allocator counter. Its
[recorded output](../benchmark-results/nam-rust-parametric-feasibility-20261124/api-probe.json)
contains these results:

- All 16 supplied model records, including container parents and child tiers,
  fail native Rust loading. They comprise six ConcatWaveNet records, five
  ParametricWaveNet records, three containers, one ConcatLSTM and one
  HyperWaveNet. Some fail version validation before architecture dispatch;
  this is a format-contract mismatch, not a claim that the underlying neural
  network cannot be executed in Rust.
- Translating only the seven concat inner networks to canonical WaveNet/LSTM
  envelopes loads all seven. The probe changes the model envelope/version and
  derives the audio-plus-controls input geometry; it preserves the weights.
  This establishes an adapter route. It does **not** validate learned-control
  behavior, smoothing, conditioned prewarm, reset or C++ numerical parity.
- All seven converted inner networks produce finite output with zero observed
  heap allocations/frees through `process_raw`. They include the 24-control
  fixture, which requires 25 input channels including audio.
- The convenient `process_multichannel` helper allocates and frees two pointer
  vectors on that 25-input fixture. Its documented stack path covers at most
  16 channels. A bridge must use the raw/preallocated route rather than assume
  the convenient API is allocation-free for every supported control count.
- Calling the public static A2 `set_weights` with the **same** weights performs
  395 allocations and 395 deallocations for each of the three- and eight-channel
  probes. That API is an off-thread loader, unsuitable for HyperWaveNet's live
  updates. The sampled continuation output was identical to an uninterrupted
  control model in both probes: this experiment does not demonstrate history
  reset. Allocation is already sufficient to reject this callback update path.

The source agrees with the measurements: the
[multichannel helper](https://github.com/fabiohl/NeuralAmpModeler-rs/blob/7de6fe17ea7238d8905d7c918214fcbf77cc3328/src/models/mod.rs)
builds pointer vectors above its stack limit, while
[static A2 weight loading](https://github.com/fabiohl/NeuralAmpModeler-rs/blob/7de6fe17ea7238d8905d7c918214fcbf77cc3328/src/models/a2/model/set_weights.rs)
allocates replacement buffers and layers. These are integration constraints,
not upstream bugs: their respective API contracts permit these behaviors.

## Preserve each conditioning contract

| Family | Ardor behavior that must be preserved | Integration route |
|---|---|---|
| ConcatWaveNet / ConcatLSTM | Continuous controls encoded to [-1, 1] and ramped over 200 ms; switches encoded one-hot and stepped immediately; reset snaps to committed controls | Keep the C++ ConcatConditioner/ConcatModel, replace only the inner network with a multichannel Rust DSP adapter |
| ParametricWaveNet / FiLM schema 1 | Widths 3–9; up to 16 continuous controls; 100 ms block-aware one-pole smoothing; per-layer gamma/beta before activation; skip head; stateful DC blocker | Preserve or factor the C++ conditioning/DC state, add a Rust inference path that accepts prepared per-layer modulation without allocating or rebuilding the model |
| HyperWaveNet | Encoded controls drive the existing hypernetwork; low-rank/full delta targets; weights committed at the next block; unchanged targets do not regenerate weights; no added smoothing | Keep the C++ hypernetwork and add validated in-place Rust weight updates, preserving all temporal state and preallocated layouts |
| Parametric containers | Per-tier thresholds and controls, all-tier preparation, restored targets, tier activation prewarm, parent/child loudness behavior | Keep the existing parametric container contract while allowing children to use the new inference adapter; test whole files and tier transitions |

The source contracts are in
[ConcatConditioner](../src/namparam/concat_conditioner.h),
[ConcatModel](../src/namparam/concat_model.h),
[ParamRamp](../src/namparam/param_ramp.h),
[FiLM](../src/namparam/film_wavenet.cpp),
[HyperWaveNet](../src/namparam/wavenet/hyperwavenet.cpp),
[Hypernetwork](../src/namparam/hypernet.cpp), and
[the parametric container](../src/namparam/parametric_container.cpp).
Current schema/range/control-count validation remains owned by
[NamMetadata](../src/preset/NamMetadata.h).

The C++ host/control layer can remain C++; the requirement is working learned
controls with actual Rust inference, not rewriting the manager, presets or
control encoders in Rust.

## Required engine and adapter work

1. **Multichannel inner-DSP boundary.** The current bridge rejects non-mono
   networks. Expose a separately validated inner-network path for encoded
   control channels while keeping the public NAM block mono. Prepare pointer
   or interleaved storage off-thread. Check engine geometry/staging limits
   rather than silently dropping planes. Reuse the existing C++ concat
   conditioner instead of implementing a second encoder/ramp.

2. **Conditioned preparation and reset.** The snapshot bridge currently
   prewarms during creation and reports no prewarm samples through its C++
   DSP wrapper. Concat preparation must instead prewarm through the outer
   conditioner with restored control values. Expose the engine's prewarm
   requirements and split construction/preparation from conditioned prewarm.
   Preserve each family's cheap-reset behavior and block-size contract.

3. **Live FiLM modulation.** Native A2 FiLM primitives do not implement Ardor's
   ParametricWaveNet file/control contract. Expose a validated, allocation-free
   block-level modulation update or implement a local parametric inference
   extension using the engine's kernels. Precompute gamma/beta once per host
   processing chunk, preserving the existing smoothing timebase. Avoid an FFI
   call for every layer/sample. Retain the exact skip-head, head scale and
   DC-filter ordering.

   A canonical multichannel-FiLM translation is another candidate, but it
   must be evaluated separately: it may evaluate the control network per
   frame and routes away from the mono static fast paths. The
   [A2 topology detector](https://github.com/fabiohl/NeuralAmpModeler-rs/blob/7de6fe17ea7238d8905d7c918214fcbf77cc3328/src/loader/nam_json/topology/a2.rs)
   requires mono input and condition size one for those paths. Consequently,
   the measured snapshot speedup cannot be assumed for this translation.

4. **Live HyperWaveNet weights.** Add an in-place update API that validates
   the prepared topology and serialized layout and copies/transposes weights
   into existing buffers. It must update every representation used by the
   selected SIMD path, without allocation, free, model replacement or state
   reset. Cover supported generic WaveNets as well as canonical A2; the
   existing HyperWaveNet golden fixture is a small noncanonical WaveNet.
   Preserve the dirty/no-op rule and the existing low-rank/full delta-map
   semantics. Do not call `set_weights` from the audio callback or rebuild a
   snapshot on every control move.

5. **Container composition and diagnostics.** Thread backend selection through
   the existing parametric factory and all children. A Rust-capable outer
   model still implements IParametricControl so the mailbox, saved values and
   UI metadata continue to work. Report the actual inference backend for
   every tier, and connect a latched Rust processing failure to engine fault
   telemetry. A C++ fallback remains a compatibility path, not a successful
   Rust parametric test.

Items 3 and 4 require source-level engine extensions, either upstream changes,
a pinned patch, or a maintained local implementation. The current public
API and a loader-only bridge do not complete this scope. Decide that source
maintenance approach before changing the dependency integration: do not edit
Cargo's downloaded cache or make a release depend on an untracked `/tmp`
checkout.

## Acceptance gates before adoption

The baseline is current C++ behavior and the existing trainer/golden fixtures.
Conversion to a fixed snapshot at selected knob settings does not pass.

1. **Correctness:** compare C++ and Rust inference through the complete
   parametric path at 32/64/128 frames, including both tiers and supported
   FiLM widths. Reuse the trainer/Python references and HyperWaveNet goldens.
   Check startup with non-default restored controls, physical ranges, switch
   encoding, small/partial chunks, metadata calibration, normalization and
   reset. Confirm live controls affect output through Rust inference.
2. **Control behavior:** test stationary controls, repeated identical targets,
   continuous ramps, rapid retargeting, switches, the 24-control fixture and
   tier changes followed by control edits. Preserve 200 ms concat ramps,
   100 ms FiLM smoothing, and unsmoothed block-boundary HyperWaveNet updates.
   Tier activation/prewarm stays on its existing control-thread path.
3. **Real-time behavior:** audit allocation/free/locking for processing,
   mailbox commits, FiLM modulation and HyperWaveNet regeneration/repacking,
   not only a stationary `process()` call. Preserve history and ensure that
   pointer staging does not allocate for large control vectors.
4. **Pi performance:** benchmark identical complete parametric files, tiers,
   targets and input against C++ `-O3`. Measure stationary controls, realistic
   automation and worst-case every-block changes, plus repeated identical
   targets. Include control commits, conditioning and weight updates inside
   the timed DSP path. Report mean, p99.9, misses, load/control-thread tier
   activation cost and memory separately; require actual Rust dispatch.
5. **Live qualification:** test parametric pedal → amp → cabinet chains with
   knob automation, preset restore and tier changes on the Pi. Observe actual
   audio stability and fault telemetry before enabling any production default.

Existing starting points are
[trainer compatibility](../tests/parametric_trainer_compat_smoke.cpp),
[parametric controls/reset](../tests/parametric_nam_smoke.cpp), and
[HyperWaveNet parity and live-update audit](../tests/hyperwavenet_smoke.cpp).
The existing static benchmarks need an automation/event schedule before they
can establish moving-control performance.

## Reproduce the feasibility probe

Use Rust >=1.99 and the NAM-core revision already pinned by CMake. From the
repository root, on the tested x86-64-v3 host:

```sh
RUSTFLAGS='-Crelocation-model=pic -Ctarget-cpu=x86-64-v3' \
  cargo run --release --locked --manifest-path rust/nam-bridge/Cargo.toml \
  --example parametric_api_probe -- "$PWD" /path/to/pinned/NeuralAmpModelerCore
```

The only new dependency is the example's development dependency on serde_json,
already present in the engine's locked graph. The probe adds no runtime code
to the bridge and does not change backend defaults or model processing.
