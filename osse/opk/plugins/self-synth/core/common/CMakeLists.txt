add_library(selfsynth_common STATIC
  src/rng.cpp
)

target_include_directories(selfsynth_common PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_features(selfsynth_common PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(selfsynth_common PRIVATE /W4 /WX /permissive-)
else()
  target_compile_options(selfsynth_common PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
