cmake_minimum_required(VERSION 3.20)
project(ardor_pedal LANGUAGES C CXX)

if(WIN32)
  # A distributable plugin should not require a separately installed VC runtime.
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  set(CMAKE_C_STANDARD 11)
  add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _USE_MATH_DEFINES UNICODE _UNICODE)
  if(MSVC)
    add_compile_options(/utf-8 /MP2)
  endif()
endif()

set(ARDOR_VERSION "0.0.0" CACHE STRING "Ardor release version")
set(ARDOR_COMMIT "unknown" CACHE STRING "Ardor source commit")

# A single-config generator otherwise leaves CMAKE_BUILD_TYPE empty, which
# produces an unoptimized benchmark/build unless every caller remembers -D.
# Multi-config generators choose their configuration at build time instead.
if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(BUILD_SHARED_LIBS OFF)

set(ARDOR_UI_BACKEND "sdl" CACHE STRING "UI backend: sdl, fbdev, memory (embedded editor), or none")

option(ARDOR_BUILD_CLAP_PLUGIN "Build the full-chain Ardor CLAP plugin" OFF)
option(ARDOR_BUILD_TESTS "Build test, benchmark, and helper executables" ON)
if(ARDOR_BUILD_CLAP_PLUGIN)
  # DSP archives and NAM registration objects become part of a shared module.
  set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()

include(FetchContent)

FetchContent_Declare(
  miniaudio
  GIT_REPOSITORY https://github.com/mackron/miniaudio.git
  # Immutable commit for upstream release 0.11.25.
  GIT_TAG 9634bedb5b5a2ca38c1ee7108a9358a4e233f14d
  SOURCE_SUBDIR cmake-do-not-add
)
FetchContent_MakeAvailable(miniaudio)

FetchContent_Declare(
  NeuralAmpModelerCore
  # Fork of sdatkinson/NeuralAmpModelerCore v0.7.0 (98e6836) with upstream PRs
  # #360 (NEON LSTM), #363 (block-batched gating/blending), #365 (NEON
  # activations/PReLU), #366 (NEON Conv1D), and #369 (fused NEON A2 ch3/ch8).
  GIT_REPOSITORY https://github.com/balazsbencs/NeuralAmpModelerCore.git
  GIT_TAG bedeea5aa5494301dbd8673b4fd8d1048508655b
  GIT_SUBMODULES_RECURSE TRUE
  SOURCE_SUBDIR cmake-do-not-add
)
FetchContent_MakeAvailable(NeuralAmpModelerCore)

