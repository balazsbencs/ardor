#include "dsp/NamProcessor.h"
#include "dsp/DenormalGuard.h"
#include "preset/NamMetadata.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <vector>
#include <sched.h>
#include <unistd.h>
namespace {
struct Control { std::string name; float lo,hi,restored; bool discrete; };
}
int main(int argc,char** argv) try {
  std::string path,backend="cpp",mode="stationary";
  int frames=128,warmup=500,iterations=10000,cpu=2; float tier=1;
  for(int i=1;i<argc;++i) {
    const std::string arg=argv[i];
    auto value=[&](){if(i+1>=argc) throw std::runtime_error("missing option value"); return std::string(argv[++i]);};
    if(arg=="--backend") backend=value(); else if(arg=="--mode") mode=value();
    else if(arg=="--frames") frames=std::stoi(value()); else if(arg=="--warmup") warmup=std::stoi(value());
    else if(arg=="--iterations") iterations=std::stoi(value()); else if(arg=="--cpu") cpu=std::stoi(value());
    else if(arg=="--tier") tier=std::stof(value()); else if(path.empty()) path=arg; else throw std::runtime_error("unknown argument");
  }
  if(path.empty() || (backend!="cpp" && backend!="rust") || frames<1 || frames>4096 || warmup<0 || iterations<1
      || (mode!="stationary" && mode!="automation" && mode!="changed" && mode!="repeated")) throw std::runtime_error("invalid benchmark arguments");
  if(cpu>=0) { if(cpu>=CPU_SETSIZE) throw std::runtime_error("CPU index too large"); cpu_set_t set; CPU_ZERO(&set); CPU_SET(cpu,&set); if(sched_setaffinity(0,sizeof(set),&set)!=0) throw std::runtime_error("cannot pin CPU"); }
  const ardor::ScopedDenormalGuard denormals;
  std::ifstream file(path); const auto document=nlohmann::json::parse(file);
  const auto specs=ardor::namParameterSpecs(document); std::vector<Control> controls;
  nlohmann::json restore=nlohmann::json::object();
  for(const auto& spec:specs) {
    Control c{spec.at("name"),spec.at("min"),spec.at("max"),0,spec.value("type",std::string{})=="switch"};
    c.restored=c.lo+0.8f*(c.hi-c.lo); if(c.discrete) c.restored=std::round(c.restored);
    restore[c.name]=c.restored; controls.push_back(std::move(c));
  }
  if(controls.empty()) throw std::runtime_error("parametric model required");
  ardor::NamProcessor processor(backend=="rust" ? ardor::NamBackend::Rust : ardor::NamBackend::Cpp);
  if(!processor.loadDocument(document,48000,frames,tier,std::nullopt,restore)) throw std::runtime_error("model load failed");
  if(backend=="rust" && processor.backend()!=ardor::NamBackend::Rust) throw std::runtime_error("Rust model fell back to C++");
  std::vector<float> input(frames),output(frames); std::vector<double> times(iterations);
  for(int i=0;i<frames;++i) input[i]=0.2f*std::sin(float(i)*0.137f)+0.03f*std::sin(float(i)*0.311f);
  auto commit=[&](int block) {
    if(mode=="stationary" || (mode=="automation" && block%16!=0)) return;
    for(const auto& c:controls) {
      float target=mode=="repeated" ? c.restored : ((block/(mode=="automation" ? 16 : 1))%2 ? c.hi : c.lo);
      if(c.discrete) target=std::round(target);
      if(!processor.setParameterTarget(c.name,target)) throw std::runtime_error("invalid timed control target");
    }
  };
  for(int i=0;i<warmup;++i) { commit(i); processor.processBlock(input.data(),output.data(),frames); }
  double checksum=0; size_t misses=0;
  const double budget=double(frames)*1e6/48000.0;
  for(int i=0;i<iterations;++i) {
    const auto start=std::chrono::steady_clock::now();
    commit(i+warmup); processor.processBlock(input.data(),output.data(),frames);
    const auto end=std::chrono::steady_clock::now();
    times[i]=std::chrono::duration<double,std::micro>(end-start).count(); misses+=times[i]>budget;
    checksum+=output[i%output.size()];
  }
  if(processor.backendFaulted() || !std::isfinite(checksum)) throw std::runtime_error("backend fault during timing");
  std::sort(times.begin(),times.end());
  const auto percentile=[&](double p){return times[std::min(times.size()-1,size_t(std::ceil(p*times.size()))-1)];};
  size_t virtualPages=0,residentPages=0;
  { std::ifstream statm("/proc/self/statm"); statm>>virtualPages>>residentPages; }
  const auto rssKb=residentPages*static_cast<size_t>(sysconf(_SC_PAGESIZE))/1024;
  nlohmann::json result{{"requested_backend",backend},{"actual_backend",processor.backend()==ardor::NamBackend::Rust ? "rust" : "cpp"},
    {"architecture",document.at("architecture")},{"frames",frames},{"controls",controls.size()},{"mode",mode},{"tier",tier},
    {"iterations",iterations},{"warmup",warmup},{"cpu",cpu},{"mean_us",std::accumulate(times.begin(),times.end(),0.0)/times.size()},
    {"p99_us",percentile(.99)},{"p999_us",percentile(.999)},{"max_us",times.back()},{"deadline_misses",misses},
    {"process_rss_kb",rssKb},{"checksum",checksum}};
  std::cout<<result.dump()<<'\n'; return 0;
} catch(const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
