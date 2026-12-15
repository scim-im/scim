MAINTAINERCLEANFILES 	= Makefile.in
EXTRA_DIST		= im-scim.version-script


# The toolkit-independent half of the module, shared with the other GTK
# versions. Reached through VPATH so the object lands here rather than
# beside the source, where the other versions' objects would collide with
# it -- they build a module of the same name.
GTK_COMMON_SRCDIR	= $(top_srcdir)/extras/immodule/gtk
VPATH			= $(srcdir):$(GTK_COMMON_SRCDIR)

AM_CPPFLAGS	= -I$(GTK_COMMON_SRCDIR) \
				  -I$(top_builddir) \
			  -I$(top_builddir)/src \
			  -I$(top_srcdir) \
			  -I$(top_srcdir)/src \
			  -I$(top_srcdir)/intl \
			  -I$(top_srcdir)/data \
			  -I$(top_srcdir)/utils/x11utils \
			  -I$(top_srcdir)/utils/candidates \
			  -I$(top_srcdir)/extras/panel \
			  -DSCIM_DATADIR=\"@SCIM_DATADIR@\" \
			  -DSCIM_LOCALEDIR=\"@SCIM_LOCALEDIR@\" \
			  -DSCIM_SYSCONFDIR=\"@SCIM_SYSCONFDIR@\" \
			  -DSCIM_LIBEXECDIR=\"@SCIM_LIBEXECDIR@\" \
			  -DSCIM_ICONDIR=\"@SCIM_ICONDIR@\" \
			  -DSCIM_MODULE_PATH=\"@SCIM_MODULE_PATH@\" \
			  -DSCIM_TEMPDIR=\"@SCIM_TEMPDIR@\" \
			  -DSCIM_KEYBOARD_ICON_FILE=\"@SCIM_ICONDIR@/keyboard.png\"

if SCIM_BUILD_GTK2_IMMODULE
CONFIG_GTK2_IMMODULE = im-scim.la
endif

if SCIM_BUILD_X11_UTILS
X11_UTILS=$(top_builddir)/utils/x11utils/libscim-x11utils@SCIM_EPOCH@.la
endif

# Draw the lookup table in-process with the Cairo candidate renderer. GTK2 has
# no popover, so the X11 window is the renderer here and this follows the X11
# backend rather than the core.
if SCIM_BUILD_CANDIDATES
CANDIDATES_CFLAGS = -DSCIM_HAS_CANDIDATES \
		    @CAIRO_CFLAGS@ @CAIRO_XLIB_CFLAGS@
CANDIDATES_LIBS   = $(top_builddir)/utils/candidates/libscim-candidates-x11@SCIM_EPOCH@.la \
		    @CAIRO_LIBS@ @CAIRO_XLIB_LIBS@
endif

# Let Plasma draw the candidates instead, when a kimpanel widget is there.
if SCIM_BUILD_KIMPANEL
KIMPANEL_CFLAGS   = -DSCIM_HAS_KIMPANEL \
		    @DBUS_CFLAGS@
KIMPANEL_LIBS     = $(top_builddir)/utils/candidates/libscim-candidates-kimpanel@SCIM_EPOCH@.la \
		    @DBUS_LIBS@
endif

if SCIM_LD_VERSION_SCRIPT
LD_VERSION_SCRIPT_OPTION="-Wl,--version-script=$(srcdir)/im-scim.version-script"
endif

noinst_HEADERS = gtkimcontextscim.h

moduledir = @GTK2_IM_MODULEDIR@

module_LTLIBRARIES = $(CONFIG_GTK2_IMMODULE)

im_scim_la_SOURCES = gtkimcontextscim.cpp imscim.cpp
nodist_im_scim_la_SOURCES = scimgtkimcommon.cpp

AM_CXXFLAGS = @GTK2_CFLAGS@ $(CANDIDATES_CFLAGS) $(KIMPANEL_CFLAGS)
AM_CFLAGS   = @GTK2_CFLAGS@ $(CANDIDATES_CFLAGS) $(KIMPANEL_CFLAGS)

im_scim_la_LDFLAGS = -rpath $(moduledir) \
		     -avoid-version \
		     -module \
		     $(LD_VERSION_SCRIPT_OPTION) \
		     @GTK2_LIBS@

im_scim_la_LIBADD  = $(top_builddir)/src/libscim@SCIM_EPOCH@.la $(X11_UTILS) $(CANDIDATES_LIBS) $(KIMPANEL_LIBS)

include $(top_srcdir)/dlopen-module.am
