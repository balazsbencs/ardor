#include "dsp/NamProcessor.h"
#include "dsp/DenormalGuard.h"
#include "dsp/DualAmpProcessor.h"
#include "dsp/RuntimeChain.h"
#include <limits>
#include "preset/NamMetadata.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <new>
#include <stdexcept>
#include <vector>
namespace { thread_local bool auditHeap=false; thread_local size_t heapCalls=0; }
void* operator new(size_t n) { if(auditHeap) ++heapCalls; if(auto* p=std::malloc(std::max<size_t>(n,1))) return p; throw std::bad_alloc(); }
void* operator new[](size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { if(auditHeap && p) ++heapCalls; std::free(p); }
void operator delete[](void* p) noexcept { ::operator delete(p); }
void operator delete(void* p,size_t) noexcept { ::operator delete(p); }
void operator delete[](void* p,size_t) noexcept { ::operator delete(p); }
extern "C" {
void* __real_malloc(size_t); void* __real_calloc(size_t,size_t); void* __real_realloc(void*,size_t); void __real_free(void*);
void* __real_aligned_alloc(size_t,size_t); int __real_posix_memalign(void**,size_t,size_t);
void* __wrap_malloc(size_t n) { if(auditHeap) ++heapCalls; return __real_malloc(n); }
void* __wrap_calloc(size_t a,size_t b) { if(auditHeap) ++heapCalls; return __real_calloc(a,b); }
void* __wrap_realloc(void* p,size_t n) { if(auditHeap) ++heapCalls; return __real_realloc(p,n); }
void __wrap_free(void* p) { if(auditHeap && p) ++heapCalls; __real_free(p); }
void* __wrap_aligned_alloc(size_t a,size_t n) { if(auditHeap) ++heapCalls; return __real_aligned_alloc(a,n); }
int __wrap_posix_memalign(void** p,size_t a,size_t n) { if(auditHeap) ++heapCalls; return __real_posix_memalign(p,a,n); }
}
namespace {
using Json=nlohmann::json;
void require(bool value,const char* message) { if(!value) throw std::runtime_error(message); }
Json read(const std::string& path) { std::ifstream file(path); return Json::parse(file); }
void targets(ardor::NamProcessor& model,const Json& specs,int phase) {
  for(size_t i=0;i<specs.size();++i) {
    const auto& spec=specs[i]; const float lo=spec.at("min"), hi=spec.at("max");
    const float fraction=float((phase+int(i))%11)/10.0f;
    float value=lo+(hi-lo)*fraction;
    if(spec.value("type",std::string{})=="switch") value=std::round(value);
    require(model.setParameterTarget(spec.at("name").get_ref<const std::string&>(),value),"valid control target rejected");
  }
}
void trainerReference(const Json& record,const std::vector<float>& input) {
  for(const auto& test:record.at("cases")) for(int frames:{13,64,128}) {
    ardor::NamProcessor rust(ardor::NamBackend::Rust);
    require(rust.loadDocument(record.at("model"),48000,frames,test.value("slimmable_size",1.0f),std::nullopt,test.at("parameters")),"Rust trainer reference load failed");
    require(rust.backend()==ardor::NamBackend::Rust,"trainer reference used C++ fallback");
    std::vector<float> output(input.size());
    rust.processBlock(input.data(),output.data(),input.size());
    const auto expected=test.at("output").get<std::vector<float>>();
    require(expected.size()==output.size(),"trainer reference length mismatch");
    float error=0;
    for(size_t i=0;i<output.size();++i) {
      require(std::isfinite(output[i]),"Rust trainer output is not finite");
      error=std::max(error,std::fabs(output[i]-expected[i]));
    }
    require(error<5e-5f,"Rust output differs from trainer reference");
  }
}
void compare(const Json& document,int frames) {
  const auto specs=ardor::namParameterSpecs(document);
  Json restore=Json::object();
  for(const auto& spec:specs) {
    float value=spec.at("min").get<float>()+0.8f*(spec.at("max").get<float>()-spec.at("min").get<float>());
    if(spec.value("type",std::string{})=="switch") value=std::round(value);
    restore[spec.at("name").get<std::string>()]=value;
  }
  ardor::NamProcessor cpp(ardor::NamBackend::Cpp),rust(ardor::NamBackend::Rust);
  require(cpp.loadDocument(document,48000,frames,0,std::nullopt,restore),"C++ concat load failed");
  require(rust.loadDocument(document,48000,frames,0,std::nullopt,restore),"Rust concat load failed");
  require(rust.backend()==ardor::NamBackend::Rust,"parametric inference fell back to C++");
  std::vector<float> input(frames*3+7),a(input.size()),b(input.size());
  double error=0,power=0; float maxError=0;
  for(int block=0;block<45;++block) {
    if(block%3==0) { targets(cpp,specs,block); targets(rust,specs,block); }
    if(block==11 || block==29) { cpp.reset(); rust.reset(); }
    if(block==17 || block==34) { const float tier=block==17 ? 1.0f : 0.0f; cpp.setSlimmableSize(tier); rust.setSlimmableSize(tier); }
    for(size_t i=0;i<input.size();++i) input[i]=0.2f*std::sin(float(block*input.size()+i)*0.137f);
    cpp.processBlock(input.data(),a.data(),input.size()); rust.processBlock(input.data(),b.data(),input.size());
    require(!rust.backendFaulted(),"healthy Rust inference latched a fault");
    for(size_t i=0;i<a.size();++i) {
      require(std::isfinite(b[i]),"nonfinite Rust concat output");
      const double d=double(a[i])-b[i]; error+=d*d; power+=double(a[i])*a[i]; maxError=std::max(maxError,float(std::abs(d)));
    }
  }
  const double esr=error/std::max(power,1e-30);
  std::cout << document.at("architecture") << " controls=" << specs.size() << " frames=" << frames << " ESR=" << esr << " max=" << maxError << '\n';
  require(esr<1e-7 && maxError<2e-4f,"live parametric parity failed");
  heapCalls=0; auditHeap=true;
  for(int block=0;block<20;++block) {
    targets(rust,specs,block);
    if(block%5==0) rust.reset();
    rust.processBlock(input.data(),b.data(),input.size());
  }
  auditHeap=false;
  require(heapCalls==0,"concat controls/process/reset allocated or freed");
  auto bad=document;
  if(document.at("architecture")!="SlimmableContainer") {
    bad["weights"].erase(bad["weights"].end()-1);
    require(!rust.loadDocument(bad,48000,frames),"invalid concat weights loaded");
    require(!rust.loaded(),"invalid reload retained a model");
  }
}
}
int main() try {
  const ardor::ScopedDenormalGuard guard;
  require(ardor::NamProcessor::rustBackendAvailable(),"Rust backend missing");
  // Prove that C++ allocation auditing is active before trusting zero counts.
  heapCalls=0; auditHeap=true; auto* probe=new volatile int(42); delete probe; auditHeap=false;
  require(heapCalls>0,"allocation positive control failed");
  const std::string root=ARDOR_SOURCE_DIR;
  std::vector<Json> models{read(root+"/assets/nam/Ardor-Parametric-Overdrive-Demo.nam"),
    read(root+"/tests/fixtures/hyperwavenet/hyperwavenet.nam")};
  for(const auto* file:{"parametric-trainer-a2.json","parametric-trainer-a2-dual.json","parametric-trainer-film.json"}) {
    const auto fixture=read(root+"/tests/fixtures/"+file);
    const auto referenceInput=fixture.at("input").get<std::vector<float>>();
    for(const auto& record:fixture.at("models")) {
      trainerReference(record,referenceInput);
      models.push_back(record.at("model"));
      if(record.at("model").at("architecture")=="SlimmableContainer")
        for(const auto& child:record.at("model").at("config").at("submodels")) models.push_back(child.at("model"));
    }
  }
  for(const auto& model:models) for(int frames:{32,64,128}) compare(model,frames);
  ardor::NamProcessor compatibility(ardor::NamBackend::Rust);
  auto unsupported=read(root+"/tests/fixtures/hyperwavenet/hyperwavenet.nam");
  unsupported["config"]["layers"][0]["activation"]="Tanh";
  require(compatibility.loadDocument(unsupported,48000,64),"A1 HyperWaveNet compatibility load failed");
  require(compatibility.backend()==ardor::NamBackend::Cpp,"unsupported weight layout misreported Rust");
  const auto film=read(root+"/tests/fixtures/parametric-trainer-film.json").at("models")[0].at("model").at("config").at("submodels")[0].at("model");
  ardor::NamProcessor faulted(ardor::NamBackend::Rust);
  require(faulted.loadDocument(film,48000,64),"fault test load failed");
  require(std::isfinite(faulted.process(std::numeric_limits<float>::quiet_NaN())),"failed backend leaked nonfinite audio");
  require(faulted.backendFaulted(),"backend failure was not latched");
  faulted.reset();
  require(faulted.backendFaulted() && faulted.process(0.1f)==0.0f,"reset silently recovered a failed backend");
  require(faulted.loadDocument(film,48000,64) && !faulted.backendFaulted(),"reload did not clear the backend fault");
  ardor::NamProcessor::setDefaultBackend(ardor::NamBackend::Rust);
  ardor::RuntimeChain chain;
  require(chain.addNam(root+"/assets/nam/Ardor-Parametric-Overdrive-Demo.nam",48000,64,"fault-test"),"fault chain load failed");
  ardor::NamProcessor::setDefaultBackend(ardor::NamBackend::Cpp);
  const float badSample=std::numeric_limits<float>::quiet_NaN();
  float left=0,right=0;
  chain.processBlock(&badSample,&left,&right,1);
  require(chain.backendFaultCount()==1 && chain.firstBackendFaultBlockId()=="fault-test","chain backend fault telemetry missing");
  const auto inputFaults=chain.nonFiniteBlockCount();
  const float healthySample=0.1f;
  chain.processBlock(&healthySample,&left,&right,1);
  require(chain.nonFiniteBlockCount()==inputFaults,"latched backend failure inflated nonfinite output counts");
  require(left==healthySample && right==healthySample,"a block with a failed backend must pass its input");
  chain.reset(); require(chain.backendFaultCount()==1,"chain reset cleared a latched backend fault");
  chain.clear(); require(chain.backendFaultCount()==0,"chain clear retained the failed backend");
  ardor::NamProcessor::setDefaultBackend(ardor::NamBackend::Rust);
  ardor::RuntimeChain dual;
  ardor::DualAmpLaneConfig lane;
  lane.modelPath=root+"/assets/nam/Ardor-Parametric-Overdrive-Demo.nam"; lane.impulse={1.0f};
  std::string dualError;
  require(dual.addDualAmp("dual-fault",lane,lane,ardor::NamInputMode::Sum,48000,64,false,-1,dualError),"dual fault chain load failed");
  ardor::NamProcessor::setDefaultBackend(ardor::NamBackend::Cpp);
  dual.processBlock(&badSample,&left,&right,1);
  require(dual.backendFaultCount()==2,"dual amp backend fault telemetry missing");
  dual.processBlock(&healthySample,&left,&right,1);
  require(left==healthySample && right==healthySample,"a dual amp with a failed backend must pass its input");
  std::cout << "Rust parametric adapter parity and heap audit passed\n";
  return 0;
} catch(const std::exception& e) { auditHeap=false; std::cerr<<e.what()<<'\n'; return 1; }
