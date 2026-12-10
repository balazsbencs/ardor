# Local Manager live preview

Live Preview auditions supported edits to the active preset while the Manager
keeps its ordinary draft and undo history. Use the toggle in the editor action
bar. Save checkpoints the audible draft. Stop preview restores the targets
captured when the session began, or at its most recent successful checkpoint.

## Transport and ownership

The browser connects to `/api/runtime/preview` over a local WebSocket. The
existing local-origin policy applies even with authentication disabled. The
first message is `{"type":"authenticate","token":"optional local session token"}`.
Device-hosted browsers may use their existing session cookie. Tokens are carried
inside the connection, avoiding credentials in URL logs.

Managerd bridges bounded JSON messages to `runtime/preview.sock`, a Unix stream
socket owned by the pedal. The IPC uses one compact JSON object per line, capped
at 256 KiB. Each browser waits for one engine response before sending another
operation. The engine admits one connected Manager at a time. Socket reads,
validation, model metadata reads, and setter dispatch run on the management
thread. They never run in the audio callback.

The engine assigns an opaque activation identity whenever the prepared engine
changes. A preview also has its own random session identity. Every operation
after acquisition is checked against both identities. A reconnect acquires a
fresh session. The Manager preserves the draft and leaves preview off.

The client sends a heartbeat every second. The engine restores an abandoned
preview after five seconds without a complete request. Explicit Stop and detected
disconnects restore on the next management tick. Pedal edits, MIDI/expression
activity, scene recall, engine replacement, audio loss, and incompatible runtime
states interrupt the session.

MIDI and expression targets already audible when acquisition begins are captured
for restoration. A draft value equal to its authored baseline leaves that
controller target intact. Changing it explicitly overrides it for the preview.
New controller activity takes precedence and interrupts preview.

## Protocol

Every request has a `requestId`. Responses echo it. An unsolicited `ended`
message carries an interruption reason when the connection can deliver it.

| Request type | Fields | Successful response |
| --- | --- | --- |
| `hello` | `requestId` | `ready` with activation, bank, slot, revision, scene, and blocker |
| `begin` | Activation, bank, slot, stored revision | `started` with session ID and supported control paths/ranges |
| `update` | Activation, session, increasing sequence, complete preset document | `applied` with sequence |
| `heartbeat` | Activation and session | `alive` |
| `checkpoint` | Activation, session, last applied sequence, saved revision | `checkpointed` |
| `stop` | Activation and session | `stopped` |

Updates use complete draft snapshots so undo, redo, and reset share the same
path. The engine normalizes admitted sparse defaults and validates all
differences from the authored baseline before invoking setters. Unknown changes,
out-of-range values, and structural edits are rejected. The Manager then stops
preview and explains that Save and Load is required.

An identical repeated update is idempotent. Older sequence numbers and sequences
reused with different requests are rejected. Sequence values are restricted to
JavaScript's safe integer range.

An acknowledgement confirms publication of parameter targets. DSP smoothing may
still be approaching the requested value. The Manager coalesces changes over
40 ms, keeps one update in flight, and displays the sending state until the
corresponding acknowledgement.

## Supported changes

- Preset input/output gain, using the existing engine gain smoothing.
- Numeric controls admitted by the scene parameter registry on prepared blocks,
  including eligible delay/reverb/modulation, dynamics, distortion, wah, console
  EQ, stereo, IR reverb, and cabinet controls.
- Learned NAM controls exposed by the selected model, with model-defined bounds.
- Numeric parametric EQ band frequency, Q, and gain, and pass-filter frequency/Q.
- Existing numeric scene target values with the same target addresses.

Dual Rig and WDW child blocks use the engine's existing parameter dispatch.
Editing another scene changes its draft values without changing the currently
audible scene.

Block bypass, effect mode changes, assets, routing, WDW lane mix, scene target
creation/removal, scene trim, and unsupported controls require Save and Load.
These are rejected before the batch is published. Only the preset name is
admitted as descriptive metadata.

## Save and recovery

Save pauses preview updates and flushes the submitted draft before writing the
preset through the existing revision-checked API. Checkpoint then reloads the
stored document, verifies its revision and normalized contents against the last
accepted draft, and publishes any changed prepared scene bank. It adopts the
new authored and audible baselines without activating a replacement engine.

A save conflict leaves the draft intact. If persistence succeeds but checkpoint
fails, the Manager reports that the preset was saved and offers the normal load
path. The engine restores the previous baseline when that preview ends. After
process restart, the normal saved-preset activation path recovers the persisted
version.

The active runtime status exposes `activationId`, `liveParameterPreview`, and
`previewActive`. Managerd reports `storedRevisionMatches: false` while a preview
is active. The Manager uses preview acknowledgements to label an audible draft
separately from a saved live preset.

The hosted cloud transport has no preview method or cloud operation for opening
this local WebSocket.

## Verification

The runtime smoke test covers audible gain updates, duplicate/stale identities,
invalid drafts, restoration, saved checkpoints, lease expiry, scene-owned
parameters, and restoration of existing controller targets. Daemon tests cover
Origin/authentication checks, response forwarding, and disconnect propagation.
Manager tests cover coalescing, undo, save flushing, checkpointing, interruptions,
and preset navigation.

Hardware qualification should measure control-to-target latency under continuous
dragging, audio callback gaps, and audible transitions on each admitted processor
family. The initial LAN goal is a 95th-percentile control-to-target latency below
100 ms. Virtual ALSA checks verify the complete software path.
