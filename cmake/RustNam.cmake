# Experimental NAM inference backend; no Rust toolchain needed when disabled.
if(NOT CMAKE_SYSTEM_NAME MATCHES "^(Linux|Buildroot)$")
  message(FATAL_ERROR "The experimental Rust NAM bridge is currently validated for Linux only")
endif()
find_program(ARDOR_CARGO_EXECUTABLE cargo REQUIRED)
set(ARDOR_RUST_TARGET "" CACHE STRING "Rust target triple (required for cross compilation)")
set(ARDOR_RUST_LINKER "" CACHE FILEPATH "C linker for the Rust target")
set(ARDOR_RUST_CPU "" CACHE STRING "Rust CPU tuning (e.g. cortex-a72 for Pi 4)")
if(CMAKE_CROSSCOMPILING AND (NOT ARDOR_RUST_TARGET OR NOT ARDOR_RUST_LINKER))
  message(FATAL_ERROR "Set ARDOR_RUST_TARGET and ARDOR_RUST_LINKER for the Rust NAM cross build")
endif()
set(rust_target_args)
set(ARDOR_RUST_TARGET_DIR "${CMAKE_CURRENT_BINARY_DIR}/rust-nam" CACHE PATH
  "Cargo target directory for the Rust NAM bridge")
set(rust_target_dir "${ARDOR_RUST_TARGET_DIR}")
set(rust_archive_dir "${rust_target_dir}/release")
set(rust_flags "-Crelocation-model=pic")
if(ARDOR_RUST_CPU)
  string(APPEND rust_flags " -Ctarget-cpu=${ARDOR_RUST_CPU}")
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
  string(APPEND rust_flags " -Ctarget-cpu=x86-64-v3")
endif()
if(ARDOR_RUST_LINKER)
  string(APPEND rust_flags " -Clinker=${ARDOR_RUST_LINKER}")
endif()
if(ARDOR_RUST_TARGET)
  list(APPEND rust_target_args --target "${ARDOR_RUST_TARGET}")
  set(rust_archive_dir "${rust_target_dir}/${ARDOR_RUST_TARGET}/release")
endif()
set(rust_archive "${rust_archive_dir}/${CMAKE_STATIC_LIBRARY_PREFIX}ardor_nam_bridge${CMAKE_STATIC_LIBRARY_SUFFIX}")
# Invoke Cargo unconditionally so persistent CARGO_TARGET_DIR caches rely on
# Cargo's own fingerprinting rather than cross-directory mtime comparisons.
add_custom_target(ardor_nam_rust_build
  COMMAND ${CMAKE_COMMAND} -E env "CARGO_TARGET_DIR=${rust_target_dir}" "RUSTFLAGS=${rust_flags}"
    "${ARDOR_CARGO_EXECUTABLE}" build --release --locked
    --manifest-path "${CMAKE_CURRENT_SOURCE_DIR}/rust/nam-bridge/Cargo.toml" ${rust_target_args}
  BYPRODUCTS "${rust_archive}"
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
  VERBATIM)
add_library(ardor_nam_rust STATIC IMPORTED)
set_target_properties(ardor_nam_rust PROPERTIES IMPORTED_LOCATION "${rust_archive}")
add_dependencies(ardor_nam_rust ardor_nam_rust_build)
target_sources(ardor_dsp PRIVATE src/dsp/RustNamModel.cpp src/dsp/RustNamParametric.cpp)
target_compile_definitions(ardor_dsp PRIVATE ARDOR_ENABLE_RUST_NAM)
target_link_libraries(ardor_dsp PUBLIC ardor_nam_rust ${CMAKE_DL_LIBS})
find_package(Threads REQUIRED)
target_link_libraries(ardor_dsp PUBLIC Threads::Threads)
if(CMAKE_SYSTEM_NAME MATCHES "^(Linux|Buildroot)$")
  # Upstream's build.rs link guard does not propagate to a C++ final link.
  target_link_options(ardor_dsp INTERFACE
    "LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/rust/nam-bridge/hide-libm-shadow.map"
    "LINKER:--undefined-version")
endif()
