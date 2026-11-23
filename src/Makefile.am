# Copyright (c) 2008, 2026 Maik Broemme <mbroemme@libmpq.org>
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

# Build the unified command-line utility.
bin_PROGRAMS = mpq

# Select the wide console startup object for MinGW.
if MINGW
mpq_LDFLAGS = -municode
endif

# Compiler and linker flags for libmpq.
AM_CPPFLAGS = $(LIBMPQ_CFLAGS)
LDADD = $(LIBMPQ_LIBS)

# Sources and private headers shared by Autotools and CMake.
mpq_SOURCES = \
	mpq-cli.c \
	mpq-cli.h \
	mpq-extract.c \
	mpq-extract.h \
	mpq-filesystem.c \
	mpq-filesystem.h \
	mpq-help.c \
	mpq-help.h \
	mpq-info.c \
	mpq-info.h \
	mpq-list.c \
	mpq-list.h \
	mpq-listfile.c \
	mpq-listfile.h \
	mpq-path.c \
	mpq-path.h \
	mpq-version.c \
	mpq-version.h
