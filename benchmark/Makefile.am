## Makefile.am for benchmark module

include $(top_srcdir)/Makefile.am.global

bin_PROGRAMS = lame lame1 lame2 lame_fast lame_batch

lame_SOURCES = lame.cpp
lame1_SOURCES = lame1.cpp
lame2_SOURCES = lame2.c
lame_fast_SOURCES = lame_fast.cpp
lame_batch_SOURCES = lame_batch.c

INCLUDES = -I$(top_srcdir)/include

LDADD = $(top_builddir)/libmp3lame/libmp3lame.la

# If C++ compiler is needed, ensure CXX is set
AM_CPPFLAGS = $(INCLUDES)