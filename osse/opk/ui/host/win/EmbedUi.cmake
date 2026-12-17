# Generates C++ translation units that return the single-file UI build.
#
#   cmake -DOPK_UI_INPUT=<index.html> -DOPK_UI_OUTPUT=<bundle.cpp>
#         -DOPK_UI_CHUNKS=<n> -P EmbedUi.cmake
#
# The HTML is exposed as opk::ui::bundleHtml() so each plugin binary links
# exactly one bundle (the shared OPK UI or a plugin-specific one).
#
# MSVC truncates string literals above ~16 KB (C2026), so the HTML is emitted as
# adjacent raw-string chunks that the compiler concatenates. It also runs out of
# heap (C1060) when a single translation unit carries the whole multi-MB bundle,
# so the chunks are spread over OPK_UI_CHUNKS translation units and joined once
# at first use. Splitting never cuts the data: the parts are concatenated back
# byte for byte.
if(NOT DEFINED OPK_UI_INPUT OR NOT DEFINED OPK_UI_OUTPUT)
  message(FATAL_ERROR "EmbedUi.cmake needs OPK_UI_INPUT and OPK_UI_OUTPUT")
endif()
if(NOT DEFINED OPK_UI_CHUNKS OR OPK_UI_CHUNKS LESS 1)
  set(OPK_UI_CHUNKS 16)
endif()

get_filename_component(_out_dir "${OPK_UI_OUTPUT}" DIRECTORY)
get_filename_component(_out_name "${OPK_UI_OUTPUT}" NAME_WE)
file(MAKE_DIRECTORY "${_out_dir}")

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

string(LENGTH "${OPK_UI_HTML}" _length)
math(EXPR _chunk_size "( ${_length} + ${OPK_UI_CHUNKS} - 1 ) / ${OPK_UI_CHUNKS}" )
if(_chunk_size LESS 1)
  set(_chunk_size 1)
endif()

# --- chunk translation units -------------------------------------------------
set(_chunk_sources)
set(_offset 0)
set(_index 0)
while(_offset LESS _length AND _index LESS OPK_UI_CHUNKS)
  string(SUBSTRING "${OPK_UI_HTML}" ${_offset} ${_chunk_size} _chunk)
  set(_chunk_out "${_out_dir}/${_out_name}_${_index}.cpp")
  list(APPEND _chunk_sources "${_chunk_out}")

  set(_chunk_src "// Generated from ${_source}. Do not edit.\n")
  string(APPEND _chunk_src "namespace opk::ui {\n\n")
  string(APPEND _chunk_src "extern const char kUiChunk${_index}[] =\n")
  # MSVC truncates single string literals above ~16 KB: emit 8000-byte pieces.
  string(LENGTH "${_chunk}" _chunk_len)
  set(_inner 0)
  while(_inner LESS _chunk_len)
    string(SUBSTRING "${_chunk}" ${_inner} 8000 _piece)
    string(APPEND _chunk_src "    R\"OPKUI(${_piece})OPKUI\"\n")
    math(EXPR _inner "${_inner} + 8000")
  endwhile()
  if(_chunk_len EQUAL 0)
    string(APPEND _chunk_src "    \"\"\n")
  endif()
  string(APPEND _chunk_src "    ;\n\n")
  string(APPEND _chunk_src "} // namespace opk::ui\n")

  if(EXISTS "${_chunk_out}")
    file(READ "${_chunk_out}" _old)
    if(NOT _old STREQUAL _chunk_src)
      file(WRITE "${_chunk_out}" "${_chunk_src}")
    endif()
  else()
    file(WRITE "${_chunk_out}" "${_chunk_src}")
  endif()

  math(EXPR _offset "${_offset} + ${_chunk_size}")
  math(EXPR _index "${_index} + 1")
endwhile()

# Empty trailing parts for the fixed chunk count (placeholder or short HTML).
while(_index LESS OPK_UI_CHUNKS)
  set(_chunk_out "${_out_dir}/${_out_name}_${_index}.cpp")
  list(APPEND _chunk_sources "${_chunk_out}")
  file(WRITE "${_chunk_out}" "// Generated from ${_source}. Do not edit.\nnamespace opk::ui {\nextern const char kUiChunk${_index}[] = \"\";\n} // namespace opk::ui\n")
  math(EXPR _index "${_index} + 1")
endwhile()

# --- main translation unit ---------------------------------------------------
math(EXPR _last "${OPK_UI_CHUNKS} - 1")
set(_out "#include \"OpkUiBundle.h\"\n#include <string>\n\n")
string(APPEND _out "// Generated from ${_source}. Do not edit.\n")
string(APPEND _out "namespace opk::ui {\n\n")
foreach(i RANGE 0 ${_last})
  string(APPEND _out "extern const char kUiChunk${i}[];\n")
endforeach()
string(APPEND _out "\nconst char* bundleHtml() noexcept\n{\n")
string(APPEND _out "    static const std::string kHtml = [] {\n")
string(APPEND _out "        std::string html;\n")
string(APPEND _out "        html.reserve(${_length});\n")
foreach(i RANGE 0 ${_last})
  string(APPEND _out "        html += kUiChunk${i};\n")
endforeach()
string(APPEND _out "        return html;\n")
string(APPEND _out "    }();\n")
string(APPEND _out "    return kHtml.c_str();\n")
string(APPEND _out "}\n\n")
string(APPEND _out "} // namespace opk::ui\n")

if(EXISTS "${OPK_UI_OUTPUT}")
  file(READ "${OPK_UI_OUTPUT}" _old)
  if(_old STREQUAL _out)
    return()
  endif()
endif()

file(WRITE "${OPK_UI_OUTPUT}" "${_out}")
message(STATUS "OPK: embedded UI (${_length} bytes from ${_source}, ${OPK_UI_CHUNKS} chunks)")
