//! Off-audio-thread feasibility probe for the pinned engine, not a parametric backend.
//! Run with the repository root and NAM-core fixture root as its two arguments.
use neural_amp_modeler_rs::{
    loader::{dispatcher::build_model, nam_json::parse_nam_json},
    models::{NamModel, StaticModel},
};
use serde_json::{Value, json};
use std::{
    alloc::{GlobalAlloc, Layout, System},
    fs,
    path::Path,
    sync::atomic::{AtomicBool, AtomicUsize, Ordering},
};

struct CountingAllocator;
static AUDIT: AtomicBool = AtomicBool::new(false);
static ALLOCS: AtomicUsize = AtomicUsize::new(0);
static FREES: AtomicUsize = AtomicUsize::new(0);

// This single-threaded diagnostic counts only deliberately scoped operations.
unsafe impl GlobalAlloc for CountingAllocator {
    unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
        if AUDIT.load(Ordering::Relaxed) {
            ALLOCS.fetch_add(1, Ordering::Relaxed);
        }
        unsafe { System.alloc(layout) }
    }
    unsafe fn alloc_zeroed(&self, layout: Layout) -> *mut u8 {
        if AUDIT.load(Ordering::Relaxed) {
            ALLOCS.fetch_add(1, Ordering::Relaxed);
        }
        unsafe { System.alloc_zeroed(layout) }
    }
    unsafe fn dealloc(&self, ptr: *mut u8, layout: Layout) {
        if AUDIT.load(Ordering::Relaxed) {
            FREES.fetch_add(1, Ordering::Relaxed);
        }
        unsafe { System.dealloc(ptr, layout) }
    }
    unsafe fn realloc(&self, ptr: *mut u8, layout: Layout, size: usize) -> *mut u8 {
        if AUDIT.load(Ordering::Relaxed) {
            ALLOCS.fetch_add(1, Ordering::Relaxed);
            FREES.fetch_add(1, Ordering::Relaxed);
        }
        unsafe { System.realloc(ptr, layout, size) }
    }
}
#[global_allocator]
static ALLOCATOR: CountingAllocator = CountingAllocator;

fn audit<T>(f: impl FnOnce() -> T) -> (T, Value) {
    ALLOCS.store(0, Ordering::Relaxed);
    FREES.store(0, Ordering::Relaxed);
    AUDIT.store(true, Ordering::Relaxed);
    let result = f();
    AUDIT.store(false, Ordering::Relaxed);
    (
        result,
        json!({"allocations": ALLOCS.load(Ordering::Relaxed), "deallocations": FREES.load(Ordering::Relaxed)}),
    )
}

fn read(path: &Path) -> Value {
    serde_json::from_slice(&fs::read(path).expect("read fixture")).expect("parse fixture")
}

fn build(document: &Value) -> Result<Box<StaticModel>, String> {
    let data = parse_nam_json(&document.to_string()).map_err(|e| e.to_string())?;
    build_model(&data).map_err(|e| e.to_string())
}

fn native_result(document: &Value) -> Value {
    match build(document) {
        Ok(model) => json!({"loads": true, "input_channels": model.num_input_channels()}),
        Err(error) => json!({"loads": false, "error": error}),
    }
}

// Model-shape translation only: the production ConcatConditioner and its control
// contract are NOT replaced or implemented by this diagnostic.
fn concat_inner(document: &Value) -> Value {
    let mut inner = document.clone();
    let params = document["config"]["params"]
        .as_array()
        .expect("concat params");
    let channels = 1 + params
        .iter()
        .map(|p| {
            if p["type"] == "switch" {
                p["enum_names"].as_array().unwrap().len()
            } else {
                1
            }
        })
        .sum::<usize>();
    let lstm = document["architecture"] == "ConcatLSTM";
    inner["version"] = json!("0.7.0");
    inner["architecture"] = json!(if lstm { "LSTM" } else { "WaveNet" });
    let config = inner["config"].as_object_mut().unwrap();
    config.remove("params");
    config.insert("in_channels".into(), json!(channels));
    if lstm {
        config.insert("input_size".into(), json!(channels));
    } else {
        for (index, layer) in config["layers"]
            .as_array_mut()
            .unwrap()
            .iter_mut()
            .enumerate()
        {
            if index == 0 {
                layer["input_size"] = json!(channels);
            }
            layer["condition_size"] = json!(channels);
        }
    }
    inner
}

