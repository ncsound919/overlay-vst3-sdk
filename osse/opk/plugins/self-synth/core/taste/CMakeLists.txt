add_library(selfsynth_taste STATIC
    src/profile.cpp
    src/mapper.cpp
)

target_include_directories(selfsynth_taste PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(selfsynth_taste PUBLIC cxx_std_20)

if(MSVC)
    target_compile_options(selfsynth_taste PRIVATE /W4 /WX /permissive-)
else()
    target_compile_options(selfsynth_taste PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
