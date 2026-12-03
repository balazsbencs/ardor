# NAM library design and implementation plan

**Decision for review.** Preserve real capture-pack folders and give the pedal an ordered Favorites list. Extend both the browser Manager's Assets view and its preset editor. The [interactive mockup](../../../mockups/nam-library/index.html) shows those two web states and the touchscreen. It uses a small sample library and shares display state between the mock screens so changes are easy to see.

## Design

| Surface | Interaction |
|---|---|
| Web Manager → Assets → NAM | Show **All models**, **Favorites**, the folder tree, and **Loose files**. The selected folder shows its immediate folders and captures. Search across the whole library by display name, original filename, and folder path. Return the matching capture's folder with each result. Keep the existing file details, usage, upload queue, and TONE3000 entry point. |
| File details | Show the original filename, folder, and presets using the capture. **Display name** edits the name shown in pickers. **Favorite** adds it to the end of the ordered list. In Favorites, provide keyboard-operable **Move up** and **Move down** actions. Show create, move, and physical rename only when the device supports them. |
| Web Manager → Edit → NAM model | Open a searchable model chooser with Favorites and folder browsing. Mark the current selection even when it is outside Favorites. Selecting a model updates the existing draft and follows its current audition and Save flow. The chooser works for regular NAM blocks, supported split-rig positions, and Dual Amp sides. |
| Pedal touchscreen | In Add Block → NAM and from the model field of an existing NAM block, open Favorites first. If there are no eligible favorites, open Browse Folders. Show the short name, pack, and a clear current-model marker. Use large rows, preserve scroll and folder position while a preview is pending, and give nested folders a visible back action. Filter by the target slot's compatibility, including Amp/Pedal type where applicable. |
| Live use | Tapping a compatible capture requests an audition in the current draft. Highlight the confirmed change when preparation succeeds. Undo restores the previous draft and tone through the existing preview path. A failed load keeps the previous tone and reports the failure. Save uses the existing preset save flow. Footswitches recall saved rigs using their current mappings. |

Keep redundant display names distinguishable by showing the enclosing folder, then the original filename when both names and folders match. For an empty library, the web view offers upload and the pedal directs the player to Manager. For a preset with a missing capture, keep the missing value visible and allow choosing a replacement. A model that exists but cannot run stays visible with its reason in Assets. The player can browse its folder even when Favorites contains zero compatible models.

## Data and compatibility

- **Asset identity.** Keep the preset's canonical data-root-relative string, for example `models/Dumble ODS #102/lead.nam`. Model API IDs become paths relative to `models/`, so existing top-level IDs stay identical. Preserve the active preset schema and the original embedded NAM metadata.
- **Library metadata.** Store a small versioned JSON index on the pedal, for example `models/.ardor-library.json`, with display names keyed by model path and a flat ordered list of favorite paths. Missing index means filenames and an empty Favorites list. Use atomic writes and a revision for concurrent Manager edits. Match metadata against current files, ignoring absent paths in pickers. Warn in Manager if the index cannot be read, and preserve it for recovery. Use the same metadata on LAN, hosted Manager, and the offline touchscreen.
- **Folders and import.** Recursively list regular NAM files below `models/`; ignore AppleDouble, hidden paths, and symlinks. Keep paths canonical and root-confined end to end. Preserve names with spaces, apostrophes, and Unicode as long as they satisfy the path contract. Browser folder selection uses relative paths from a directory input. Use directory drag and drop where available, with the folder picker as the fallback. Review the destination and resolve collisions by full relative path. Keep file upload and TONE3000 installs working at the root; expose the selected folder as a destination for regular and folder uploads.
- **Storage and restore.** Archive nested models and the versioned index with the preset data. Continue accepting existing flat backups. Validate relative entry names and index paths and verify the restored library before swapping staged data into place. Keep existing capture bytes and preset paths in place on upgrade.

## Implementation sequence

### 1. Recursive catalog and round-trip storage

1. Define common path fixtures covering spaces, punctuation, Unicode, duplicate basenames, deep folders, mixed-case extensions, hidden entries, and boundary cases. Use them across the Go store, HTTP handlers, C++ catalog and backup validation. Coordinate scan ordering and path representation across both surfaces.
2. Update the Go [asset store](../../../services/managerd/internal/assets/assets.go), [LAN server](../../../services/managerd/internal/server/server.go) and [cloud agent](../../../services/managerd/internal/cloudagent/assets.go) for nested model listing and writes. Verify route encoding across the [hosted control plane](../../../services/controlplane/internal/server/server.go) and both TypeScript transports. Prefer an explicit relative-path field for operations if encoded separators do not survive the full routing path. Add feature negotiation so the web UI can fall back to the flat library against older firmware.
3. Extend [backup and restore](../../../services/managerd/internal/backup/backup.go) and verify that both the runtime and preset validator accept the same canonical nested paths. Update the C++ [catalog scan](../../../src/ui/UiModel.cpp) and wire its existing asset refresh notification path. Keep directory traversal and NAM inspection outside the audio callback. Cache metadata for unchanged files and avoid creating all picker rows at once.
4. Verify local import, hosted import, and LAN plus hosted restore with representative folder packs. Confirm old backups, flat preset references, regular uploads, and TONE3000 installs still work.

