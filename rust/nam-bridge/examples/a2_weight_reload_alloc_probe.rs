//! Off-thread diagnostic: public A2 loading is not a callback weight-update API.
use neural_amp_modeler_rs::models::a2::{WaveNetA2, params::A2_KERNEL_SIZES};
use std::alloc::{GlobalAlloc, Layout, System};
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering::Relaxed};

struct Counter;
static AUDIT: AtomicBool = AtomicBool::new(false);
static ALLOCS: AtomicUsize = AtomicUsize::new(0);
static FREES: AtomicUsize = AtomicUsize::new(0);

unsafe impl GlobalAlloc for Counter {
    unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
        if AUDIT.load(Relaxed) {
            ALLOCS.fetch_add(1, Relaxed);
        }
        unsafe { System.alloc(layout) }
    }
    unsafe fn alloc_zeroed(&self, layout: Layout) -> *mut u8 {
        if AUDIT.load(Relaxed) {
            ALLOCS.fetch_add(1, Relaxed);
        }
        unsafe { System.alloc_zeroed(layout) }
    }
    unsafe fn dealloc(&self, pointer: *mut u8, layout: Layout) {
        if AUDIT.load(Relaxed) {
            FREES.fetch_add(1, Relaxed);
        }
        unsafe { System.dealloc(pointer, layout) }
    }
    unsafe fn realloc(&self, pointer: *mut u8, layout: Layout, size: usize) -> *mut u8 {
        if AUDIT.load(Relaxed) {
            ALLOCS.fetch_add(1, Relaxed);
            FREES.fetch_add(1, Relaxed);
        }
        unsafe { System.realloc(pointer, layout, size) }
    }
}

#[global_allocator]
static ALLOCATOR: Counter = Counter;

fn probe<const CH: usize>() {
    let count = CH
        + A2_KERNEL_SIZES
            .iter()
            .map(|k| CH * CH * k + 3 * CH + CH * CH)
            .sum::<usize>()
        + 16 * CH
        + 2;
    let mut weights = vec![0.0f32; count];
    *weights.last_mut().unwrap() = 1.0;
    let mut model = WaveNetA2::<CH>::new().expect("construct A2");
    model
        .set_weights(&weights)
        .expect("initial off-thread load");
    ALLOCS.store(0, Relaxed);
    FREES.store(0, Relaxed);
    AUDIT.store(true, Relaxed);
    let result = model.set_weights(&weights);
    AUDIT.store(false, Relaxed);
    result.expect("reload same shape and weights");
    println!(
        "A2 CH={CH}: allocations={}, frees={}",
        ALLOCS.load(Relaxed),
        FREES.load(Relaxed)
    );
    std::hint::black_box(model);
}

fn main() {
    probe::<3>();
    probe::<8>();
}
