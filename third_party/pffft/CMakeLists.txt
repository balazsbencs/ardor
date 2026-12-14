add_library(ardor_pffft STATIC
  src/pffft.c
  src/pffft_common.c
)
target_include_directories(ardor_pffft
  PUBLIC include
  PRIVATE include/pffft src
)
target_compile_definitions(ardor_pffft
  PUBLIC PFFFT_STATIC_DEFINE
  PRIVATE PFFFT_COMMON_NO_DOUBLE
)
target_compile_features(ardor_pffft PRIVATE c_std_11)
set_target_properties(ardor_pffft PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(ardor_pffft PRIVATE "$<$<CONFIG:Release>:-O3>")
endif()
if(UNIX)
  target_link_libraries(ardor_pffft PRIVATE m)
endif()
