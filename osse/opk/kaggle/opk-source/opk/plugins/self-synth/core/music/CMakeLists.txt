add_library(selfsynth_music STATIC
  src/arrangement.cpp
  src/arrangement_style.cpp
  src/chord.cpp
  src/form.cpp
  src/jazz.cpp
  src/key.cpp
  src/motif.cpp
  src/pitch.cpp
  src/progression.cpp
  src/progression_profile.cpp
  src/serialization.cpp
  src/style.cpp
  src/syncopation.cpp
  src/theory.cpp
  src/voicing.cpp
)

target_include_directories(selfsynth_music PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(selfsynth_music PUBLIC selfsynth_common)

target_compile_features(selfsynth_music PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(selfsynth_music PRIVATE /W4 /WX /permissive-)
else()
  target_compile_options(selfsynth_music PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
