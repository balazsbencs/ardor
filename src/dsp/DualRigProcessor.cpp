#include "dsp/DualRigProcessor.h"

#include "dsp/RuntimeChain.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>
#include <utility>

#if defined(__linux__)
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <thread>
#endif

namespace ardor {

struct DualRigProcessor::ParallelState {
#if defined(__linux__)
  sem_t jobReady{};
  std::thread worker;
  std::atomic<bool> stopping{false};
  std::atomic<bool> setupComplete{false};
  std::atomic<bool> setupSucceeded{false};
  std::atomic<uint64_t> submitted{0};
  std::atomic<uint64_t> completed{0};
  std::atomic<uint64_t> waitsOverBudget{0};
  std::vector<float> input;
  std::vector<float> output;
  std::size_t frames = 0;
  int requestedCpu = -1;
#endif
};

DualRigProcessor::DualRigProcessor() = default;
DualRigProcessor::~DualRigProcessor()
{
#if defined(__linux__)
  if (parallel_) {
    parallel_->stopping.store(true, std::memory_order_release);
    sem_post(&parallel_->jobReady);
    if (parallel_->worker.joinable()) parallel_->worker.join();
    sem_destroy(&parallel_->jobReady);
  }
#endif
  delete parallel_;
}

bool DualRigProcessor::configure(DualRigLaneConfig left, DualRigLaneConfig right,
                                 NamInputMode inputMode, double sampleRate,
                                 std::size_t blockSize, bool requestParallel,
                                 int workerCpu, std::string& error,
                                 DualRigJoin join)
{
  error.clear();
  if (!left.chain || !right.chain || blockSize == 0
      || !std::isfinite(sampleRate) || sampleRate <= 0.0) {
    error = "dual rig requires two prepared lanes and a valid audio format";
    return false;
  }

  inputMode_ = inputMode;
  sampleRate_ = sampleRate;
  blockSize_ = blockSize;
  left_.chain = std::move(left.chain);
  right_.chain = std::move(right.chain);
  left_.level = std::isfinite(left.level) ? std::max(0.0f, left.level) : 1.0f;
  right_.level = std::isfinite(right.level) ? std::max(0.0f, right.level) : 1.0f;
  left_.polarity = left.polarityInverted ? -1.0f : 1.0f;
  right_.polarity = right.polarityInverted ? -1.0f : 1.0f;
  join_ = join;
  if (join_ == DualRigJoin::MonoSum) {
    const auto leftLatency = left_.chain->latencyFrames();
    const auto rightLatency = right_.chain->latencyFrames();
    latencyFrames_ = std::max(leftLatency, rightLatency);
    left_.alignmentDelay.resize(latencyFrames_ - leftLatency);
    right_.alignmentDelay.resize(latencyFrames_ - rightLatency);
  }
  prepareBlockSize(blockSize_);

#if defined(__linux__)
  if (requestParallel && workerCpu < 0) {
    std::cerr << "Dual Rig parallel processing requires a dedicated worker CPU; "
                 "using sequential processing.\n";
  } else if (requestParallel) {
    constexpr int kWorkerPriority = 69;
    auto state = std::make_unique<ParallelState>();
    state->requestedCpu = workerCpu;
    state->input.assign(blockSize_, 0.0f);
    state->output.assign(blockSize_, 0.0f);
    if (sem_init(&state->jobReady, 0, 0) == 0) {
      ParallelState* raw = state.get();
      raw->worker = std::thread([this, raw]() {
        bool setupSucceeded = true;
        sched_param requested{};
        requested.sched_priority = kWorkerPriority;
        if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &requested) != 0) {
          setupSucceeded = false;
        }
        if (raw->requestedCpu < 0 || raw->requestedCpu >= CPU_SETSIZE) {
          setupSucceeded = false;
        } else {
          cpu_set_t cpus;
          CPU_ZERO(&cpus);
          CPU_SET(raw->requestedCpu, &cpus);
          if (pthread_setaffinity_np(pthread_self(), sizeof(cpus), &cpus) != 0) {
            setupSucceeded = false;
          }
        }
#if defined(__aarch64__)
        uint64_t fpcr = 0;
        asm volatile("mrs %0, fpcr" : "=r"(fpcr));
        fpcr |= (uint64_t{1} << 24);
        asm volatile("msr fpcr, %0" : : "r"(fpcr));
#endif
        raw->setupSucceeded.store(setupSucceeded, std::memory_order_relaxed);
        raw->setupComplete.store(true, std::memory_order_release);

        while (true) {
          while (sem_wait(&raw->jobReady) != 0 && errno == EINTR) {
          }
          if (raw->stopping.load(std::memory_order_acquire)) break;
          const uint64_t generation = raw->submitted.load(std::memory_order_acquire);
          processLaneBlock(right_, true, raw->input.data(), raw->output.data(), raw->frames);
          raw->completed.store(generation, std::memory_order_release);
        }
      });
      while (!raw->setupComplete.load(std::memory_order_acquire)) {
        std::this_thread::yield();
      }
      if (raw->setupSucceeded.load(std::memory_order_relaxed)) {
        parallel_ = state.release();
        std::cerr << "Dual Rig parallel lanes enabled: complete right lane on CPU "
                  << workerCpu << ".\n";
      } else {
        std::cerr << "Dual Rig worker could not acquire requested realtime scheduling/affinity; "
                     "using sequential processing.\n";
        raw->stopping.store(true, std::memory_order_release);
        sem_post(&raw->jobReady);
        raw->worker.join();
        sem_destroy(&raw->jobReady);
      }
    }
  }
