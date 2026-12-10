#include "dsp/NamProcessor.h"
#include "dsp/DenormalGuard.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

#ifdef ARDOR_AUDIT_C_ALLOCATIONS
namespace { thread_local bool auditHeap=false; thread_local size_t heapCalls=0; }
extern "C" {
void* __real_malloc(size_t);
void* __real_calloc(size_t,size_t);
void* __real_realloc(void*,size_t);
void __real_free(void*);
void* __real_aligned_alloc(size_t,size_t);
int __real_posix_memalign(void**,size_t,size_t);
void* __wrap_malloc(size_t n) { if(auditHeap) ++heapCalls; return __real_malloc(n); }
void* __wrap_calloc(size_t a,size_t b) { if(auditHeap) ++heapCalls; return __real_calloc(a,b); }
void* __wrap_realloc(void* p,size_t n) { if(auditHeap) ++heapCalls; return __real_realloc(p,n); }
void __wrap_free(void* p) { if(auditHeap && p) ++heapCalls; __real_free(p); }
void* __wrap_aligned_alloc(size_t a,size_t n) { if(auditHeap) ++heapCalls; return __real_aligned_alloc(a,n); }
int __wrap_posix_memalign(void** p,size_t a,size_t n) { if(auditHeap) ++heapCalls; return __real_posix_memalign(p,a,n); }
}
#endif

