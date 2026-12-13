add_library(selfsynth_session STATIC
  src/editing.cpp
  src/port.cpp
  src/runner.cpp
)

target_include_directories(selfsynth_session PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(selfsynth_session PUBLIC
  selfsynth_music
  selfsynth_harness
  selfsynth_generator
  selfsynth_taste
  selfsynth_log
)

target_compile_features(selfsynth_session PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(selfsynth_session PRIVATE /W4 /WX /permissive-)
else()
  target_compile_options(selfsynth_session PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
