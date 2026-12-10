//! Private C ABI for experimental snapshot and conditioned NAM inference.
//! Handles have one owner; callers serialize access and supply disjoint buffers.
use neural_amp_modeler_rs::{
    loader::{dispatcher::build_model, nam_json::parse_nam_json},
    models::{NamModel, StaticModel},
};
use std::{
    panic::{AssertUnwindSafe, catch_unwind},
    ptr, slice,
};

pub struct Handle {
    model: Box<StaticModel>,
    max_frames: usize,
    input_channels: usize,
    // Prepared serialized layout: array count and optional trailing global scale.
    weight_update: Option<(usize, bool)>,
    preserve_state_on_reset: bool,
    failed: bool,
}

// Never unwind across C++. A failed processing handle stays silent until reload.
fn guard<T>(f: impl FnOnce() -> T) -> Option<T> {
    catch_unwind(AssertUnwindSafe(f)).ok()
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn ardor_nam_rs_create(
    json: *const u8,
    len: usize,
    rate: u32,
    max_frames: usize,
) -> *mut Handle {
    guard(|| {
        if json.is_null() || len == 0 || max_frames == 0 || rate == 0 {
            return None;
        }
        let text = std::str::from_utf8(unsafe { slice::from_raw_parts(json, len) }).ok()?;
        let data = parse_nam_json(text).ok()?;
        if !matches!(data.architecture.as_str(), "WaveNet" | "LSTM") {
            return None;
        }
        let mut model = build_model(&data).ok()?;
        if model.num_input_channels() != 1
            || model.num_output_channels() != 1
            || model.is_slimmable_capable()
        {
            return None;
        }
        model.set_max_buffer_size(max_frames).ok()?;
        model.reset(rate, max_frames).ok()?;
        model.set_prewarm_on_reset(false);
        Some(Box::into_raw(Box::new(Handle {
            model,
            max_frames,
            input_channels: 1,
            weight_update: None,
            // Ardor's pinned C++ LSTM inherits DSP::Reset: with prewarm off,
            // it only sets the block size and preserves recurrent history.
            preserve_state_on_reset: data.architecture == "LSTM",
            failed: false,
        })))
    })
    .flatten()
    .unwrap_or(ptr::null_mut())
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn ardor_nam_rs_destroy(handle: *mut Handle) {
    if !handle.is_null() {
        let _ = guard(|| drop(unsafe { Box::from_raw(handle) }));
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn ardor_nam_rs_process(
    handle: *mut Handle,
    input: *const f32,
    output: *mut f32,
    frames: usize,
) -> bool {
    if handle.is_null() || input.is_null() || output.is_null() {
        return false;
    }
    let handle = unsafe { &mut *handle };
    if handle.failed || frames > handle.max_frames {
        return false;
    }
    let ok = guard(|| {
        handle
            .model
            .process(unsafe { slice::from_raw_parts(input, frames) }, unsafe {
                slice::from_raw_parts_mut(output, frames)
            });
    })
    .is_some();
    handle.failed = !ok;
    ok
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn ardor_nam_rs_reset(handle: *mut Handle) -> bool {
    if handle.is_null() {
        return false;
    }
    let handle = unsafe { &mut *handle };
    if handle.failed {
        return false;
    }
    // Unlike reset(), clear_state() never negotiates/allocates scratch buffers.
    let ok = guard(|| {
        if !handle.preserve_state_on_reset {
            handle.model.clear_state();
        }
    })
    .is_some();
    handle.failed = !ok;
    ok
}

/// Prepared planar inner DSP. Construction does not prewarm unconditioned audio;
/// the C++ outer conditioner owns the subsequent reset/prewarm sequence.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ardor_nam_rs_create_inner(
    json: *const u8,
    len: usize,
    rate: u32,
    max_frames: usize,
    input_channels: usize,
) -> *mut Handle {
    guard(|| {
        if json.is_null()
            || len == 0
            || rate == 0
            || max_frames == 0
            || !(1..=1024).contains(&input_channels)
        {
            return None;
        }
        let text = std::str::from_utf8(unsafe { slice::from_raw_parts(json, len) }).ok()?;
        let data = parse_nam_json(text).ok()?;
        if !matches!(data.architecture.as_str(), "WaveNet" | "LSTM") {
            return None;
        }
        let mut model = build_model(&data).ok()?;
        if model.num_input_channels() != input_channels
            || model.num_output_channels() != 1
            || model.is_slimmable_capable()
        {
            return None;
        }
        model.set_prewarm_on_reset(false);
        model.set_max_buffer_size(max_frames).ok()?;
        model.reset(rate, max_frames).ok()?;
        let count = match model.as_ref() {
            StaticModel::WavenetA2Full(_) => {
                Some(neural_amp_modeler_rs::models::a2::a2_weight_count::<8>())
            }
            StaticModel::WavenetA2Lite(_) => {
                Some(neural_amp_modeler_rs::models::a2::a2_weight_count::<3>())
            }
            StaticModel::WavenetA2Dyn(m) => m.runtime_weight_count().ok(),
            StaticModel::WavenetA2Cascade(m) => m.runtime_weight_count().ok(),
            _ => None,
        };
        let weight_update = count.and_then(|n| {
            if data.weights.len() == n {
                Some((n, false))
            } else if matches!(model.as_ref(), StaticModel::WavenetA2Cascade(_))
                && n.checked_add(1) == Some(data.weights.len())
            {
                Some((n, true))
            } else {
                None
            }
        });
        Some(Box::into_raw(Box::new(Handle {
            model,
            max_frames,
            input_channels,
            weight_update,
            preserve_state_on_reset: data.architecture == "LSTM",
            failed: false,
        })))
    })
    .flatten()
    .unwrap_or(ptr::null_mut())
}

/// Caller supplies exactly the prepared number of nonnull planar inputs, each
/// covering frames samples, and a writable mono output. Calls are serialized.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn ardor_nam_rs_process_planar(
    handle: *mut Handle,
    input: *const *const f32,
    input_channels: usize,
    output: *mut f32,
    frames: usize,
) -> bool {
    if handle.is_null() || input.is_null() || output.is_null() {
        return false;
    }
    let handle = unsafe { &mut *handle };
    if handle.failed {
        return false;
    }
    if frames > handle.max_frames || input_channels != handle.input_channels {
        handle.failed = true;
        return false;
    }
    let inputs = unsafe { slice::from_raw_parts(input, input_channels) };
    if inputs.iter().any(|p| p.is_null()) {
        handle.failed = true;
        return false;
    }
    let outputs = [output];
    let ok = guard(|| {
        // SAFETY: the C++ conditioner provides one prepared plane per input;
        // every plane and output covers frames, within the prepared bound.
        unsafe {
            handle
                .model
                .process_raw(inputs.as_ptr(), outputs.as_ptr(), frames);
        }
    })
    .is_some();
    handle.failed = !ok;
    ok
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn ardor_nam_rs_can_update_weights(handle: *const Handle) -> bool {
    !handle.is_null() && unsafe { (*handle).weight_update.is_some() }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn ardor_nam_rs_update_weights(
    handle: *mut Handle,
    weights: *const f32,
    len: usize,
) -> bool {
    if handle.is_null() {
        return false;
    }
    let h = unsafe { &mut *handle };
    if h.failed {
        return false;
    }
    let Some((count, extra_scale)) = h.weight_update else {
        h.failed = true;
        return false;
    };
    if weights.is_null() || len != count + usize::from(extra_scale) {
        h.failed = true;
        return false;
    }
    let weights = unsafe { slice::from_raw_parts(weights, len) };
    let ok = guard(|| match h.model.as_mut() {
        StaticModel::WavenetA2Full(m) => m.update_weights(weights).is_ok(),
        StaticModel::WavenetA2Lite(m) => m.update_weights(weights).is_ok(),
        StaticModel::WavenetA2Dyn(m) => m.update_weights(weights).is_ok(),
        StaticModel::WavenetA2Cascade(m) => {
            let scale = if extra_scale {
                weights[count]
            } else {
                m.head_scale
            };
            m.update_weights(&weights[..count], scale).is_ok()
        }
        _ => false,
    })
    .unwrap_or(false);
    h.failed = !ok;
    ok
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn ardor_nam_rs_modulation_size(handle: *const Handle) -> usize {
    if handle.is_null() {
        return 0;
    }
    match unsafe { (*handle).model.as_ref() } {
        StaticModel::WavenetA2Full(m) => m.activation_modulation_size().unwrap_or(0),
        StaticModel::WavenetA2Lite(m) => m.activation_modulation_size().unwrap_or(0),
        StaticModel::WavenetA2Dyn(m) => m.activation_modulation_size().unwrap_or(0),
        StaticModel::WavenetA2Cascade(m) => m.activation_modulation_size().unwrap_or(0),
        _ => 0,
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn ardor_nam_rs_set_modulation(
    handle: *mut Handle,
    scales: *const f32,
    shifts: *const f32,
    len: usize,
) -> bool {
    if handle.is_null() {
        return false;
    }
    let expected = unsafe { ardor_nam_rs_modulation_size(handle) };
    let h = unsafe { &mut *handle };
    if h.failed {
        return false;
    }
    if expected == 0 || len != expected || scales.is_null() || shifts.is_null() {
        h.failed = true;
        return false;
    }
    let scales = unsafe { slice::from_raw_parts(scales, len) };
    let shifts = unsafe { slice::from_raw_parts(shifts, len) };
    let ok = guard(|| match h.model.as_mut() {
        StaticModel::WavenetA2Full(m) => m.set_activation_modulation(scales, shifts).is_ok(),
        StaticModel::WavenetA2Lite(m) => m.set_activation_modulation(scales, shifts).is_ok(),
        StaticModel::WavenetA2Dyn(m) => m.set_activation_modulation(scales, shifts).is_ok(),
        StaticModel::WavenetA2Cascade(m) => m.set_activation_modulation(scales, shifts).is_ok(),
        _ => false,
    })
    .unwrap_or(false);
    h.failed = !ok;
    ok
}