namespace {
void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
nlohmann::json read(const std::string& path) { std::ifstream stream(path); return nlohmann::json::parse(stream); }
void compare(const nlohmann::json& document, int frames) {
  ardor::NamProcessor cpp(ardor::NamBackend::Cpp), rust(ardor::NamBackend::Rust), samples(ardor::NamBackend::Rust);
  require(cpp.loadDocument(document, 48000, frames), "C++ fixture load failed");
  require(rust.loadDocument(document, 48000, frames), "Rust fixture load failed");
  require(rust.backend() == ardor::NamBackend::Rust, "fixture unexpectedly fell back to C++");
  require(samples.loadDocument(document, 48000, frames), "sample fixture load failed");
  // Longer than the prepared quantum exercises NamProcessor's chunk adapter.
  std::vector<float> input(frames * 3 + 7), a(input.size()), b(input.size());
  double error = 0, power = 0;
  float maximumError = 0;
  for (int block = 0; block < 40; ++block) {
    for (size_t i = 0; i < input.size(); ++i) {
      const auto t = static_cast<float>(block * input.size() + i);
      input[i] = block < 2 ? 0.0f : .2f * std::sin(t * .137f) + .03f * std::sin(t * .311f);
    }
    cpp.processBlock(input.data(), a.data(), input.size());
    rust.processBlock(input.data(), b.data(), input.size());
    for (size_t i = 0; i < input.size(); ++i) {
      require(std::isfinite(b[i]), "nonfinite Rust output");
      const double delta = static_cast<double>(a[i]) - b[i];
      error += delta * delta; power += static_cast<double>(a[i]) * a[i];
      maximumError = std::max(maximumError, static_cast<float>(std::abs(delta)));
      require(std::abs(samples.process(input[i]) - b[i]) < 2e-5f, "Rust block/sample mismatch");
    }
  }
  const double esr = error / std::max(power, 1e-30);
  std::cout << "frames=" << frames << " ESR=" << esr << " max_error=" << maximumError << '\n';
  require(esr < 1e-8 && maximumError < 2e-4f, "C++/Rust numerical parity failed");
  // Cheap reset preserves the pinned C++ behavior, including LSTM history.
  cpp.reset(); rust.reset(); samples.reset();
  cpp.processBlock(input.data(), a.data(), input.size());
  rust.processBlock(input.data(), b.data(), input.size());
  for (size_t i=0; i<input.size(); ++i) {
    require(std::abs(a[i]-b[i]) < 2e-4f, "C++/Rust reset parity failed");
    require(std::abs(samples.process(input[i])-b[i]) < 2e-5f, "Rust reset/block mismatch");
  }
#ifdef ARDOR_AUDIT_C_ALLOCATIONS
  heapCalls=0; auditHeap=true;
  for (int i=0; i<20; ++i) {
    rust.reset();
    rust.processBlock(input.data(), b.data(), input.size());
  }
  auditHeap=false;
  require(heapCalls==0, "Rust processing/reset allocated or freed memory");
#endif
  rust.clear(); require(!rust.loaded(), "clear kept Rust loaded");
}
}
int main(int argc, char** argv) try {
  const ardor::ScopedDenormalGuard guard;
  require(ardor::NamProcessor::rustBackendAvailable(), "Rust backend not compiled");
  const std::string core = ARDOR_NAM_CORE_DIR;
  std::vector<nlohmann::json> models;
  if (argc > 1) {
    for (int i=1; i<argc; ++i) models.push_back(read(argv[i]));
  } else {
    for (const auto* name : {"lstm.nam", "wavenet_a1_standard.nam"})
      models.push_back(read(core + "/example_models/" + name));
    const auto a2 = read(core + "/example_models/A2.nam");
    for (const auto& tier : a2.at("config").at("submodels")) models.push_back(tier.at("model"));
  }
  for (auto& document : models) {
    for (int frames : {32,64,128}) compare(document, frames);
    // Calibration remains owned by NamProcessor for either inference engine.
    document["metadata"]["input_level_dbu"] = 12.0;
    ardor::NamProcessor scaled(ardor::NamBackend::Rust), manual(ardor::NamBackend::Rust);
    require(scaled.loadDocument(document,48000,64,1,5.9794001f), "calibration load failed");
    require(manual.loadDocument(document,48000,64), "manual load failed");
    require(std::abs(scaled.inputCalibrationGain()-.5f)<1e-6f, "calibration gain changed");
    for (int i=0;i<100;++i) require(std::abs(scaled.process(.1f)-manual.process(.05f))<1e-5f, "calibration applied incorrectly");
  }
  ardor::NamProcessor fallback(ardor::NamBackend::Rust);
  require(fallback.loadDocument(read(std::string(ARDOR_SOURCE_DIR)+"/assets/nam/Ardor-Parametric-Overdrive-Demo.nam"),48000,64), "concat Rust load failed");
  require(fallback.backend()==ardor::NamBackend::Rust, "concat model should use Rust");
  // Snapshot SlimmableContainers (e.g. Tone3000 A2 Nano+Full captures) run on Rust at every tier.
  const auto a2Container = read(core + "/example_models/A2.nam");
  for (float tier : {0.0f, 1.0f}) {
    ardor::NamProcessor cpp(ardor::NamBackend::Cpp), rust(ardor::NamBackend::Rust);
    require(cpp.loadDocument(a2Container, 48000, 128, tier), "C++ A2 container load failed");
    require(rust.loadDocument(a2Container, 48000, 128, tier), "Rust A2 container load failed");
    require(rust.backend() == ardor::NamBackend::Rust, "A2 SlimmableContainer should use Rust");
    std::vector<float> input(256), a(256), b(256);
    double error = 0, power = 0;
    for (int block = 0; block < 20; ++block) {
      for (size_t i = 0; i < input.size(); ++i)
        input[i] = 0.2f * std::sin(static_cast<float>(block * input.size() + i) * 0.137f);
      cpp.processBlock(input.data(), a.data(), input.size());
      rust.processBlock(input.data(), b.data(), input.size());
      for (size_t i = 0; i < input.size(); ++i) {
        const double d = static_cast<double>(a[i]) - b[i];
        error += d * d; power += static_cast<double>(a[i]) * a[i];
      }
    }
    require(error / std::max(power, 1e-30) < 1e-8, "A2 SlimmableContainer parity failed");
  }
  require(fallback.loadDocument(read(core+"/example_models/slimmable_container.nam"),48000,64), "tiered container load failed");
  require(fallback.backend()==ardor::NamBackend::Rust, "tiered WaveNet/LSTM container should use Rust");
  auto wrongRate=models.front(); wrongRate["sample_rate"]=44100;
  require(!fallback.loadDocument(wrongRate,48000,64) && !fallback.loaded(), "sample rate mismatch accepted");
  require(!fallback.loadDocument(nlohmann::json::object(),48000,64) && !fallback.loaded(), "malformed reload retained model");
  ardor::NamProcessor::setDefaultBackend(ardor::NamBackend::Rust);
  ardor::NamProcessor selected;
  require(selected.loadDocument(models.front(),48000,64) && selected.backend()==ardor::NamBackend::Rust, "default selection failed");
  ardor::NamProcessor::setDefaultBackend(ardor::NamBackend::Cpp);
  std::cout << "NAM backend compatibility passed\n";
  return 0;
} catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
