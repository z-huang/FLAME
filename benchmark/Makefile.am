## Makefile.am for benchmark module

include $(top_srcdir)/Makefile.am.global

bin_PROGRAMS = benchmark

benchmark_SOURCES = main.cpp

INCLUDES = -I$(top_srcdir)/include

LDADD = $(top_builddir)/libmp3lame/libmp3lame.la

# If C++ compiler is needed, ensure CXX is set
AM_CPPFLAGS = $(INCLUDES)