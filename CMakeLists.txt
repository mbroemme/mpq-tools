# Copyright (c) 2026 Maik Broemme <mbroemme@libmpq.org>
#
# This file is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 2 of the License, or
# (at your option) any later version.
#
# This file is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this file; if not, see <https://www.gnu.org/licenses/>.

# Require CMake 3.21 or newer and initialize the C-only utility.
# Keep the package version synchronized with AC_INIT in configure.ac.
cmake_minimum_required(VERSION 3.21)
project(mpq-tools VERSION 0.5.0 LANGUAGES C)

# Native Windows/MSVC frontend. Autotools is canonical for Unix and MinGW-w64.
if(NOT CMAKE_C_COMPILER_ID STREQUAL "MSVC")
    message(FATAL_ERROR
        "CMake requires MSVC. "
        "Use Autotools for Unix and MinGW-w64 builds."
    )
endif()

# Regenerate the build when the canonical Automake manifest changes.
set(source_manifest "${CMAKE_CURRENT_SOURCE_DIR}/src/Makefile.am")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${source_manifest}"
)

# Normalize Windows checkout line endings before parsing.
file(READ "${source_manifest}" source_text)
string(REPLACE "\r\n" "\n" source_text "${source_text}")

# Adapt libmpq's parse_native_sources to require one mpq-tools assignment.
string(REGEX MATCHALL
    "(^|\n)[ \t]*mpq_SOURCES[ \t]*[+:?]*="
    assignments
    "${source_text}"
)
list(LENGTH assignments assignment_count)
if(NOT assignment_count EQUAL 1)
    message(FATAL_ERROR "Expected one mpq_SOURCES assignment in src/Makefile.am")
endif()

# A backslash continues every line except the final source entry.
string(CONCAT source_pattern
    "(^|\n)mpq_SOURCES[ \t]*=[ \t]*\\\\\n"
    "([ \t]+mpq-[a-z0-9-]+\\.[ch][ \t]*\\\\\n)*"
    "[ \t]+mpq-[a-z0-9-]+\\.[ch][ \t]*(\n|$)"
)
string(REGEX MATCH "${source_pattern}" source_block "${source_text}")
if(NOT source_block)
    message(FATAL_ERROR "Cannot parse mpq_SOURCES in src/Makefile.am")
endif()

# Reject an indented orphan line after an otherwise valid prefix.
string(FIND "${source_text}" "${source_block}" block_position)
string(LENGTH "${source_block}" block_length)
math(EXPR tail_position "${block_position} + ${block_length}")
string(SUBSTRING "${source_text}" ${tail_position} -1 source_tail)
if(source_tail MATCHES "^[ \t]+[^ \t\n]")
    message(FATAL_ERROR "Incomplete mpq_SOURCES assignment in src/Makefile.am")
endif()

# Reject duplicate entries before resolving paths.
string(REGEX MATCHALL "mpq-[a-z0-9-]+\\.[ch]" sources "${source_block}")
set(unique_sources "${sources}")
list(REMOVE_DUPLICATES unique_sources)
if(NOT sources STREQUAL unique_sources)
    message(FATAL_ERROR "Duplicate source in mpq_SOURCES")
endif()

# Resolve paths relative to the source root and verify each file exists.
list(TRANSFORM sources PREPEND "src/")
foreach(source IN LISTS sources)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${source}" OR
       IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/${source}")
        message(FATAL_ERROR "Missing native source: ${source}")
    endif()
endforeach()

# Validate the inventory without using it to populate the executable target.
file(GLOB native_files
    LIST_DIRECTORIES false
    RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}"
    "src/*.c"
    "src/*.h"
)
set(inventory "${sources}")
list(SORT native_files)
list(SORT inventory)
if(NOT native_files STREQUAL inventory)
    message(FATAL_ERROR "mpq_SOURCES does not cover the native sources and private headers in src")
endif()

# Find the public libmpq header and native import library.
find_path(LIBMPQ_INCLUDE_DIR NAMES libmpq/mpq.h REQUIRED)
find_library(LIBMPQ_LIBRARY NAMES libmpq REQUIRED)

# Generate the VERSION definition used by the common sources. Keep the header
# apart from an Autotools config.h, including in an in-source CMake build.
set(config_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(CONFIGURE
    OUTPUT "${config_dir}/config.h"
    CONTENT "#define VERSION \"@PROJECT_VERSION@\"\n"
    @ONLY
)

# Compiler settings for the native utility.
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_compile_options(/utf-8)
add_compile_definitions(_CRT_SECURE_NO_WARNINGS)

# Build the unified command-line utility from the canonical native sources.
add_executable(mpq-tools-cli ${sources})
set_target_properties(mpq-tools-cli PROPERTIES
    OUTPUT_NAME mpq
)

target_include_directories(mpq-tools-cli PRIVATE
    "${config_dir}"
    "${LIBMPQ_INCLUDE_DIR}"
)
target_link_libraries(mpq-tools-cli PRIVATE "${LIBMPQ_LIBRARY}")

# Install the native command-line utility.
include(GNUInstallDirs)
install(TARGETS mpq-tools-cli
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
)

# Keep the CMake installation aligned with the Autotools manual installation.
install(FILES docs/man1/mpq.1
    DESTINATION "${CMAKE_INSTALL_MANDIR}/man1"
)
