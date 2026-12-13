# Plugins created by `opk new` live here, one directory each.
# The glob is resolved at configure time: reconfigure after adding a plugin
# (opk new prints the command, and the build does it automatically).
file(GLOB _opk_plugin_dirs LIST_DIRECTORIES true "${CMAKE_CURRENT_SOURCE_DIR}/*")
foreach(_dir IN LISTS _opk_plugin_dirs)
  if(IS_DIRECTORY "${_dir}" AND EXISTS "${_dir}/CMakeLists.txt")
    add_subdirectory("${_dir}")
  endif()
endforeach()