#else
  (void)requestParallel;
  (void)workerCpu;
#endif
  return true;
}

void DualRigProcessor::prepareBlockSize(std::size_t frames)
{
  if (frames == 0) return;
  blockSize_ = frames;
  monoInput_.assign(frames, 0.0f);
  left_.firstOutput.assign(frames, 0.0f);
  left_.secondOutput.assign(frames, 0.0f);
  right_.firstOutput.assign(frames, 0.0f);
  right_.secondOutput.assign(frames, 0.0f);
  if (left_.chain) left_.chain->prepareBlockSize(frames);
  if (right_.chain) right_.chain->prepareBlockSize(frames);
#if defined(__linux__)
  if (parallel_) {
    parallel_->input.assign(frames, 0.0f);
    parallel_->output.assign(frames, 0.0f);
  }
#endif
}

void DualRigProcessor::processLaneBlock(Lane& lane, bool takeRightOutput,
                                        const float* input, float* output,
                                        std::size_t frames)
{
  lane.chain->processBlock(input, lane.firstOutput.data(), lane.secondOutput.data(), frames);
  const float* selected = takeRightOutput ? lane.secondOutput.data() : lane.firstOutput.data();
  const float gain = lane.level * lane.polarity;
  if (outputsStereo()) {
    for (std::size_t i = 0; i < frames; ++i) output[i] = selected[i] * gain;
  } else {
    for (std::size_t i = 0; i < frames; ++i) {
      output[i] = (0.5f * lane.firstOutput[i] + 0.5f * lane.secondOutput[i]) * gain;
    }
  }
}

float DualRigProcessor::processLaneSample(Lane& lane, bool takeRightOutput, float input)
{
  const auto result = lane.chain->process({input, input});
  const float contribution = outputsStereo()
    ? (takeRightOutput ? result.right : result.left)
    : 0.5f * result.left + 0.5f * result.right;
  return contribution * lane.level * lane.polarity;
}

float DualRigProcessor::Lane::align(float sample)
{
  if (alignmentDelay.empty()) return sample;
  const float delayed = alignmentDelay[alignmentIndex];
  alignmentDelay[alignmentIndex] = sample;
  alignmentIndex = (alignmentIndex + 1) % alignmentDelay.size();
  return delayed;
}

void DualRigProcessor::joinMonoBlock(float* left, float* right,
                                     const float* rightLane, std::size_t frames)
{
  for (std::size_t i = 0; i < frames; ++i) {
    const float a = left_.align(left[i]);
    const float b = right_.align(rightLane ? rightLane[i] : 0.0f);
    const float mix = 0.5f * a + (rightLane ? 0.5f * b : 0.0f);
    left[i] = right[i] = mix;
  }
}

