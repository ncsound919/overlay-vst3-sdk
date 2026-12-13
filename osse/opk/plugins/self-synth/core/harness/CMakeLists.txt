add_library(selfsynth_harness STATIC
  src/harness.cpp
)

target_include_directories(selfsynth_harness PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(selfsynth_harness PUBLIC selfsynth_music)

target_compile_features(selfsynth_harness PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(selfsynth_harness PRIVATE /W4 /WX /permissive-)
else()
  target_compile_options(selfsynth_harness PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