fn concat_probe(document: &Value) -> Value {
    let inner = concat_inner(document);
    let mut model = match build(&inner) {
        Ok(model) => model,
        Err(error) => return json!({"inner_loads": false, "error": error}),
    };
    let channels = model.num_input_channels();
    let mut planes = vec![vec![0.0f32; 64]; channels];
    let mut channel = 1;
    for param in document["config"]["params"].as_array().unwrap() {
        if param["type"] == "switch" {
            let count = param["enum_names"].as_array().unwrap().len();
            planes[channel + param["default"].as_u64().unwrap() as usize].fill(1.0);
            channel += count;
        } else {
            let low = param["min"].as_f64().unwrap();
            let high = param["max"].as_f64().unwrap();
            planes[channel].fill(
                (2.0 * (param["default"].as_f64().unwrap() - low) / (high - low) - 1.0) as f32,
            );
            channel += 1;
        }
    }
    for (i, sample) in planes[0].iter_mut().enumerate() {
        *sample = (i as f32 * 0.1).sin() * 0.1;
    }
    let inputs: Vec<&[f32]> = planes.iter().map(Vec::as_slice).collect();
    let pointers: Vec<*const f32> = planes.iter().map(|p| p.as_ptr()).collect();
    let mut output = [0.0f32; 64];
    model.set_max_buffer_size(64).expect("prepare inner");
    model.set_prewarm_on_reset(false);
    model.reset(48000, 64).expect("reset inner");
    // Prime first-touch work before measuring the healthy processing paths.
    model
        .process_multichannel(&inputs, &mut [&mut output])
        .expect("prime inner");
    let (result, safe_heap) = audit(|| model.process_multichannel(&inputs, &mut [&mut output]));
    result.expect("safe planar processing");
    let output_pointers = [output.as_mut_ptr()];
    let (_, raw_heap) = audit(|| {
        // SAFETY: Tables match declared geometry; every plane has 64 samples,
        // output is distinct, and the model is prepared for 64 frames.
        unsafe { model.process_raw(pointers.as_ptr(), output_pointers.as_ptr(), 64) };
    });
    assert!(output.iter().all(|v| v.is_finite()));
    assert_eq!(raw_heap["allocations"], 0);
    assert_eq!(raw_heap["deallocations"], 0);
    json!({"inner_loads": true, "input_channels": channels, "safe_planar_heap": safe_heap, "raw_planar_heap": raw_heap,
           "scope": "Topology and heap feasibility only; no live-control, smoothing, prewarm or C++ numerical parity qualification"})
}

fn visit(label: &str, document: &Value, records: &mut Vec<Value>) {
    let kind = document["architecture"].as_str().expect("architecture");
    let mut result =
        json!({"label": label, "architecture": kind, "native": native_result(document)});
    if kind == "ConcatWaveNet" || kind == "ConcatLSTM" {
        result["converted_inner"] = concat_probe(document);
    }
    records.push(result);
    if kind == "SlimmableContainer" {
        for (i, child) in document["config"]["submodels"]
            .as_array()
            .unwrap()
            .iter()
            .enumerate()
        {
            visit(&format!("{label}/tier-{i}"), &child["model"], records);
        }
    }
}

fn weight_reload_probe(document: &Value) -> Value {
    let data = parse_nam_json(&document.to_string()).expect("snapshot parse");
    let mut model = build(document).expect("snapshot model");
    let mut control = build(document).expect("control model");
    for item in [&mut model, &mut control] {
        item.set_max_buffer_size(64).unwrap();
        item.reset(48000, 64).unwrap();
        item.set_prewarm_on_reset(false);
    }
    let mut input = [0.0f32; 64];
    for (i, sample) in input.iter_mut().enumerate() {
        *sample = (i as f32 * 0.137).sin() * 0.2;
    }
    let mut out = [0.0f32; 64];
    let mut reference = [0.0f32; 64];
    for _ in 0..20 {
        model.process(&input, &mut out);
        control.process(&input, &mut reference);
    }
    let (result, heap) = audit(|| match model.as_mut() {
        StaticModel::WavenetA2Full(m) => m.set_weights(&data.weights),
        StaticModel::WavenetA2Lite(m) => m.set_weights(&data.weights),
        _ => panic!("expected canonical static A2 variant"),
    });
    result.expect("reload same weights");
    assert!(heap["allocations"].as_u64().unwrap() > 0);
    model.process(&input, &mut out);
    control.process(&input, &mut reference);
    let delta = out
        .iter()
        .zip(reference)
        .map(|(a, b)| (a - b).abs())
        .fold(0.0f32, f32::max);
    json!({"channels": document["config"]["layers"][0]["channels"], "same_weight_reload_heap": heap,
           "continuation_max_difference": delta, "realtime_weight_update_qualified": false})
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    assert_eq!(
        args.len(),
        3,
        "usage: parametric_api_probe REPO_ROOT NAM_CORE_ROOT"
    );
    // SAFETY: This diagnostic owns its sole processing thread's FP environment.
    unsafe { neural_amp_modeler_rs::math::common::set_daz_ftz() };
    let repo = Path::new(&args[1]);
    let core = Path::new(&args[2]);
    let mut records = Vec::new();
    for file in [
        "parametric-trainer-film.json",
        "parametric-trainer-a2.json",
        "parametric-trainer-a2-dual.json",
    ] {
        let fixture = read(&repo.join("tests/fixtures").join(file));
        for entry in fixture["models"].as_array().unwrap() {
            visit(
                &format!("{file}/{}", entry["label"].as_str().unwrap()),
                &entry["model"],
                &mut records,
            );
        }
    }
    for file in [
        "assets/nam/clone-overdrive.nam",
        "assets/nam/Ardor-Parametric-Overdrive-Demo.nam",
        "tests/fixtures/hyperwavenet/hyperwavenet.nam",
    ] {
        visit(file, &read(&repo.join(file)), &mut records);
    }
    let a2 = read(&core.join("example_models/A2.nam"));
    let reloads: Vec<Value> = a2["config"]["submodels"]
        .as_array()
        .unwrap()
        .iter()
        .map(|v| weight_reload_probe(&v["model"]))
        .collect();
    println!(
        "{}",
        serde_json::to_string_pretty(&json!({
            "engine_commit": "7de6fe17ea7238d8905d7c918214fcbf77cc3328",
            "qualified_parametric_backend": false,
            "models": records, "a2_weight_reload": reloads,
        }))
        .unwrap()
    );
}
