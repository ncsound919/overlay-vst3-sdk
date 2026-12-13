opk_add_vst3_plugin(opk_tone-wheel
  NAME "Tone Wheel"
  ENTRY "${CMAKE_CURRENT_SOURCE_DIR}/vst3/ToneWheelVst3.cpp"
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/generated")
