add_library(selfsynth_engine STATIC
  src/analysis.cpp
  src/chorus.cpp
  src/drum_manifest.cpp
  src/drumkit.cpp
  src/drums.cpp
  src/engine.cpp
  src/fx/biquad.cpp
  src/fx/delay.cpp
  src/fx/dynamics.cpp
  src/fx/flanger.cpp
  src/fx/phaser.cpp
  src/fx/stereo_width.cpp
  src/envelope.cpp
  src/filter.cpp
  src/ladder.cpp
  src/mixer.cpp
  src/modulation.cpp
  src/oscillator.cpp
  src/master_strip.cpp
  src/pack.cpp
  src/part.cpp
  src/reverb.cpp
  src/sample_player.cpp
  src/saturation.cpp
  src/voice.cpp
)

target_include_directories(selfsynth_engine PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(selfsynth_engine PUBLIC selfsynth_common selfsynth_music synth_foundation)

target_compile_features(selfsynth_engine PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(selfsynth_engine PRIVATE /W4 /WX /permissive-)
else()
  target_compile_options(selfsynth_engine PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
