add_library(selfsynth_generator STATIC
  src/bias.cpp
  src/eighty.cpp
  src/functional_model.cpp
  src/generator.cpp
  src/gguf_model.cpp
  src/jazz.cpp
  src/onnx_model.cpp
  src/preset.cpp
  src/sampler.cpp
  src/vocabulary.cpp
)

target_include_directories(selfsynth_generator PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(selfsynth_generator PUBLIC
  selfsynth_common
  selfsynth_music
  selfsynth_harness
  selfsynth_taste
)

target_compile_features(selfsynth_generator PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(selfsynth_generator PRIVATE /W4 /WX /permissive-)
else()
  target_compile_options(selfsynth_generator PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
