CPMAddPackage(
  NAME sqlite_amalgamation
  URL https://www.sqlite.org/2024/sqlite-amalgamation-3460100.zip
  URL_HASH SHA256=77823cb110929c2bcb0f5d48e4833b5c59a8a6e40cdea3936b99e199dbbe5784
  DOWNLOAD_ONLY YES
)

CPMAddPackage(
  NAME nlohmann_json
  GITHUB_REPOSITORY nlohmann/json
  VERSION 3.12.0
  OPTIONS "JSON_BuildTests OFF" "JSON_Install OFF"
  SYSTEM
)

if(NOT TARGET selfsynth_sqlite3)
  add_library(selfsynth_sqlite3 STATIC ${sqlite_amalgamation_SOURCE_DIR}/sqlite3.c)
  target_include_directories(selfsynth_sqlite3 PUBLIC ${sqlite_amalgamation_SOURCE_DIR})
  target_compile_definitions(selfsynth_sqlite3 PRIVATE
    SQLITE_THREADSAFE=1
    SQLITE_OMIT_LOAD_EXTENSION=1
    SQLITE_DQS=0
  )
  if(MSVC)
    # Third-party C: keep warnings quiet, but never apply -Werror to it.
    target_compile_options(selfsynth_sqlite3 PRIVATE /W1)
  else()
    target_compile_options(selfsynth_sqlite3 PRIVATE -w)
  endif()
endif()

add_library(selfsynth_log STATIC
  src/records.cpp
  src/session_log.cpp
)

target_include_directories(selfsynth_log PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(selfsynth_log
  PUBLIC
    selfsynth_music
    selfsynth_generator
    selfsynth_taste
  PRIVATE
    selfsynth_sqlite3
    nlohmann_json::nlohmann_json
)

target_compile_features(selfsynth_log PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(selfsynth_log PRIVATE /W4 /WX /permissive-)
else()
  target_compile_options(selfsynth_log PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