if(NOT ARDOR_UI_BACKEND STREQUAL "none")
  if(ARDOR_UI_BACKEND STREQUAL "sdl")
    find_package(SDL2 REQUIRED)
  endif()
  set(CONFIG_LV_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
  set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(CONFIG_LV_USE_THORVG_INTERNAL OFF CACHE BOOL "" FORCE)
  set(LV_BUILD_CONF_PATH "${CMAKE_CURRENT_SOURCE_DIR}/lv_conf.h" CACHE PATH "" FORCE)
  FetchContent_Declare(
    lvgl
    GIT_REPOSITORY https://github.com/lvgl/lvgl.git
    # Immutable commit for upstream release v9.5.0.
    GIT_TAG 85aa60d18b3d5e5588d7b247abf90198f07c8a63
  )
  FetchContent_MakeAvailable(lvgl)
  target_include_directories(lvgl PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
  if(ARDOR_UI_BACKEND STREQUAL "sdl")
    target_include_directories(lvgl PUBLIC ${SDL2_INCLUDE_DIRS})
    target_link_libraries(lvgl PUBLIC ${SDL2_LIBRARIES})
  elseif(ARDOR_UI_BACKEND STREQUAL "fbdev")
    target_compile_definitions(lvgl PUBLIC ARDOR_UI_BACKEND_FBDEV)
  elseif(ARDOR_UI_BACKEND STREQUAL "memory")
    target_compile_definitions(lvgl PUBLIC ARDOR_UI_BACKEND_MEMORY)
  endif()
endif()

file(GLOB NAM_SOURCES
  ${neuralampmodelercore_SOURCE_DIR}/NAM/*.cpp
  ${neuralampmodelercore_SOURCE_DIR}/NAM/*/*.cpp
  ${neuralampmodelercore_SOURCE_DIR}/NAM/*/*/*.cpp
)
# Buildroot supplies -O2 even for Release. NAM's NEON kernels rely on -O3
# unrolling/inlining under ordinary IEEE floating-point rules (no fast-math).
set_property(SOURCE ${NAM_SOURCES} APPEND PROPERTY
  COMPILE_OPTIONS "$<$<AND:$<CONFIG:Release>,$<CXX_COMPILER_ID:GNU,Clang>>:-O3>")

# Ardor-maintained hosted Daisy FX sources. This is a source-only copy; no
# upstream CMake module is included or linked.
set(ARDOR_DAISYFX_HOSTED_DIR src/daisyfx/hosted)
# Buildroot supplies -O2 even for Release. PH-2's nested nonlinear solvers need
# the additional inlining from -O3 to retain Pi audio deadline headroom. Keep
# ordinary IEEE floating-point rules: this does not enable fast-math.
set_property(SOURCE
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/ph2_mode.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/dsp/delay_line_sdram.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/dsp/fdn.cpp
  APPEND PROPERTY
  COMPILE_OPTIONS "$<$<AND:$<CONFIG:Release>,$<CXX_COMPILER_ID:GNU,Clang>>:-O3>")
add_library(ardor_daisyfx_runtime
  ${ARDOR_DAISYFX_HOSTED_DIR}/params/mod_param_set.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/params/mod_param_map.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/params/delay_param_set.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/params/delay_param_map.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/params/reverb_param_set.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/params/reverb_param_map.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/dsp/lfo.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/dsp/delay_line_sdram.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/dsp/tone_filter.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/dsp/fdn.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/dsp/envelope_follower.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/dsp/pitch_shifter.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/dsp/pitch_tracker.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/auto_swell_mode.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/chorus_mode.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/destroyer_mode.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/whammy_mode.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/harmonizer_mode.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/filter_mode.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/ladder_sweep_mode.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/flanger_mode.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/formant_mode.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/pattern_trem_mode.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/phaser_mode.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/ph2_mode.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/poly_octave_mode.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/quadrature_mode.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/rotary_mode.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/vibe_mode.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/vintage_trem_mode.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/dbucket_delay.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/digital_delay.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/dual_delay.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/duck_delay.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/filter_delay.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/lofi_delay.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/pattern_delay.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/swell_delay.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/tape_delay.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/trem_delay.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/bloom_reverb.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/chorale_reverb.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/cloud_reverb.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/hall_reverb.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/magneto_reverb.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/nonlinear_reverb.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/plate_reverb.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/reflections_reverb.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/room_reverb.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/shimmer_reverb.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/spring_reverb.cpp
  ${ARDOR_DAISYFX_HOSTED_DIR}/modes/swell_reverb.cpp
)
target_include_directories(ardor_daisyfx_runtime PUBLIC
  ${ARDOR_DAISYFX_HOSTED_DIR}
  third_party/cycfi-q/include
)
target_compile_features(ardor_daisyfx_runtime PUBLIC cxx_std_20)

# Vendored single-precision PFFFT (permissive BSD-like FFTPACK license) backs
# both RealtimeFft (convolution / fallback) and POG3 spectral processing.
add_subdirectory(third_party/pffft)

add_library(ardor_realtime_fft src/dsp/RealtimeFft.cpp)
target_include_directories(ardor_realtime_fft PUBLIC src)
target_compile_features(ardor_realtime_fft PUBLIC cxx_std_20)
set_property(SOURCE src/dsp/RealtimeFft.cpp APPEND PROPERTY
  COMPILE_OPTIONS "$<$<AND:$<CONFIG:Release>,$<CXX_COMPILER_ID:GNU,Clang>>:-O3>")
target_link_libraries(ardor_realtime_fft PRIVATE ardor_pffft)
find_package(Threads REQUIRED)

add_library(ardor_parallel_stereo src/dsp/ParallelStereoStageExecutor.cpp)
target_include_directories(ardor_parallel_stereo PUBLIC src)
target_compile_features(ardor_parallel_stereo PUBLIC cxx_std_20)
target_link_libraries(ardor_parallel_stereo PUBLIC Threads::Threads)

option(ARDOR_POG3_EXPERIMENTAL_FREEZE "Enable deferred POG3 freeze/gliss DSP for experiments" OFF)

add_library(ardor_pog3
  src/daisyfx/pog3/Pog3Hosted.cpp
  src/daisyfx/pog3/Pog3Parameters.cpp
  src/daisyfx/pog3/Pog3Processor.cpp
  src/daisyfx/pog3/SpectralFreeze.cpp
  src/daisyfx/pog3/Pog3VoiceStages.cpp
  src/daisyfx/pog3/PolyphonicAttack.cpp
  src/daisyfx/pog3/PolyphonicPitchBank.cpp
  src/daisyfx/pog3/SpectralFrameStream.cpp
)
target_include_directories(ardor_pog3 PUBLIC
  src
  ${neuralampmodelercore_SOURCE_DIR}/Dependencies
)
target_compile_features(ardor_pog3 PUBLIC cxx_std_20)
target_compile_definitions(ardor_pog3 PUBLIC ARDOR_POG3_EXPERIMENTAL_FREEZE=$<BOOL:${ARDOR_POG3_EXPERIMENTAL_FREEZE}>)
target_link_libraries(ardor_pog3 PUBLIC ardor_realtime_fft ardor_parallel_stereo PRIVATE ardor_pffft Threads::Threads)

add_library(ardor_daisyfx
  src/daisyfx/DaisyFxCatalog.cpp
  src/daisyfx/DaisyFxProcessor.cpp
)
target_include_directories(ardor_daisyfx PUBLIC
  src
  ${neuralampmodelercore_SOURCE_DIR}/Dependencies
)
target_compile_features(ardor_daisyfx PUBLIC cxx_std_20)
target_link_libraries(ardor_daisyfx PUBLIC ardor_daisyfx_runtime ardor_pog3)

add_library(ardor_dynamics
  src/dynamics/CompressorProcessor.cpp
  src/dynamics/NoiseGateProcessor.cpp
  src/dynamics/TransientShaperProcessor.cpp
)
target_include_directories(ardor_dynamics PUBLIC
  src
  ${neuralampmodelercore_SOURCE_DIR}/Dependencies
)
target_compile_features(ardor_dynamics PUBLIC cxx_std_20)
target_link_libraries(ardor_dynamics PUBLIC ardor_daisyfx)

add_library(ardor_equalizer
  src/equalizer/EqParameters.cpp
  src/equalizer/ParametricEqMath.cpp
)
target_include_directories(ardor_equalizer PUBLIC
  src
  ${neuralampmodelercore_SOURCE_DIR}/Dependencies
)
target_compile_features(ardor_equalizer PUBLIC cxx_std_20)
target_sources(ardor_equalizer PRIVATE
  src/equalizer/ParametricEqProcessor.cpp
  src/equalizer/ConsoleEqProcessor.cpp
  src/equalizer/ConsoleSaturation.cpp
)

add_library(ardor_circuit
  src/circuit/MnaMatrix.cpp
)
target_include_directories(ardor_circuit PUBLIC src)
target_compile_features(ardor_circuit PUBLIC cxx_std_20)

add_library(ardor_wah
  src/wah/WahNetlist.cpp
  src/wah/WahDk.cpp
  src/wah/WahTable.cpp
  src/wah/WahCircuit.cpp
  src/wah/WahProcessor.cpp
)
target_include_directories(ardor_wah PUBLIC
  src
  ${neuralampmodelercore_SOURCE_DIR}/Dependencies
)
target_compile_features(ardor_wah PUBLIC cxx_std_20)
target_link_libraries(ardor_wah PUBLIC ardor_circuit)

add_library(ardor_cheese
  src/cheese/CheeseNetlist.cpp
  src/cheese/CheeseDk.cpp
  src/cheese/CheeseCircuit.cpp
  src/cheese/CheeseProcessor.cpp
)
target_include_directories(ardor_cheese PUBLIC
  src
  ${neuralampmodelercore_SOURCE_DIR}/Dependencies
)
target_compile_features(ardor_cheese PUBLIC cxx_std_20)
# The runtime Newton solve is dominated by small float expressions and expf.
# These flags permit reassociation and reciprocal contraction without assuming
# inputs are finite; CheeseCircuit's explicit non-finite guards therefore stay
# intact. Spectral, convergence and control-grid tests cover the relaxed math.
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(ardor_cheese PRIVATE
    -O3 -fno-math-errno -fno-trapping-math -funsafe-math-optimizations)
endif()
target_link_libraries(ardor_cheese PUBLIC ardor_circuit)

add_library(ardor_rat
  src/rat/RatNetlist.cpp
  src/rat/RatCircuit.cpp
  src/rat/RatProcessor.cpp
)
target_include_directories(ardor_rat PUBLIC
  src
  ${neuralampmodelercore_SOURCE_DIR}/Dependencies
)
target_compile_features(ardor_rat PUBLIC cxx_std_20)

add_library(ardor_tape
  src/tape/TapeHysteresis.cpp
  src/tape/TapeTransport.cpp
  src/tape/TapeProcessor.cpp
)
target_include_directories(ardor_tape PUBLIC
  src
  ${neuralampmodelercore_SOURCE_DIR}/Dependencies
)
target_compile_features(ardor_tape PUBLIC cxx_std_20)
target_link_libraries(ardor_tape PUBLIC ardor_equalizer)

add_library(ardor_looper
  src/looper/LooperController.cpp
  src/looper/RealtimeLooper.cpp
)
target_include_directories(ardor_looper PUBLIC src)
target_compile_features(ardor_looper PUBLIC cxx_std_20)

set_property(SOURCE
  src/dsp/ScheduledConvolver.cpp
  src/dsp/IrConvolver.cpp
  APPEND PROPERTY
  COMPILE_OPTIONS "$<$<AND:$<CONFIG:Release>,$<CXX_COMPILER_ID:GNU,Clang>>:-O3>")

add_library(ardor_dsp OBJECT
  src/dsp/SceneTransition.cpp
  src/dsp/DualAmpProcessor.cpp
  src/dsp/DualRigProcessor.cpp
  src/dsp/StereoWidenerProcessor.cpp
  src/dsp/ScheduledConvolver.cpp
  src/dsp/NonUniformConvolver.cpp
  src/dsp/IrConvolver.cpp
  src/dsp/IrReverbProcessor.cpp
  src/namparam/film_wavenet.cpp
  src/namparam/parametric_container.cpp
  src/namparam/hypernet.cpp
  src/namparam/wavenet/hyperwavenet.cpp
  src/namparam/wavenet/mutable_a2.cpp
  src/namparam/parametric_control.cpp
  src/namparam/concat_lstm.cpp
  src/namparam/wavenet/concat_wavenet.cpp
  src/dsp/NamProcessor.cpp
  src/dsp/PedalEngine.cpp
  src/dsp/ParallelLaneExecutor.cpp
  src/dsp/ParallelLaneMixer.cpp
  src/dsp/WdwPairExecutor.cpp
  src/dsp/WdwRoutingProgram.cpp
  src/dsp/FlexibleRoutingGraph.cpp
  src/dsp/FlexibleRoutingProgram.cpp
  src/dsp/RuntimeChain.cpp
  src/dsp/Tuner.cpp
  ${NAM_SOURCES}
)
target_include_directories(ardor_dsp PUBLIC
  src
  ${neuralampmodelercore_SOURCE_DIR}
  ${neuralampmodelercore_SOURCE_DIR}/Dependencies/eigen
  ${neuralampmodelercore_SOURCE_DIR}/Dependencies/nlohmann
)
target_compile_features(ardor_dsp PUBLIC cxx_std_20)
target_compile_definitions(ardor_dsp PRIVATE NAM_ENABLE_A2_FAST NAM_SAMPLE_FLOAT)
option(ARDOR_ENABLE_RUST_NAM "Build experimental Rust NAM inference backend" OFF)
if(ARDOR_ENABLE_RUST_NAM)
  include(cmake/RustNam.cmake)
endif()
target_link_libraries(ardor_dsp PUBLIC ardor_cheese ardor_daisyfx ardor_dynamics ardor_equalizer ardor_looper ardor_rat ardor_tape ardor_wah ardor_realtime_fft)
# Buildroot defaults to -O2 with -fmath-errno even in Release. Enable -O3 and
# disable errno/trapping checks on all DSP libraries while preserving IEEE
# NaN/Inf semantics so explicit std::isfinite() guards remain intact.
foreach(_dsp_target
  ardor_daisyfx_runtime ardor_realtime_fft ardor_pog3 ardor_daisyfx
  ardor_dynamics ardor_equalizer ardor_wah ardor_rat ardor_tape ardor_looper ardor_dsp)
  target_compile_options(${_dsp_target} PRIVATE
    "$<$<AND:$<CONFIG:Release>,$<CXX_COMPILER_ID:GNU,Clang>>:-O3;-fno-math-errno;-fno-trapping-math>")
endforeach()
if(UNIX AND NOT APPLE)
  target_link_libraries(ardor_dsp PUBLIC stdc++fs)
endif()

add_library(ardor_preset
  src/preset/Preset.cpp
  src/preset/PresetStore.cpp
  src/preset/ChainPlan.cpp
  src/preset/ScenePlan.cpp
  src/preset/DurableFile.cpp
  src/preset/RuntimeCommands.cpp
  src/preset/RuntimeState.cpp
)
target_include_directories(ardor_preset PUBLIC
  src
  ${neuralampmodelercore_SOURCE_DIR}/Dependencies
  ${neuralampmodelercore_SOURCE_DIR}/Dependencies/nlohmann
)
target_compile_features(ardor_preset PUBLIC cxx_std_20)
target_link_libraries(ardor_preset PUBLIC ardor_daisyfx ardor_equalizer)

add_library(ardor_looper_store
  src/looper/LooperStore.cpp
  src/looper/LooperWav.cpp
)
target_include_directories(ardor_looper_store PUBLIC src)
target_compile_features(ardor_looper_store PUBLIC cxx_std_20)
target_link_libraries(ardor_looper_store PUBLIC ardor_looper ardor_preset)

add_library(ardor_ui
  src/ui/GlobalSettings.cpp
  src/ui/UiModel.cpp
  src/ui/ParameterControls.cpp
  src/ui/EqEditorModel.cpp
  src/ui/UiStatusPresentation.cpp
  src/ui/PresetChainStrip.cpp
)
target_include_directories(ardor_ui PUBLIC src)
target_compile_features(ardor_ui PUBLIC cxx_std_20)
target_link_libraries(ardor_ui PUBLIC ardor_preset)

if(NOT ARDOR_UI_BACKEND STREQUAL "none")
  target_sources(ardor_ui PRIVATE
    src/ui/CloudClaimOverlay.cpp
    src/ui/LampBlack.cpp
    src/ui/LvglChainLayout.cpp
    src/ui/LvglUi.cpp
    src/ui/LvglUiChainInteraction.cpp
    src/ui/LvglUiDrag.cpp
    src/ui/LvglUiDrawer.cpp
    src/ui/LvglUiEdit.cpp
    src/ui/LvglUiNavigation.cpp
    src/ui/LvglUiEqRenderer.cpp
    src/ui/LvglUiLooper.cpp
    src/ui/LvglUiParameterRenderer.cpp
    src/ui/LvglUiParameters.cpp
    src/ui/LvglUiPreset.cpp
    src/ui/LvglUiScenes.cpp
    src/ui/LvglUiSettings.cpp
    src/ui/LvglUiStatus.cpp
    src/ui/LvglUiStyle.cpp
    src/ui/LvglUiTuner.cpp
    src/ui/fonts/SairaCondSemibold11.c
    src/ui/fonts/SairaCondMedium18.c
    src/ui/fonts/SairaCondSemibold22.c
    src/ui/fonts/SairaCondSemibold28.c
    src/ui/fonts/SairaCondSemiboldTuner110.c
  )
  file(GLOB ARDOR_LAMP_BLACK_FONTS CONFIGURE_DEPENDS src/ui/fonts/lamp/*.c)
  target_sources(ardor_ui PRIVATE ${ARDOR_LAMP_BLACK_FONTS})
  target_link_libraries(ardor_ui PUBLIC lvgl Threads::Threads)

  if(ARDOR_BUILD_TESTS)
    add_executable(pedal-lvgl-ui-smoke tests/lvgl_ui_smoke.cpp)
    target_link_libraries(pedal-lvgl-ui-smoke PRIVATE ardor_ui)

    add_executable(pedal-ota-ui-regression tests/ota_ui_regression.cpp)
    target_link_libraries(pedal-ota-ui-regression PRIVATE ardor_ui Threads::Threads)

    # Renders every screen to PPM for visual review; not a ctest.
    add_executable(pedal-lvgl-ui-screenshots tests/lvgl_ui_screenshots.cpp)
    target_link_libraries(pedal-lvgl-ui-screenshots PRIVATE ardor_ui)

    add_executable(pedal-cloud-claim-overlay-smoke tests/cloud_claim_overlay_smoke.cpp)
    target_link_libraries(pedal-cloud-claim-overlay-smoke PRIVATE ardor_ui)
  endif()

  if(ARDOR_UI_BACKEND STREQUAL "sdl")
    add_executable(pedal-ui-sim apps/pedal-ui-sim/main.cpp)
    # ardor_dynamics is otherwise DSP-only; the sim links it solely to preview
    # the compressor's static gain law with no real engine/audio behind it.
    target_link_libraries(pedal-ui-sim PRIVATE ardor_ui ardor_dynamics)
  endif()
endif()

add_library(ardor_audio
  src/audio/PreviewSession.cpp
  src/audio/LivePreview.cpp
  src/audio/PreviewPreset.cpp
  src/audio/DeviceLog.cpp
  src/audio/MiniaudioBackend.cpp
  src/audio/EngineLoader.cpp
  src/audio/WdwRoutingBuilder.cpp
  src/audio/PresetActivation.cpp
  src/audio/WavIo.cpp
)
target_include_directories(ardor_audio PUBLIC src ${miniaudio_SOURCE_DIR})
# Keep WAV decoding/encoding enabled while stripping unused FLAC/MP3/engine/node
# graph code out of the mlockall()-pinned pedal binary.
target_compile_definitions(ardor_audio PUBLIC
  MA_NO_FLAC
  MA_NO_MP3
  MA_NO_GENERATION
  MA_NO_ENGINE
  MA_NO_RESOURCE_MANAGER
  MA_NO_NODE_GRAPH
)
target_link_libraries(ardor_audio PUBLIC ardor_dsp ardor_preset)

add_library(ardor_control
  src/control/ControlEvents.cpp
  src/control/Expression.cpp
  src/control/Midi.cpp
)
target_include_directories(ardor_control PUBLIC src)
target_compile_features(ardor_control PUBLIC cxx_std_20)
target_link_libraries(ardor_control PUBLIC ardor_preset)
if(UNIX AND NOT APPLE)
  target_sources(ardor_control PRIVATE
    src/control/LinuxControlIo.cpp
    src/control/LinuxInput.cpp
  )
endif()

add_library(ardor_pedal_runtime
  apps/pedal-poc/DeviceRuntimeHelpers.cpp
  apps/pedal-poc/PedalCli.cpp
  apps/pedal-poc/PresetControlDispatch.cpp
  apps/pedal-poc/SessionStore.cpp
  apps/pedal-poc/EventLog.cpp
  apps/pedal-poc/FaultMonitor.cpp
  apps/pedal-poc/StartupGuard.cpp
)
target_include_directories(ardor_pedal_runtime PUBLIC apps/pedal-poc)
target_compile_features(ardor_pedal_runtime PUBLIC cxx_std_20)
target_link_libraries(ardor_pedal_runtime PUBLIC ardor_audio ardor_dsp ardor_control)

add_executable(pedal-poc
  apps/pedal-poc/main.cpp
  apps/pedal-poc/ManagerUpdateClient.cpp
)
if(ARDOR_UI_BACKEND STREQUAL "fbdev")
  add_executable(ardor-splash apps/ardor-splash/main.cpp)
  target_compile_features(ardor-splash PRIVATE cxx_std_20)
endif()
target_compile_features(pedal-poc PRIVATE cxx_std_20)
target_include_directories(pedal-poc PRIVATE ${miniaudio_SOURCE_DIR})
target_link_libraries(pedal-poc PRIVATE ardor_pedal_runtime ardor_audio ardor_dsp ardor_control ardor_looper_store)
target_compile_definitions(pedal-poc PRIVATE
  ARDOR_VERSION="${ARDOR_VERSION}"
  ARDOR_COMMIT="${ARDOR_COMMIT}"
)
if(NOT ARDOR_UI_BACKEND STREQUAL "none")
  target_link_libraries(pedal-poc PRIVATE ardor_ui)
  target_compile_definitions(pedal-poc PRIVATE ARDOR_HAS_UI)
endif()

if(ARDOR_BUILD_TESTS)
add_executable(wah-table-gen apps/wah-table-gen/main.cpp)
target_link_libraries(wah-table-gen PRIVATE ardor_wah)

# Writes the device's own parameter rendering out as a fixture, so the manager's
# TypeScript mirror of it can be tested for parity instead of drifting.
add_executable(daisy-values-dump apps/daisy-values-dump/main.cpp)
target_link_libraries(daisy-values-dump PRIVATE ardor_daisyfx)

add_executable(audio-probe apps/audio-probe/main.c)
target_include_directories(audio-probe PRIVATE ${miniaudio_SOURCE_DIR})

add_executable(pedal-offline-smoke tests/offline_smoke.cpp)
target_link_libraries(pedal-offline-smoke PRIVATE ardor_dsp ardor_audio)
target_compile_definitions(pedal-offline-smoke PRIVATE
  ARDOR_NAM_EXAMPLE_MODEL="${neuralampmodelercore_SOURCE_DIR}/example_models/lstm.nam"
)

add_executable(pedal-preset-smoke tests/preset_smoke.cpp)
target_link_libraries(pedal-preset-smoke PRIVATE ardor_preset ardor_audio)

add_executable(pedal-scene-plan-smoke tests/scene_plan_smoke.cpp)
target_compile_definitions(pedal-scene-plan-smoke PRIVATE
  ARDOR_SCENE_PARAMETER_RANGES="${CMAKE_CURRENT_SOURCE_DIR}/services/managerd/internal/presets/scene-parameters.json")
target_link_libraries(pedal-scene-plan-smoke PRIVATE ardor_preset)

add_executable(pedal-scene-transition-smoke tests/scene_transition_smoke.cpp)
target_link_libraries(pedal-scene-transition-smoke PRIVATE ardor_dsp)

add_executable(pedal-preset-activation-smoke tests/preset_activation_smoke.cpp)
target_link_libraries(pedal-preset-activation-smoke PRIVATE ardor_audio ardor_ui)

add_executable(pedal-runtime-commands-smoke tests/runtime_commands_smoke.cpp)
target_link_libraries(pedal-runtime-commands-smoke PRIVATE ardor_preset)

add_executable(pedal-cli-dispatch-smoke tests/pedal_cli_dispatch_smoke.cpp)
target_link_libraries(pedal-cli-dispatch-smoke PRIVATE ardor_pedal_runtime)

add_executable(pedal-device-log-smoke tests/device_log_smoke.cpp)
target_link_libraries(pedal-device-log-smoke PRIVATE ardor_audio)

add_executable(pedal-session-store-smoke tests/session_store_smoke.cpp)
target_link_libraries(pedal-session-store-smoke PRIVATE ardor_pedal_runtime)

add_executable(pedal-fault-monitor-smoke tests/fault_monitor_smoke.cpp)
target_link_libraries(pedal-fault-monitor-smoke PRIVATE ardor_pedal_runtime)

add_executable(pedal-startup-guard-smoke tests/startup_guard_smoke.cpp)
target_link_libraries(pedal-startup-guard-smoke PRIVATE ardor_pedal_runtime)

add_executable(pedal-preset-contract-smoke tests/preset_contract_smoke.cpp)
target_link_libraries(pedal-preset-contract-smoke PRIVATE ardor_preset)
target_compile_definitions(pedal-preset-contract-smoke PRIVATE
  ARDOR_PRESET_CONTRACT_CORPUS="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/preset-contract/corpus.json")

add_executable(pedal-daisy-fx-catalog-smoke tests/daisy_fx_catalog_smoke.cpp)
target_link_libraries(pedal-daisy-fx-catalog-smoke PRIVATE ardor_daisyfx)

add_executable(pedal-manager-effect-catalog-smoke tests/manager_effect_catalog_smoke.cpp)
target_link_libraries(pedal-manager-effect-catalog-smoke PRIVATE ardor_daisyfx ardor_equalizer)
target_compile_definitions(pedal-manager-effect-catalog-smoke PRIVATE
  ARDOR_MANAGER_EFFECT_CATALOG="${CMAKE_CURRENT_SOURCE_DIR}/apps/manager/src/effects/catalog.v1.json"
)

add_executable(pedal-daisy-fx-smoke tests/daisy_fx_smoke.cpp)
target_link_libraries(pedal-daisy-fx-smoke PRIVATE ardor_daisyfx)

add_executable(pedal-hosted-dsp-unit tests/hosted_dsp_unit.cpp)
target_link_libraries(pedal-hosted-dsp-unit PRIVATE ardor_daisyfx ardor_equalizer)

add_executable(pedal-daisy-fx-response tests/daisy_fx_response.cpp)
target_link_libraries(pedal-daisy-fx-response PRIVATE ardor_daisyfx)

add_executable(pedal-mod-effect-quality tests/mod_effect_quality.cpp)
target_link_libraries(pedal-mod-effect-quality PRIVATE ardor_daisyfx)

add_executable(pedal-mod-effect-controls tests/mod_effect_controls.cpp)
target_link_libraries(pedal-mod-effect-controls PRIVATE ardor_daisyfx)
add_executable(pedal-ph2-quality tests/ph2_quality.cpp)
target_link_libraries(pedal-ph2-quality PRIVATE ardor_daisyfx)

add_executable(pedal-mod-effect-models tests/mod_effect_models.cpp)
target_link_libraries(pedal-mod-effect-models PRIVATE ardor_daisyfx)

add_executable(pedal-pitch-effect-quality tests/pitch_effect_quality.cpp)
target_link_libraries(pedal-pitch-effect-quality PRIVATE ardor_daisyfx)

add_executable(pedal-pog3-frame-birth-slots tests/pog3_frame_birth_slots.cpp)
target_include_directories(pedal-pog3-frame-birth-slots PRIVATE src)
target_compile_features(pedal-pog3-frame-birth-slots PRIVATE cxx_std_20)

add_executable(pedal-pog3-attack-birth-slots tests/pog3_attack_birth_slots.cpp)
target_include_directories(pedal-pog3-attack-birth-slots PRIVATE src)
target_compile_features(pedal-pog3-attack-birth-slots PRIVATE cxx_std_20)

add_executable(pedal-pog3-controls tests/pog3_controls.cpp)
target_link_libraries(pedal-pog3-controls PRIVATE ardor_pog3)

add_executable(pedal-pog3-quality tests/pog3_quality.cpp)
target_link_libraries(pedal-pog3-quality PRIVATE ardor_pog3 ardor_daisyfx_runtime)

add_executable(pedal-pog3-bench tests/pog3_bench.cpp)
target_link_libraries(pedal-pog3-bench PRIVATE ardor_pog3 ardor_daisyfx_runtime)

# C libraries allocate outside the benchmark's C++ new counter. Verify
# the complete prepared stream through a test-only libc interposer on glibc.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_executable(pedal-pog3-hosted-quality tests/pog3_hosted_quality.cpp)
  target_link_libraries(pedal-pog3-hosted-quality PRIVATE ardor_daisyfx)
  add_test(NAME pedal-pog3-hosted-quality COMMAND pedal-pog3-hosted-quality)
  include(CheckSymbolExists)
  check_symbol_exists(__GLIBC__ "features.h" ARDOR_HAVE_GLIBC)
  if(ARDOR_HAVE_GLIBC)
    add_library(pedal-pog3-malloc-probe SHARED tests/pog3_malloc_probe.c)
    target_compile_features(pedal-pog3-malloc-probe PRIVATE c_std_11)
    target_compile_definitions(pedal-pog3-bench PRIVATE ARDOR_POG3_MALLOC_PROBE)
  endif()
endif()

add_executable(pedal-pog3-pitch-quality tests/pog3_pitch_quality.cpp)
target_link_libraries(pedal-pog3-pitch-quality PRIVATE ardor_pog3)

add_executable(pedal-pog3-attack-quality tests/pog3_attack_quality.cpp)
target_link_libraries(pedal-pog3-attack-quality PRIVATE ardor_pog3)

add_executable(pedal-pog3-voice-stages tests/pog3_voice_stages.cpp)
target_link_libraries(pedal-pog3-voice-stages PRIVATE ardor_pog3)

add_executable(pedal-pog3-expression-quality tests/pog3_expression_quality.cpp)
target_link_libraries(pedal-pog3-expression-quality PRIVATE ardor_pog3)

add_executable(pedal-pog3-freeze-quality tests/pog3_freeze_quality.cpp)
target_link_libraries(pedal-pog3-freeze-quality PRIVATE ardor_pog3)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # Diagnostic strict-delay adapter; does not change production DSP routing.
  add_executable(pedal-pog3-pipeline-quality EXCLUDE_FROM_ALL
    tests/pog3_pipeline_quality.cpp)
  target_link_libraries(pedal-pog3-pipeline-quality PRIVATE ardor_pog3 Threads::Threads)
endif()

add_executable(pedal-harmonizer-quality tests/harmonizer_quality.cpp)
target_link_libraries(pedal-harmonizer-quality PRIVATE ardor_daisyfx)

add_executable(pedal-filter-effect-quality tests/filter_effect_quality.cpp)
target_link_libraries(pedal-filter-effect-quality PRIVATE ardor_daisyfx)

add_executable(pedal-delay-effect-quality tests/delay_effect_quality.cpp)
target_link_libraries(pedal-delay-effect-quality PRIVATE ardor_daisyfx)

add_executable(pedal-reverb-quality tests/reverb_quality.cpp)
target_link_libraries(pedal-reverb-quality PRIVATE ardor_daisyfx)

add_executable(pedal-reverb-feedback-stability tests/reverb_feedback_stability.cpp)
target_link_libraries(pedal-reverb-feedback-stability PRIVATE ardor_daisyfx)

# Analysis tools, not ctests: the quality probe emits measurements/listening
# renders, while the benchmark records target-dependent timing distributions.
add_executable(pedal-delay-quality tests/delay_quality.cpp)
target_link_libraries(pedal-delay-quality PRIVATE ardor_daisyfx)

add_executable(pedal-delay-regression tests/delay_regression.cpp)
target_link_libraries(pedal-delay-regression PRIVATE ardor_daisyfx)

add_executable(pedal-delay-bench tests/delay_bench.cpp)
target_link_libraries(pedal-delay-bench PRIVATE ardor_daisyfx)
target_compile_definitions(pedal-delay-bench PRIVATE
  ARDOR_BUILD_TYPE="${CMAKE_BUILD_TYPE}"
  ARDOR_COMPILER="${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}"
  ARDOR_CXX_FLAGS="${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_RELEASE}"
)

add_executable(pedal-daisy-fx-automation tests/daisy_fx_automation.cpp)
target_link_libraries(pedal-daisy-fx-automation PRIVATE ardor_daisyfx)

add_executable(pedal-wah-netlist-smoke tests/wah_netlist_smoke.cpp)
target_link_libraries(pedal-wah-netlist-smoke PRIVATE ardor_wah)

add_executable(pedal-wah-dk-smoke tests/wah_dk_smoke.cpp)
target_link_libraries(pedal-wah-dk-smoke PRIVATE ardor_wah)

add_executable(pedal-wah-table-smoke tests/wah_table_smoke.cpp)
target_link_libraries(pedal-wah-table-smoke PRIVATE ardor_wah)

add_executable(pedal-wah-circuit-smoke tests/wah_circuit_smoke.cpp)
target_link_libraries(pedal-wah-circuit-smoke PRIVATE ardor_wah)

add_executable(pedal-wah-processor-smoke tests/wah_processor_smoke.cpp)
target_link_libraries(pedal-wah-processor-smoke PRIVATE ardor_dsp)
target_compile_definitions(pedal-wah-processor-smoke PRIVATE ARDOR_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

add_executable(pedal-compressor-smoke tests/compressor_smoke.cpp)
target_link_libraries(pedal-compressor-smoke PRIVATE ardor_dynamics)

add_executable(pedal-noise-gate-smoke tests/noise_gate_smoke.cpp)
target_link_libraries(pedal-noise-gate-smoke PRIVATE ardor_dynamics)

add_executable(pedal-console-eq-smoke tests/console_eq_smoke.cpp)
target_link_libraries(pedal-console-eq-smoke PRIVATE ardor_equalizer)

add_executable(pedal-console-eq-integration-smoke tests/console_eq_integration_smoke.cpp)
target_link_libraries(pedal-console-eq-integration-smoke PRIVATE ardor_audio ardor_dsp ardor_ui)
target_compile_definitions(pedal-console-eq-integration-smoke PRIVATE
  ARDOR_NAM_EXAMPLE_MODEL="${neuralampmodelercore_SOURCE_DIR}/example_models/lstm.nam")
if(UNIX)
  target_link_libraries(pedal-console-eq-integration-smoke PRIVATE pthread)
endif()

add_executable(pedal-parametric-eq-smoke tests/parametric_eq_smoke.cpp)
target_link_libraries(pedal-parametric-eq-smoke PRIVATE ardor_equalizer)

add_executable(pedal-runtime-chain-smoke tests/runtime_chain_smoke.cpp)
target_link_libraries(pedal-runtime-chain-smoke PRIVATE ardor_dsp ardor_daisyfx)

add_executable(pedal-looper-smoke tests/looper_smoke.cpp)
target_link_libraries(pedal-looper-smoke PRIVATE ardor_looper)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_executable(pedal-looper-e2e tests/looper_e2e.cpp)
  target_link_libraries(pedal-looper-e2e PRIVATE ardor_looper ardor_control)
endif()

add_executable(pedal-looper-store-smoke tests/looper_store_smoke.cpp)
target_link_libraries(pedal-looper-store-smoke PRIVATE ardor_looper_store)

# Target-hardware timing probe, not a ctest: it emits processed-stereo looper
# distributions plus a comparison-only dry-mono pre-chain reference.
add_executable(pedal-looper-bench tests/looper_bench.cpp)
target_link_libraries(pedal-looper-bench PRIVATE ardor_looper)
target_compile_definitions(pedal-looper-bench PRIVATE
  ARDOR_BUILD_TYPE="${CMAKE_BUILD_TYPE}"
  ARDOR_COMPILER="${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}"
  ARDOR_CXX_FLAGS="${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_RELEASE}"
)

add_executable(pedal-engine-contract-smoke tests/engine_contract_smoke.cpp)
target_link_libraries(pedal-engine-contract-smoke PRIVATE ardor_dsp)

add_executable(pedal-parallel-lane-executor-smoke tests/parallel_lane_executor_smoke.cpp)
target_link_libraries(pedal-parallel-lane-executor-smoke PRIVATE ardor_dsp)
if(UNIX)
  target_link_libraries(pedal-parallel-lane-executor-smoke PRIVATE pthread)
endif()

add_executable(pedal-parallel-lane-mixer-smoke tests/parallel_lane_mixer_smoke.cpp)
target_link_libraries(pedal-parallel-lane-mixer-smoke PRIVATE ardor_dsp)
if(UNIX)
  target_link_libraries(pedal-parallel-lane-mixer-smoke PRIVATE pthread)
endif()

add_executable(pedal-flexible-routing-graph-smoke tests/flexible_routing_graph_smoke.cpp)
target_link_libraries(pedal-flexible-routing-graph-smoke PRIVATE ardor_dsp)
if(UNIX)
  target_link_libraries(pedal-flexible-routing-graph-smoke PRIVATE pthread)
endif()

add_executable(pedal-flexible-routing-program-smoke tests/flexible_routing_program_smoke.cpp)
target_link_libraries(pedal-flexible-routing-program-smoke PRIVATE ardor_dsp)
if(UNIX)
  target_link_libraries(pedal-flexible-routing-program-smoke PRIVATE pthread)
endif()

add_executable(pedal-flexible-routing-engine-smoke tests/flexible_routing_engine_smoke.cpp)
target_link_libraries(pedal-flexible-routing-engine-smoke PRIVATE ardor_dsp)
if(UNIX)
  target_link_libraries(pedal-flexible-routing-engine-smoke PRIVATE pthread)
endif()

add_executable(pedal-tuner-smoke tests/tuner_smoke.cpp)
target_link_libraries(pedal-tuner-smoke PRIVATE ardor_dsp)

add_executable(pedal-stereo-widener-smoke tests/stereo_widener_smoke.cpp)
target_link_libraries(pedal-stereo-widener-smoke PRIVATE ardor_dsp)
add_test(NAME pedal-stereo-widener-smoke COMMAND pedal-stereo-widener-smoke)

add_executable(pedal-transient-shaper-smoke tests/transient_shaper_smoke.cpp)
target_link_libraries(pedal-transient-shaper-smoke PRIVATE ardor_dsp)
add_test(NAME pedal-transient-shaper-smoke COMMAND pedal-transient-shaper-smoke)

add_executable(pedal-rat-smoke tests/rat_smoke.cpp)
target_link_libraries(pedal-rat-smoke PRIVATE ardor_rat)
add_test(NAME pedal-rat-smoke COMMAND pedal-rat-smoke)

add_executable(pedal-tape-smoke tests/tape_smoke.cpp)
target_link_libraries(pedal-tape-smoke PRIVATE ardor_tape)
add_test(NAME pedal-tape-smoke COMMAND pedal-tape-smoke)

add_executable(pedal-cheese-smoke tests/cheese_smoke.cpp)
target_link_libraries(pedal-cheese-smoke PRIVATE ardor_cheese ardor_daisyfx)
add_test(NAME pedal-cheese-smoke COMMAND pedal-cheese-smoke)

add_executable(pedal-harmonizer-smoke tests/harmonizer_smoke.cpp)
target_link_libraries(pedal-harmonizer-smoke PRIVATE ardor_daisyfx)
add_test(NAME pedal-harmonizer-smoke COMMAND pedal-harmonizer-smoke)

add_executable(pedal-scheduled-convolver-smoke tests/scheduled_convolver_smoke.cpp)
target_link_libraries(pedal-scheduled-convolver-smoke PRIVATE ardor_dsp)
add_test(NAME pedal-scheduled-convolver-smoke COMMAND pedal-scheduled-convolver-smoke)

add_executable(pedal-ir-reverb-smoke tests/ir_reverb_smoke.cpp)
target_link_libraries(pedal-ir-reverb-smoke PRIVATE ardor_dsp)
add_test(NAME pedal-ir-reverb-smoke COMMAND pedal-ir-reverb-smoke)

set(ARDOR_PARAMETRIC_TEST_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}" CACHE PATH
  "Deployed fixture root for standalone parametric tests")
set(ARDOR_PARAMETRIC_TEST_EXAMPLE_MODEL "${neuralampmodelercore_SOURCE_DIR}/example_models/lstm.nam" CACHE FILEPATH
  "Deployed stock example model for the standalone parametric test")
add_executable(pedal-hyperwavenet-live tests/hyperwavenet_live.cpp)
target_link_libraries(pedal-hyperwavenet-live PRIVATE ardor_audio ardor_dsp)

add_executable(pedal-hyperwavenet-smoke tests/hyperwavenet_smoke.cpp)
target_link_libraries(pedal-hyperwavenet-smoke PRIVATE ardor_dsp)
target_compile_definitions(pedal-hyperwavenet-smoke PRIVATE NAM_SAMPLE_FLOAT ARDOR_SOURCE_DIR="${ARDOR_PARAMETRIC_TEST_SOURCE_DIR}")
if(UNIX AND NOT APPLE)
  target_compile_definitions(pedal-hyperwavenet-smoke PRIVATE ARDOR_AUDIT_C_ALLOCATIONS)
  target_link_options(pedal-hyperwavenet-smoke PRIVATE
    -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc -Wl,--wrap=free)
endif()
add_test(NAME pedal-hyperwavenet-smoke COMMAND pedal-hyperwavenet-smoke)

add_executable(pedal-parametric-nam-smoke tests/parametric_nam_smoke.cpp)
target_link_libraries(pedal-parametric-nam-smoke PRIVATE ardor_audio ardor_ui)
target_compile_definitions(pedal-parametric-nam-smoke PRIVATE
  NAM_SAMPLE_FLOAT
  ARDOR_SOURCE_DIR="${ARDOR_PARAMETRIC_TEST_SOURCE_DIR}"
  ARDOR_NAM_EXAMPLE_MODEL="${ARDOR_PARAMETRIC_TEST_EXAMPLE_MODEL}")
add_test(NAME pedal-parametric-nam-smoke COMMAND pedal-parametric-nam-smoke)

add_executable(pedal-parametric-trainer-compat-smoke tests/parametric_trainer_compat_smoke.cpp)
target_link_libraries(pedal-parametric-trainer-compat-smoke PRIVATE ardor_dsp ardor_ui)
target_compile_definitions(pedal-parametric-trainer-compat-smoke PRIVATE ARDOR_SOURCE_DIR="${ARDOR_PARAMETRIC_TEST_SOURCE_DIR}")
add_test(NAME pedal-parametric-trainer-compat-smoke COMMAND pedal-parametric-trainer-compat-smoke)

add_executable(pedal-nam-processor-smoke tests/nam_processor_smoke.cpp)
target_link_libraries(pedal-nam-processor-smoke PRIVATE ardor_dsp)
target_compile_definitions(pedal-nam-processor-smoke PRIVATE
  ARDOR_NAM_EXAMPLE_MODEL="${neuralampmodelercore_SOURCE_DIR}/example_models/lstm.nam"
)
target_compile_definitions(pedal-nam-processor-smoke PRIVATE ARDOR_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
if(ARDOR_ENABLE_RUST_NAM)
  add_executable(pedal-nam-backend-smoke tests/nam_backend_smoke.cpp)
  target_link_libraries(pedal-nam-backend-smoke PRIVATE ardor_dsp)
  set(ARDOR_NAM_BACKEND_TEST_CORE_DIR "${neuralampmodelercore_SOURCE_DIR}" CACHE PATH
    "Deployed core fixture root for the standalone NAM backend test")
  target_compile_definitions(pedal-nam-backend-smoke PRIVATE
    ARDOR_NAM_CORE_DIR="${ARDOR_NAM_BACKEND_TEST_CORE_DIR}" ARDOR_SOURCE_DIR="${ARDOR_PARAMETRIC_TEST_SOURCE_DIR}")
  if(CMAKE_SYSTEM_NAME MATCHES "^(Linux|Buildroot)$")
    target_compile_definitions(pedal-nam-backend-smoke PRIVATE ARDOR_AUDIT_C_ALLOCATIONS)
    target_link_options(pedal-nam-backend-smoke PRIVATE
      -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc -Wl,--wrap=free
      -Wl,--wrap=aligned_alloc -Wl,--wrap=posix_memalign)
  endif()
  add_test(NAME pedal-nam-backend-smoke COMMAND pedal-nam-backend-smoke)
  add_executable(pedal-nam-rust-parametric-smoke tests/nam_rust_parametric_smoke.cpp)
  target_link_libraries(pedal-nam-rust-parametric-smoke PRIVATE ardor_dsp)
  target_compile_definitions(pedal-nam-rust-parametric-smoke PRIVATE ARDOR_SOURCE_DIR="${ARDOR_PARAMETRIC_TEST_SOURCE_DIR}")
  target_link_options(pedal-nam-rust-parametric-smoke PRIVATE
    -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc -Wl,--wrap=free
    -Wl,--wrap=aligned_alloc -Wl,--wrap=posix_memalign)
  add_test(NAME pedal-nam-rust-parametric-smoke COMMAND pedal-nam-rust-parametric-smoke)
  add_executable(pedal-nam-parametric-bench tests/nam_parametric_bench.cpp)
  target_link_libraries(pedal-nam-parametric-bench PRIVATE ardor_dsp)
endif()

# Benchmark, not a ctest: measures the wah table's cache behaviour on target
# hardware. Kept because it is the cheapest way to re-check the grid-size
# tradeoff if the table format ever changes.
add_executable(pedal-wah-table-probe tests/wah_table_probe.cpp)

# Benchmark, not a ctest: timings are not pass/fail on shared hardware.
add_executable(pedal-dsp-bench tests/dsp_bench.cpp)
target_link_libraries(pedal-dsp-bench PRIVATE ardor_dsp)
target_compile_definitions(pedal-dsp-bench PRIVATE
  ARDOR_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
  ARDOR_BUILD_TYPE="${CMAKE_BUILD_TYPE}"
  ARDOR_COMPILER="${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}"
  ARDOR_CXX_FLAGS="${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_RELEASE}"
)

# Model-collection benchmark, not a ctest: recursively benchmarks every NAM
# model and slimmable tier at several target audio quanta, emitting CSV.
add_executable(pedal-nam-bench tests/nam_bench.cpp)
target_link_libraries(pedal-nam-bench PRIVATE ardor_dsp)
target_compile_definitions(pedal-nam-bench PRIVATE
  ARDOR_BUILD_TYPE="${CMAKE_BUILD_TYPE}"
  ARDOR_COMPILER="${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}"
  ARDOR_CXX_FLAGS="${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_RELEASE}"
)

# Full serial engine NAM benchmark, not a timing-sensitive ctest.
add_executable(pedal-nam-chain-bench tests/nam_chain_bench.cpp)
target_link_libraries(pedal-nam-chain-bench PRIVATE ardor_dsp)
target_compile_definitions(pedal-nam-chain-bench PRIVATE
  ARDOR_BUILD_TYPE="${CMAKE_BUILD_TYPE}"
  ARDOR_COMPILER="${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}"
  ARDOR_CXX_FLAGS="${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_RELEASE}"
)

# Target-hardware feasibility probe for the proposed flexible routing graph.
# It is intentionally separate from production DSP and is not a ctest.
add_executable(pedal-routing-feasibility tests/routing_feasibility.cpp)
target_link_libraries(pedal-routing-feasibility PRIVATE ardor_dsp)
if(UNIX)
  target_link_libraries(pedal-routing-feasibility PRIVATE pthread)
endif()

# Private feasibility probe for the two-lane wet/dry/wet DSP topology.
add_executable(pedal-wdw-feasibility tests/wdw_feasibility.cpp)
target_link_libraries(pedal-wdw-feasibility PRIVATE ardor_audio ardor_dsp)
if(UNIX)
  target_link_libraries(pedal-wdw-feasibility PRIVATE pthread)
endif()

add_executable(pedal-wdw-pair-executor-smoke tests/wdw_pair_executor_smoke.cpp)
target_link_libraries(pedal-wdw-pair-executor-smoke PRIVATE ardor_dsp)
if(UNIX)
  target_link_libraries(pedal-wdw-pair-executor-smoke PRIVATE pthread)
endif()

add_executable(pedal-wdw-routing-program-smoke tests/wdw_routing_program_smoke.cpp)
target_link_libraries(pedal-wdw-routing-program-smoke PRIVATE ardor_dsp)
if(UNIX)
  target_link_libraries(pedal-wdw-routing-program-smoke PRIVATE pthread)
endif()

add_executable(pedal-wdw-latency-regression tests/wdw_latency_regression.cpp)
target_link_libraries(pedal-wdw-latency-regression PRIVATE ardor_audio ardor_dsp)
target_compile_definitions(pedal-wdw-latency-regression PRIVATE
  ARDOR_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
  ARDOR_NAM_EXAMPLE_MODEL="${neuralampmodelercore_SOURCE_DIR}/example_models/lstm.nam")
# Exercise console EQ when its separate feature is available, while allowing
# the latency regression to build independently of that feature branch.
get_target_property(wdw_equalizer_sources ardor_equalizer SOURCES)
if("src/equalizer/ConsoleEqProcessor.cpp" IN_LIST wdw_equalizer_sources)
  target_compile_definitions(pedal-wdw-latency-regression PRIVATE ARDOR_WDW_HAS_CONSOLE_EQ=1)
endif()

add_executable(pedal-wdw-routing-builder-smoke tests/wdw_routing_builder_smoke.cpp)
target_link_libraries(pedal-wdw-routing-builder-smoke PRIVATE ardor_audio ardor_dsp)
target_compile_definitions(pedal-wdw-routing-builder-smoke PRIVATE
  ARDOR_NAM_EXAMPLE_MODEL="${neuralampmodelercore_SOURCE_DIR}/example_models/lstm.nam")
if(UNIX)
  target_link_libraries(pedal-wdw-routing-builder-smoke PRIVATE pthread)
endif()

add_executable(pedal-ui-model-smoke tests/ui_model_smoke.cpp)
target_link_libraries(pedal-ui-model-smoke PRIVATE ardor_ui)

add_executable(pedal-preset-chain-strip-smoke tests/preset_chain_strip_smoke.cpp)
target_link_libraries(pedal-preset-chain-strip-smoke PRIVATE ardor_ui)

add_executable(pedal-global-settings-smoke tests/global_settings_smoke.cpp)
target_link_libraries(pedal-global-settings-smoke PRIVATE ardor_ui)

add_executable(pedal-eq-editor-model-smoke tests/eq_editor_model_smoke.cpp)
target_link_libraries(pedal-eq-editor-model-smoke PRIVATE ardor_ui)

add_executable(pedal-preset-cli-smoke tests/preset_cli_smoke.cpp)
target_include_directories(pedal-preset-cli-smoke PRIVATE ${miniaudio_SOURCE_DIR})
target_link_libraries(pedal-preset-cli-smoke PRIVATE ardor_audio)
add_dependencies(pedal-preset-cli-smoke pedal-poc)

add_executable(pedal-preset-reload-stress tests/preset_reload_stress.cpp)
target_include_directories(pedal-preset-reload-stress PRIVATE ${miniaudio_SOURCE_DIR})
target_link_libraries(pedal-preset-reload-stress PRIVATE ardor_audio ardor_dsp ardor_preset ardor_ui)

add_executable(pedal-control-smoke tests/control_smoke.cpp)
target_link_libraries(pedal-control-smoke PRIVATE ardor_control)

enable_testing()
add_test(NAME pedal-offline-smoke COMMAND pedal-offline-smoke)
add_test(NAME pedal-preset-smoke COMMAND pedal-preset-smoke)
add_test(NAME pedal-scene-plan-smoke COMMAND pedal-scene-plan-smoke)
add_test(NAME pedal-scene-transition-smoke COMMAND pedal-scene-transition-smoke)
add_test(NAME pedal-preset-activation-smoke COMMAND pedal-preset-activation-smoke)
add_test(NAME pedal-runtime-commands-smoke COMMAND pedal-runtime-commands-smoke)
add_test(NAME pedal-cli-dispatch-smoke COMMAND pedal-cli-dispatch-smoke)
add_test(NAME pedal-device-log-smoke COMMAND pedal-device-log-smoke)
add_test(NAME pedal-session-store-smoke COMMAND pedal-session-store-smoke)
add_test(NAME pedal-fault-monitor-smoke COMMAND pedal-fault-monitor-smoke)
add_test(NAME pedal-startup-guard-smoke COMMAND pedal-startup-guard-smoke)
add_test(NAME pedal-preset-contract-smoke COMMAND pedal-preset-contract-smoke)
add_test(NAME pedal-daisy-fx-catalog-smoke COMMAND pedal-daisy-fx-catalog-smoke)
add_test(NAME pedal-manager-effect-catalog-smoke COMMAND pedal-manager-effect-catalog-smoke)
add_test(NAME pedal-daisy-fx-smoke COMMAND pedal-daisy-fx-smoke)
add_test(NAME pedal-hosted-dsp-unit COMMAND pedal-hosted-dsp-unit)
add_test(NAME pedal-reverb-feedback-stability COMMAND pedal-reverb-feedback-stability)
add_test(NAME pedal-daisy-fx-response COMMAND pedal-daisy-fx-response)
add_test(NAME pedal-daisy-fx-automation COMMAND pedal-daisy-fx-automation)
add_test(NAME pedal-delay-regression COMMAND pedal-delay-regression)
add_test(NAME pedal-mod-effect-quality COMMAND pedal-mod-effect-quality)
add_test(NAME pedal-mod-effect-controls COMMAND pedal-mod-effect-controls)
add_test(NAME pedal-ph2-quality COMMAND pedal-ph2-quality)
add_test(NAME pedal-mod-effect-models COMMAND pedal-mod-effect-models)
add_test(NAME pedal-pitch-effect-quality COMMAND pedal-pitch-effect-quality)
add_test(NAME pedal-pog3-frame-birth-slots COMMAND pedal-pog3-frame-birth-slots)
add_test(NAME pedal-pog3-attack-birth-slots COMMAND pedal-pog3-attack-birth-slots)
add_test(NAME pedal-pog3-controls COMMAND pedal-pog3-controls)
add_test(NAME pedal-pog3-quality COMMAND pedal-pog3-quality)
add_test(NAME pedal-pog3-pitch-quality COMMAND pedal-pog3-pitch-quality)
add_test(NAME pedal-pog3-low-chord-quality COMMAND pedal-pog3-pitch-quality --stress)
add_test(NAME pedal-pog3-attack-quality COMMAND pedal-pog3-attack-quality)
add_test(NAME pedal-pog3-voice-stages COMMAND pedal-pog3-voice-stages)
add_test(NAME pedal-pog3-expression-quality COMMAND pedal-pog3-expression-quality)
if(ARDOR_POG3_EXPERIMENTAL_FREEZE)
  add_test(NAME pedal-pog3-freeze-quality COMMAND pedal-pog3-freeze-quality)
endif()
if(TARGET pedal-pog3-malloc-probe)
  add_test(NAME pedal-pog3-realtime-allocation
    COMMAND ${CMAKE_COMMAND} -E env "LD_PRELOAD=$<TARGET_FILE:pedal-pog3-malloc-probe>"
      $<TARGET_FILE:pedal-pog3-bench> --realtime-allocation)
endif()
add_test(NAME pedal-harmonizer-quality COMMAND pedal-harmonizer-quality)
add_test(NAME pedal-filter-effect-quality COMMAND pedal-filter-effect-quality)
add_test(NAME pedal-delay-effect-quality COMMAND pedal-delay-effect-quality)
add_test(NAME pedal-wah-netlist-smoke COMMAND pedal-wah-netlist-smoke)
add_test(NAME pedal-wah-dk-smoke COMMAND pedal-wah-dk-smoke)
add_test(NAME pedal-wah-table-smoke COMMAND pedal-wah-table-smoke)
add_test(NAME pedal-wah-circuit-smoke COMMAND pedal-wah-circuit-smoke)
set_tests_properties(pedal-wah-circuit-smoke PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
add_test(NAME pedal-wah-processor-smoke COMMAND pedal-wah-processor-smoke)
add_test(NAME pedal-compressor-smoke COMMAND pedal-compressor-smoke)
add_test(NAME pedal-noise-gate-smoke COMMAND pedal-noise-gate-smoke)
add_test(NAME pedal-console-eq-smoke COMMAND pedal-console-eq-smoke)
add_test(NAME pedal-console-eq-integration-smoke COMMAND pedal-console-eq-integration-smoke)
add_test(NAME pedal-parametric-eq-smoke COMMAND pedal-parametric-eq-smoke)
add_test(NAME pedal-runtime-chain-smoke COMMAND pedal-runtime-chain-smoke)
add_test(NAME pedal-looper-smoke COMMAND pedal-looper-smoke)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_test(NAME pedal-looper-e2e COMMAND pedal-looper-e2e)
endif()
add_test(NAME pedal-looper-store-smoke COMMAND pedal-looper-store-smoke)
add_test(NAME pedal-engine-contract-smoke COMMAND pedal-engine-contract-smoke)
add_test(NAME pedal-parallel-lane-executor-smoke COMMAND pedal-parallel-lane-executor-smoke)
add_test(NAME pedal-parallel-lane-mixer-smoke COMMAND pedal-parallel-lane-mixer-smoke)
add_test(NAME pedal-flexible-routing-graph-smoke COMMAND pedal-flexible-routing-graph-smoke)
add_test(NAME pedal-flexible-routing-program-smoke COMMAND pedal-flexible-routing-program-smoke)
add_test(NAME pedal-flexible-routing-engine-smoke COMMAND pedal-flexible-routing-engine-smoke)
add_test(NAME pedal-wdw-pair-executor-smoke COMMAND pedal-wdw-pair-executor-smoke)
add_test(NAME pedal-wdw-routing-program-smoke COMMAND pedal-wdw-routing-program-smoke)
add_test(NAME pedal-wdw-routing-builder-smoke COMMAND pedal-wdw-routing-builder-smoke)
add_test(NAME pedal-wdw-latency-regression COMMAND pedal-wdw-latency-regression)
add_test(NAME pedal-tuner-smoke COMMAND pedal-tuner-smoke)
add_test(NAME pedal-nam-processor-smoke COMMAND pedal-nam-processor-smoke)
add_test(NAME pedal-ui-model-smoke COMMAND pedal-ui-model-smoke)
add_test(NAME pedal-preset-chain-strip-smoke COMMAND pedal-preset-chain-strip-smoke)
add_test(NAME pedal-global-settings-smoke COMMAND pedal-global-settings-smoke)
add_test(NAME pedal-eq-editor-model-smoke COMMAND pedal-eq-editor-model-smoke)
if(NOT ARDOR_UI_BACKEND STREQUAL "none")
  add_test(NAME pedal-lvgl-ui-smoke COMMAND pedal-lvgl-ui-smoke)
  add_test(NAME pedal-ota-ui-regression COMMAND pedal-ota-ui-regression)
  add_test(NAME pedal-cloud-claim-overlay-smoke COMMAND pedal-cloud-claim-overlay-smoke)
endif()
add_test(NAME pedal-preset-cli-smoke COMMAND pedal-preset-cli-smoke)
add_test(NAME pedal-preset-reload-stress COMMAND pedal-preset-reload-stress)
add_test(NAME pedal-control-smoke COMMAND pedal-control-smoke)
add_test(NAME pedal-devices-indexed COMMAND pedal-poc --devices)
set_tests_properties(pedal-devices-indexed PROPERTIES PASS_REGULAR_EXPRESSION "\\[0\\]")
endif()

if(APPLE)
  target_link_libraries(pedal-poc PRIVATE "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
  target_link_libraries(ardor_audio PRIVATE "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
elseif(UNIX)
  target_link_libraries(pedal-poc PRIVATE pthread m dl)
  target_link_libraries(ardor_audio PRIVATE pthread m dl)
  if(TARGET audio-probe)
    target_link_libraries(audio-probe PRIVATE pthread m dl)
  endif()
endif()

# A dedicated end-user desktop host. It is deliberately opt-in so device
# firmware and developer-tool builds do not acquire desktop packaging policy.
option(ARDOR_BUILD_DESKTOP "Build the Ardor standalone desktop application" OFF)
if(ARDOR_BUILD_DESKTOP)
  if(NOT ARDOR_UI_BACKEND STREQUAL "sdl")
    message(FATAL_ERROR "ARDOR_BUILD_DESKTOP requires ARDOR_UI_BACKEND=sdl")
  endif()
  add_subdirectory(apps/ardor-desktop)
endif()

# Optional: VST3/CLAP wrapper around the Whammy mode for DAW testing.
# Not part of the pedal image; pulls DPF only when explicitly enabled.
option(ARDOR_BUILD_WHAMMY_PLUGIN "Build the Whammy VST3/CLAP plugin" OFF)
if(ARDOR_BUILD_WHAMMY_PLUGIN)
  add_subdirectory(plugins/whammy-vst)
endif()

if(ARDOR_BUILD_CLAP_PLUGIN)
  add_subdirectory(plugins/ardor-clap)
endif()

# Explicit device-only diagnostic; not built or installed in the pedal image.
option(ARDOR_BUILD_POG3_HEADROOM_PROBE "Build device POG3 headroom and live audition probes" OFF)
if(ARDOR_BUILD_POG3_HEADROOM_PROBE)
  find_package(ALSA REQUIRED)
  add_executable(pedal-pog3-headroom EXCLUDE_FROM_ALL tests/pog3_device_headroom.cpp)
  target_include_directories(pedal-pog3-headroom PRIVATE ${ALSA_INCLUDE_DIRS})
  # Link DSP objects directly so NAM's static architecture registrars survive.
  target_link_libraries(pedal-pog3-headroom PRIVATE ardor_audio ardor_dsp ardor_pog3 ${ALSA_LIBRARIES})
  # Stable executable addresses allow offline attribution of sampled PCs.
  target_link_options(pedal-pog3-headroom PRIVATE -no-pie)
  add_executable(pedal-pog3-audition EXCLUDE_FROM_ALL tests/pog3_device_audition.cpp)
  target_include_directories(pedal-pog3-audition PRIVATE ${ALSA_INCLUDE_DIRS})
  target_link_libraries(pedal-pog3-audition PRIVATE ardor_pog3 ${ALSA_LIBRARIES} Threads::Threads)
endif()

# The parallel lane workers use Linux semaphores and CPU affinity. On Linux these
# tests must pass, so that "no workers" can never hide there.
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
  foreach(worker_test
      pedal-engine-contract-smoke
      pedal-parallel-lane-executor-smoke
      pedal-flexible-routing-graph-smoke
      pedal-flexible-routing-program-smoke
      pedal-flexible-routing-engine-smoke
      pedal-wdw-pair-executor-smoke
      pedal-wdw-routing-program-smoke
      pedal-wdw-latency-regression)
    # Some configurations do not build the tests.
    if(TEST ${worker_test})
      set_tests_properties(${worker_test} PROPERTIES DISABLED TRUE)
    endif()
  endforeach()
endif()

if(UNIX AND ARDOR_BUILD_TESTS)
  add_executable(pedal-event-log-smoke tests/event_log_smoke.cpp)
  target_link_libraries(pedal-event-log-smoke PRIVATE ardor_pedal_runtime)
  add_test(NAME pedal-event-log-smoke COMMAND pedal-event-log-smoke)
  add_executable(pedal-live-preview-smoke tests/live_preview_smoke.cpp)
  target_link_libraries(pedal-live-preview-smoke PRIVATE ardor_audio)
  add_test(NAME pedal-live-preview-smoke COMMAND pedal-live-preview-smoke)
  add_test(NAME pedal-asset-seeding-smoke
           COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/asset_seeding_smoke.sh
                   ${CMAKE_CURRENT_SOURCE_DIR}/buildroot/external/package/ardor-pedal/S99ardor-pedal)
  add_test(NAME pedal-managerd-stop-smoke
           COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/managerd_stop_smoke.sh
                   ${CMAKE_CURRENT_SOURCE_DIR}/buildroot/external/package/ardor-managerd/S98ardor-managerd)
  add_test(NAME pedal-supervisor-ready-smoke
           COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/supervisor_ready_smoke.sh
                   ${CMAKE_CURRENT_SOURCE_DIR}/buildroot/external/package/ardor-pedal/S99ardor-pedal)
endif()
