# Generates a C++ translation unit that returns the single-file UI build.
#
#   cmake -DOPK_UI_INPUT=<index.html> -DOPK_UI_OUTPUT=<bundle.cpp> -P EmbedUi.cmake
#
# The HTML is exposed as opk::ui::bundleHtml() so each plugin binary links
# exactly one bundle (the shared OPK UI or a plugin-specific one).
# MSVC truncates string literals above ~16 KB (C2026), so the HTML is emitted as
# adjacent raw-string chunks that the compiler concatenates.
if(NOT DEFINED OPK_UI_INPUT OR NOT DEFINED OPK_UI_OUTPUT)
  message(FATAL_ERROR "EmbedUi.cmake needs OPK_UI_INPUT and OPK_UI_OUTPUT")
endif()

if(EXISTS "${OPK_UI_INPUT}")
  file(READ "${OPK_UI_INPUT}" OPK_UI_HTML)
  set(_source "${OPK_UI_INPUT}")
else()
  set(_source "placeholder")
  set(OPK_UI_HTML "<!doctype html><html><body style='background:#111;color:#eee;font-family:monospace;padding:24px'><h1>OPK UI not built</h1><p>Run bun install &amp;&amp; bun run build in opk/ui/packages/opk-ui.</p></body></html>")
endif()

string(FIND "${OPK_UI_HTML}" ")OPKUI\"" _guard)
if(NOT _guard EQUAL -1)
  message(FATAL_ERROR "OPK: UI bundle contains the raw-string terminator.")
endif()

set(_out "#include \"OpkUiBundle.h\"\n\n")
string(APPEND _out "// Generated from ${_source}. Do not edit.\n")
string(APPEND _out "namespace opk::ui {\n\n")
string(APPEND _out "const char* bundleHtml() noexcept\n{\n")
string(APPEND _out "    static constexpr char kHtml[] =\n")

string(LENGTH "${OPK_UI_HTML}" _length)
set(_offset 0)
set(_chunk_size 8000)
while(_offset LESS _length)
  string(SUBSTRING "${OPK_UI_HTML}" ${_offset} ${_chunk_size} _chunk)
  string(APPEND _out "    R\"OPKUI(${_chunk})OPKUI\"\n")
  math(EXPR _offset "${_offset} + ${_chunk_size}")
endwhile()
string(APPEND _out "    ;\n")
string(APPEND _out "    return kHtml;\n")
string(APPEND _out "}\n\n")
string(APPEND _out "} // namespace opk::ui\n")

if(EXISTS "${OPK_UI_OUTPUT}")
  file(READ "${OPK_UI_OUTPUT}" _old)
  if(_old STREQUAL _out)
    return()
  endif()
endif()

get_filename_component(_out_dir "${OPK_UI_OUTPUT}" DIRECTORY)
file(MAKE_DIRECTORY "${_out_dir}")
file(WRITE "${OPK_UI_OUTPUT}" "${_out}")
message(STATUS "OPK: embedded UI (${_length} bytes from ${_source})")