void DualRigProcessor::processBlock(const float* inputLeft, const float* inputRight,
                                    float* outputLeft, float* outputRight,
                                    std::size_t frames)
{
  if (frames == 0) return;
  if (blockSize_ != frames) prepareBlockSize(frames);
  for (std::size_t i = 0; i < frames; ++i) {
    monoInput_[i] = routeNamInput(inputMode_, inputLeft[i], inputRight[i]);
  }

#if defined(__linux__)
  if (parallel_) {
    const uint64_t submitted = parallel_->submitted.load(std::memory_order_relaxed);
    if (parallel_->completed.load(std::memory_order_acquire) != submitted) {
      // Keep the worker's buffers untouched until its overdue job finishes.
      // A later block can submit work again once completed catches up.
      processLaneBlock(left_, false, monoInput_.data(), outputLeft, frames);
      if (outputsStereo()) std::copy(outputLeft, outputLeft + frames, outputRight);
      else joinMonoBlock(outputLeft, outputRight, nullptr, frames);
      return;
    }
    const uint64_t generation = submitted + 1;
    std::copy(monoInput_.begin(), monoInput_.begin() + static_cast<std::ptrdiff_t>(frames),
              parallel_->input.begin());
    parallel_->frames = frames;
    parallel_->submitted.store(generation, std::memory_order_release);
    sem_post(&parallel_->jobReady);

    const auto blockStart = std::chrono::steady_clock::now();
    processLaneBlock(left_, false, monoInput_.data(), outputLeft, frames);
    const auto deadline = blockStart + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
      std::chrono::duration<double>(static_cast<double>(frames) / sampleRate_));
    unsigned polls = 0;
    while (parallel_->completed.load(std::memory_order_acquire) != generation) {
      if ((++polls & 63U) == 0U && std::chrono::steady_clock::now() >= deadline) break;
    }
    if (parallel_->completed.load(std::memory_order_acquire) != generation) {
      parallel_->waitsOverBudget.fetch_add(1, std::memory_order_relaxed);
      if (outputsStereo()) std::copy(outputLeft, outputLeft + frames, outputRight);
      else joinMonoBlock(outputLeft, outputRight, nullptr, frames);
    } else if (!outputsStereo()) {
      joinMonoBlock(outputLeft, outputRight, parallel_->output.data(), frames);
    } else {
      std::copy(parallel_->output.begin(),
                parallel_->output.begin() + static_cast<std::ptrdiff_t>(frames), outputRight);
    }
    return;
  }
#endif

  processLaneBlock(left_, false, monoInput_.data(), outputLeft, frames);
  processLaneBlock(right_, true, monoInput_.data(), outputRight, frames);
  if (!outputsStereo()) joinMonoBlock(outputLeft, outputRight, outputRight, frames);
}

void DualRigProcessor::process(float inputLeft, float inputRight,
                               float& outputLeft, float& outputRight)
{
  const float mono = routeNamInput(inputMode_, inputLeft, inputRight);
  const float a = processLaneSample(left_, false, mono);
  const float b = processLaneSample(right_, true, mono);
  if (outputsStereo()) {
    outputLeft = a;
    outputRight = b;
  } else {
    outputLeft = outputRight = 0.5f * left_.align(a) + 0.5f * right_.align(b);
  }
}

bool DualRigProcessor::setNamParameter(const std::string& id, const std::string& name, float value)
{
  return (left_.chain && left_.chain->setNamParameter(id, name, value))
    || (right_.chain && right_.chain->setNamParameter(id, name, value));
}

bool DualRigProcessor::setNamBlockParameter(const std::string& id, const std::string& key, float value)
{
  return (left_.chain && left_.chain->setNamBlockParameter(id, key, value))
    || (right_.chain && right_.chain->setNamBlockParameter(id, key, value));
}

bool DualRigProcessor::setDaisyParameter(
  const std::string& id, const std::string& key, float normalized)
{
  return (left_.chain && left_.chain->setDaisyParameter(id, key, normalized))
    || (right_.chain && right_.chain->setDaisyParameter(id, key, normalized));
}

bool DualRigProcessor::setCompressorParameter(
  const std::string& id, const std::string& key, float value)
{
  return (left_.chain && left_.chain->setCompressorParameter(id, key, value))
    || (right_.chain && right_.chain->setCompressorParameter(id, key, value));
}

bool DualRigProcessor::compressorGainReductionDb(const std::string& id, float& outDb) const
{
  return (left_.chain && left_.chain->compressorGainReductionDb(id, outDb))
    || (right_.chain && right_.chain->compressorGainReductionDb(id, outDb));
}

bool DualRigProcessor::setTransientShaperParameter(
  const std::string& id, const std::string& key, float value)
{
  return (left_.chain && left_.chain->setTransientShaperParameter(id, key, value))
    || (right_.chain && right_.chain->setTransientShaperParameter(id, key, value));
}

