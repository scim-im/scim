## Makefile.am -- Process this file with automake to produce Makefile.in
##
## libscim-candidates: the candidate UI, split into a surface-agnostic core plus
## per-surface backends, and one delegated backend that draws nothing at all:
##
##   libscim-candidates           core draw/model/theme (cairo+pango) -- private
##   libscim-candidates-x11       X11 cairo-xlib override-redirect     -- private
##   libscim-candidates-kimpanel  KDE kimpanel over D-Bus              -- private
##   libscim-candidates-wayland   input-popup-surface-v2 backend       -- noinst
##
## The core, X11 and kimpanel backends are shared libraries so the GTK/Qt IM
## modules can link them: an IM module is its own frontend and picks a
## candidate UI in-process. They are private to SCIM, so they go unversioned
## into $(SCIM_LIBEXECDIR) rather than $(libdir), and libtool records that
## directory in the RUNPATH of everything linking them. The Wayland backend stays a convenience library
## pulled into wayland.so, because it must share the single copy of the vendored
## protocol glue (the wl_interface globals) with it; it is also daemon-only, so
## it never needs to be installed.
##
## kimpanel is the odd one out: it hands the state to Plasma and has no surface,
## so it needs neither cairo nor the core, only libdbus. It is display-agnostic
## (D-Bus is DE-level), which is why either frontend can select it.

MAINTAINERCLEANFILES	= Makefile.in
CLEANFILES		= *.bak

AM_CPPFLAGS	= -I$(top_builddir) \
			  -I$(top_builddir)/src \
			  -I$(top_srcdir) \
			  -I$(top_srcdir)/src \
			  @CAIRO_CFLAGS@

# The headers are not installed: the libraries serve SCIM's own IM modules
# and are no public API, and no pkg-config file describes their cairo, pango,
# X11 and D-Bus dependencies.
noinst_HEADERS		= scim_candidates.h \
			  scim_candidates_sink.h \
			  scim_candidates_wayland.h \
			  scim_candidates_x11.h \
			  scim_kimpanel_agent.h

scimlibexecdir		= @SCIM_LIBEXECDIR@
scimlibexec_LTLIBRARIES	= $(CANDIDATES_CORE_LIB) \
			  $(CANDIDATES_X11_LIB) \
			  $(CANDIDATES_KIMPANEL_LIB)

# --- core renderer (private): surface-agnostic draw/model/theme ---
#
# Drawn into by the backends below, so it is built only when one of them is:
# on its own it renders to nobody.
if SCIM_BUILD_CANDIDATES_CORE
CANDIDATES_CORE_LIB	= libscim-candidates@SCIM_EPOCH@.la
endif

libscim_candidates@SCIM_EPOCH@_la_SOURCES = scim_candidates.cpp
libscim_candidates@SCIM_EPOCH@_la_LDFLAGS = \
			  -avoid-version \
			  -export-dynamic \
			  @LIBTOOL_EXPORT_OPTIONS@ \
			  @LTLIBINTL@ \
			  @CAIRO_LIBS@
libscim_candidates@SCIM_EPOCH@_la_LIBADD  = $(top_builddir)/src/libscim@SCIM_EPOCH@.la

# --- X11 surface backend (private): core + cairo-xlib + X ---
if SCIM_BUILD_CANDIDATES
CANDIDATES_X11_LIB	= libscim-candidates-x11@SCIM_EPOCH@.la
endif
libscim_candidates_x11@SCIM_EPOCH@_la_SOURCES  = scim_candidates_x11.cpp
libscim_candidates_x11@SCIM_EPOCH@_la_CPPFLAGS = $(AM_CPPFLAGS) @CAIRO_XLIB_CFLAGS@ @X_CFLAGS@ @XRANDR_CFLAGS@
libscim_candidates_x11@SCIM_EPOCH@_la_LDFLAGS  = \
			  -avoid-version \
			  -export-dynamic \
			  @LIBTOOL_EXPORT_OPTIONS@ \
			  @LTLIBINTL@ \
			  @CAIRO_LIBS@ @CAIRO_XLIB_LIBS@ @X_LIBS@ @XRANDR_LIBS@
libscim_candidates_x11@SCIM_EPOCH@_la_LIBADD   = \
			  libscim-candidates@SCIM_EPOCH@.la \
			  $(top_builddir)/src/libscim@SCIM_EPOCH@.la

# --- kimpanel delegated backend (private): libdbus only, no surface ---
#
# Loop-agnostic on purpose: connection_number () plus process_events () suit the
# frontends' select () loop and a toolkit main loop (g_unix_fd_add,
# QSocketNotifier) alike, so a host integrates it without a D-Bus main loop.
if SCIM_BUILD_KIMPANEL
CANDIDATES_KIMPANEL_LIB	   = libscim-candidates-kimpanel@SCIM_EPOCH@.la
endif
libscim_candidates_kimpanel@SCIM_EPOCH@_la_SOURCES  = scim_kimpanel_agent.cpp
libscim_candidates_kimpanel@SCIM_EPOCH@_la_CPPFLAGS = $(AM_CPPFLAGS) @DBUS_CFLAGS@
libscim_candidates_kimpanel@SCIM_EPOCH@_la_LDFLAGS  = \
			  -avoid-version \
			  -export-dynamic \
			  @LIBTOOL_EXPORT_OPTIONS@ \
			  @LTLIBINTL@ \
			  @DBUS_LIBS@
libscim_candidates_kimpanel@SCIM_EPOCH@_la_LIBADD   = \
			  $(top_builddir)/src/libscim@SCIM_EPOCH@.la

# --- Wayland surface backend (convenience, pulled into wayland.so) ---
#
# Needs the core, so it follows it: --disable-candidates leaves the core
# unbuilt, and this would otherwise still be built and link against it.
if SCIM_BUILD_CANDIDATES_WAYLAND
noinst_LTLIBRARIES	= libscim-candidates-wayland.la
libscim_candidates_wayland_la_SOURCES  = scim_candidates_wayland.cpp
libscim_candidates_wayland_la_CPPFLAGS = $(AM_CPPFLAGS) @WAYLAND_CFLAGS@ \
					 -I$(top_builddir)/protocols
libscim_candidates_wayland_la_LIBADD   = libscim-candidates@SCIM_EPOCH@.la \
					 @CAIRO_LIBS@ @WAYLAND_LIBS@
endif

noarchive_LIBS		= $(scimlibexec_LTLIBRARIES)
noarchive_DIR		= $(scimlibexecdir)
include $(top_srcdir)/shared-lib.am