### 2. Device-owned display names and Favorites

1. Add revisioned read/write operations to the asset API and wire them through both transports. Apply a favorite edit, reorder, or display-name edit to the current index atomically. Return the latest revision on conflict so another tab can refresh. Use the existing asset refresh mechanism to publish changes to the pedal, and preserve the cursor or report a stale selection if the selected asset disappears.
2. Extend [AssetsView](../../../apps/manager/src/assets/AssetsView.tsx), [libraryView](../../../apps/manager/src/assets/libraryView.ts), file details and the upload queue. Add tree navigation, search, folder import and collision preview, short names, and ordered Favorites. Keep the active preset draft when navigating between Edit and Assets. Apply the existing responsive Manager patterns so folder navigation and Actions remain usable on a phone.
3. Replace the NAM-only button strip in the web [FilePicker](../../../apps/manager/src/stage/FilePicker.tsx) with the chooser. Share catalog filtering and display-name resolution with Assets. Preserve existing behavior for IR pickers.

### 3. Pedal picker and audition

1. Add picker state and events in [UiModel](../../../src/ui/UiModel.cpp) and render in the existing [LVGL drawer](../../../src/ui/LvglUiDrawer.cpp) and [parameter UI](../../../src/ui/LvglUiParameters.cpp). Pass the intended target block, lane or side as an explicit picker context. Open on Favorites whenever there are compatible favorites. Keep the master volume and footswitch bindings as they are.
2. For replacement, prepare the chosen model through the current preview mechanism. Preserve the target's block position, surrounding chain, cab selection and compatible settings. Rebuild model-specific controls from the new model schema. Restore the previous edit on cancellation or load failure, and ignore stale completion events. Handle saving and leaving a modified preset with the existing UI.
3. Verify first in the LVGL simulator, then on the Pi touchscreen with the audio engine running. Exercise Add, Replace, left/right selection, undo, failed audition, and a Favorites refresh while the picker is open.

### 4. File moves and physical renames

1. Reuse [preset reference traversal](../../../services/managerd/internal/presets/presets.go#L819) and the Manager draft replication used by the current rename operation. Preflight all destination paths and conflicts, then apply the file move, saved preset rewrites, and Favorites/display-name remap as one recoverable operation. Cover top-level NAM, both Dual Amp fields, nested Dual Rig lanes and both WDW lanes. A folder move uses a component-aware prefix match.
2. Serialize moves against other asset and preset writes. Make rollback or startup recovery explicit for interruption and disk errors. Reconcile open Manager drafts and pedal edits using the old-to-new map before they can save a stale path. If an active draft cannot be reconciled, block the move and explain how to finish the edit. Only publish the catalog refresh once the operation commits.
3. Surface **New folder**, **Move to…**, and physical **Rename file** in Assets. Show affected preset usage and conflict feedback. Allow quick naming and reordering through metadata independently of this phase.

## Acceptance checks

- Import a whole pack with nested folders on LAN and hosted Manager. Find a capture by display name, filename or folder, and distinguish two files sharing a basename.
- Star and reorder three captures in Manager, open the pedal picker offline, and pick a visible favorite in two touch actions from an existing NAM block's model field. Check that long names, reduced contrast, and a folder with 83 entries remain usable on the actual screen.
- Audition a replacement, undo it, then repeat and save. Load the saved preset after reboot. Run a failed audition and check that the prior tone and saved preset remain available. Measure picker open and audition times on the Pi with the reference library and check for added XRUNs.
- Move a capture or pack used by multiple preset types and verify all saved references, active drafts, Favorites, and display names. Interrupt a move during a staged write and verify recovery yields one coherent revision.
- Restore an older flat backup and a nested backup with metadata. Verify that hidden macOS files are excluded, existing IR flows are intact, and footswitch presets still recall as before.

**Suggested release boundary.** Deliver recursive folders and import, display names, ordered Favorites, and both pickers together. Ship physical moves and renames once their cross-preset recovery and active-edit checks pass.
