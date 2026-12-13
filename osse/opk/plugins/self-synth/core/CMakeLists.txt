# Core aggregate. Modules are individual static/interface libs; this target aggregates.
# Auto-discovery keeps the 3 agents' worktrees conflict-free: each agent only creates
# its own module directory + CMakeLists.txt, never edits this file.
add_library(selfsynth_core INTERFACE)

set(SELF_SYNTH_CORE_MODULES
    common music harness taste generator analysis log session engine components)

set(_selfsynth_found)
foreach(module IN LISTS SELF_SYNTH_CORE_MODULES)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${module}/CMakeLists.txt")
    add_subdirectory(${module})
    if(TARGET selfsynth_${module})
      list(APPEND _selfsynth_found selfsynth_${module})
    endif()
  endif()
endforeach()

target_link_libraries(selfsynth_core INTERFACE ${_selfsynth_found})

# Tests are wired separately (tests/CMakeLists.txt). Compile options are set per
# module so -Werror applies to every shipped target.
