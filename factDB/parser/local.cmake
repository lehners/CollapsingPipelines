# ---------------------------------------------------------------------------
# FACTDB (adapted from imlab)
# ---------------------------------------------------------------------------

# ---------------------------------------------------------------------------
# Bison & Flex
# ---------------------------------------------------------------------------

# Register flex and bison output
set(PARSER_SCANNER_OUT     "${CMAKE_SOURCE_DIR}/factDB/parser/gen/scanner.cc")
set(PARSER_PARSER_OUT      "${CMAKE_SOURCE_DIR}/factDB/parser/gen/parser.cc")
set(PARSER_PARSER_HDR      "${CMAKE_SOURCE_DIR}/factDB/parser/gen/parser.h")

# Build products, not tracked (.gitignore). Remove empty leftovers so that the command below regenerates them.
file(MAKE_DIRECTORY "${CMAKE_SOURCE_DIR}/factDB/parser/gen")
foreach(_parser_out "${PARSER_SCANNER_OUT}" "${PARSER_PARSER_OUT}" "${PARSER_PARSER_HDR}")
    if(EXISTS "${_parser_out}")
        file(SIZE "${_parser_out}" _parser_out_size)
        if(_parser_out_size EQUAL 0)
            file(REMOVE "${_parser_out}")
        endif()
    endif()
endforeach()

# Generate parser & scanner.
#
# add_custom_command(OUTPUT ...), not add_custom_target(COMMAND ...): a custom target is always out of date and
# would rerun bison and flex (and so recompile and relink) on every build.
add_custom_command(
        OUTPUT "${PARSER_PARSER_OUT}" "${PARSER_PARSER_HDR}" "${PARSER_SCANNER_OUT}"
        COMMAND ${BISON_EXECUTABLE}
        --defines=${PARSER_PARSER_HDR}
        --output=${PARSER_PARSER_OUT}
        --report=state
        --report-file=${CMAKE_BINARY_DIR}/parser_bison.log
        "${CMAKE_SOURCE_DIR}/factDB/parser/parser.y"
        COMMAND ${FLEX_EXECUTABLE}
        --outfile=${PARSER_SCANNER_OUT}
        "${CMAKE_SOURCE_DIR}/factDB/parser/scanner.l"
        DEPENDS "${CMAKE_SOURCE_DIR}/factDB/parser/parser.y"
        "${CMAKE_SOURCE_DIR}/factDB/parser/scanner.l"
        COMMENT "Generating parser and scanner (bison/flex)"
        VERBATIM)

# Keeps `add_dependencies(factDB parser)` in the top-level CMakeLists.txt working.
add_custom_target(parser DEPENDS "${PARSER_PARSER_OUT}" "${PARSER_PARSER_HDR}" "${PARSER_SCANNER_OUT}")
add_dependencies(parser fmt::fmt)