bool DualRigProcessor::setConsoleEqParameter(
  const std::string& id, const std::string& key, float value)
{
  return (left_.chain && left_.chain->setConsoleEqParameter(id, key, value))
    || (right_.chain && right_.chain->setConsoleEqParameter(id, key, value));
}

bool DualRigProcessor::setNoiseGateParameter(
  const std::string& id, const std::string& key, float value)
{
  return (left_.chain && left_.chain->setNoiseGateParameter(id, key, value))
    || (right_.chain && right_.chain->setNoiseGateParameter(id, key, value));
}

bool DualRigProcessor::setWahParameter(
  const std::string& id, const std::string& key, float value)
{
  return (left_.chain && left_.chain->setWahParameter(id, key, value))
    || (right_.chain && right_.chain->setWahParameter(id, key, value));
}

bool DualRigProcessor::setDistortionParameter(
  const std::string& id, const std::string& key, float value)
{
  return (left_.chain && left_.chain->setDistortionParameter(id, key, value))
    || (right_.chain && right_.chain->setDistortionParameter(id, key, value));
}

bool DualRigProcessor::setParametricEqBand(
  const std::string& id, std::size_t band, const EqBandParams& params)
{
  return (left_.chain && left_.chain->setParametricEqBand(id, band, params))
    || (right_.chain && right_.chain->setParametricEqBand(id, band, params));
}

bool DualRigProcessor::setParametricEqPassFilter(
  const std::string& id, EqPassFilterKind kind, const EqPassFilterParams& params)
{
  return (left_.chain && left_.chain->setParametricEqPassFilter(id, kind, params))
    || (right_.chain && right_.chain->setParametricEqPassFilter(id, kind, params));
}

bool DualRigProcessor::setBlockEnabled(const std::string& id, bool enabled)
{
  return (left_.chain && left_.chain->setBlockEnabled(id, enabled))
    || (right_.chain && right_.chain->setBlockEnabled(id, enabled));
}

bool DualRigProcessor::applySceneTarget(std::size_t lane, std::size_t childIndex,
                                        SceneRuntimeTargetKind kind,
                                        std::uint16_t parameterIndex,
                                        float value) noexcept
{
  if (lane >= 2) return false;
  auto& selected = lane == 0 ? left_ : right_;
  if (!selected.chain) return false;
  SceneRuntimeAddress address;
  address.kind = kind;
  address.topIndex = static_cast<std::uint16_t>(childIndex);
  address.parameterIndex = parameterIndex;
  return selected.chain->applySceneTarget(address, value);
}

void DualRigProcessor::reset()
{
  left_.chain->reset();
  right_.chain->reset();
  for (auto* lane : {&left_, &right_}) {
    std::fill(lane->alignmentDelay.begin(), lane->alignmentDelay.end(), 0.0f);
    lane->alignmentIndex = 0;
  }
}

std::size_t DualRigProcessor::tailFrames() const noexcept
{
  return std::max(left_.chain->tailFrames() + left_.alignmentDelay.size(),
                  right_.chain->tailFrames() + right_.alignmentDelay.size());
}

bool DualRigProcessor::parallelEnabled() const noexcept
{
  return parallel_ != nullptr;
}

uint64_t DualRigProcessor::parallelWaitOverBudgetCount() const noexcept
{
#if defined(__linux__)
  return parallel_ ? parallel_->waitsOverBudget.load(std::memory_order_relaxed) : 0;
#else
  return 0;
#endif
}

uint64_t DualRigProcessor::nonFiniteBlockCount() const noexcept
{
  return (left_.chain ? left_.chain->nonFiniteBlockCount() : 0)
       + (right_.chain ? right_.chain->nonFiniteBlockCount() : 0);
}

std::string DualRigProcessor::firstNonFiniteBlockId() const
{
  if (left_.chain && left_.chain->nonFiniteBlockCount()) return "left/" + left_.chain->firstNonFiniteBlockId();
  if (right_.chain && right_.chain->nonFiniteBlockCount()) return "right/" + right_.chain->firstNonFiniteBlockId();
  return {};
}

uint64_t DualRigProcessor::backendFaultCount() const noexcept { return (left_.chain ? left_.chain->backendFaultCount() : 0)+(right_.chain ? right_.chain->backendFaultCount() : 0); }

} // namespace ardor
