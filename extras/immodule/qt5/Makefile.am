MAINTAINERCLEANFILES	= Makefile.in
CLEANFILES		= moc_scimqtinputcontext.cpp

# The plugin source is shared with the other Qt version and lives in ../qt.
# Reaching it through VPATH, rather than naming the path in _SOURCES, is what
# keeps the object in this directory: automake derives the object path from the
# source path, so a ../qt/... source would put both versions' objects at the
# same place. Whichever built last would win, and the other would link an
# object compiled against the wrong Qt headers -- QMouseEvent alone changed
# layout between 5 and 6, and nothing in the link would object.
QT_SRCDIR		= $(top_srcdir)/extras/immodule/qt
VPATH			= $(srcdir):$(QT_SRCDIR)

AM_CPPFLAGS	= -I$(top_builddir) \
				  -I$(top_builddir)/src \
				  -I$(top_srcdir) \
				  -I$(top_srcdir)/src \
				  -I$(top_srcdir)/intl \
				  -DSCIM_DATADIR=\"@SCIM_DATADIR@\" \
				  -DSCIM_LOCALEDIR=\"@SCIM_LOCALEDIR@\" \
				  -DSCIM_SYSCONFDIR=\"@SCIM_SYSCONFDIR@\" \
				  -DSCIM_LIBEXECDIR=\"@SCIM_LIBEXECDIR@\" \
				  -DSCIM_ICONDIR=\"@SCIM_ICONDIR@\" \
				  -DSCIM_MODULE_PATH=\"@SCIM_MODULE_PATH@\" \
				  -DSCIM_TEMPDIR=\"@SCIM_TEMPDIR@\" \
				  -DSCIM_KEYBOARD_ICON_FILE=\"@SCIM_ICONDIR@/keyboard.png\"

if SCIM_BUILD_QT5_IMMODULE
CONFIG_QT5_IMMODULE = libscimqtinputcontextplugin.la
endif

# Draw the lookup table in-process with the Cairo candidate renderer, blitted
# into a QtGui QRasterWindow. Links the core lib only (the window is the
# surface); QtGui is already pulled in by @QT5_LIBS@.
#
# Follows the core rather than the X11 backend: Qt owns the surface either way,
# so this works on a Wayland-only build where there is no X11 backend at all.
if SCIM_BUILD_CANDIDATES_CORE
CANDIDATES_CFLAGS = -DSCIM_HAS_CANDIDATES \
		    -I$(top_srcdir)/utils/candidates \
		    @CAIRO_CFLAGS@
CANDIDATES_LIBS   = $(top_builddir)/utils/candidates/libscim-candidates@SCIM_EPOCH@.la \
		    @CAIRO_LIBS@
endif

# Let Plasma draw the candidates instead, when a kimpanel widget is there.
if SCIM_BUILD_KIMPANEL
KIMPANEL_CFLAGS   = -DSCIM_HAS_KIMPANEL \
		    -I$(top_srcdir)/utils/candidates \
		    @DBUS_CFLAGS@
KIMPANEL_LIBS     = $(top_builddir)/utils/candidates/libscim-candidates-kimpanel@SCIM_EPOCH@.la \
		    @DBUS_LIBS@
endif

moduledir = @QT5_IM_MODULEDIR@

module_LTLIBRARIES = $(CONFIG_QT5_IMMODULE)

# AM_ rather than per-target flags, and deliberately: per-target flags make
# automake compile through an explicit rule that looks for the source in
# $(srcdir) with a shell test, which no VPATH entry can satisfy. This directory
# builds one library, so there is nothing for per-target flags to distinguish.
AM_CXXFLAGS = @QT5_CFLAGS@ -fPIC $(CANDIDATES_CFLAGS) $(KIMPANEL_CFLAGS)
AM_CFLAGS   = @QT5_CFLAGS@ -fPIC $(CANDIDATES_CFLAGS) $(KIMPANEL_CFLAGS)

# nodist_ for a source that very much exists: it is shipped from ../qt, whose
# Makefile.am distributes it. Listed as a distributed source here, this
# directory's distdir rule would copy it out of $(srcdir) -- and a VPATH hit is
# not in $(srcdir), so "make dist" would fail.
nodist_libscimqtinputcontextplugin_la_SOURCES = scimqtinputcontext.cpp \
						moc_scimqtinputcontext.cpp

libscimqtinputcontextplugin_la_LDFLAGS = -rpath $(moduledir) \
				  -avoid-version -no-undefined -module \
				  @QT5_LIBS@

libscimqtinputcontextplugin_la_LIBADD = $(top_builddir)/src/libscim@SCIM_EPOCH@.la $(CANDIDATES_LIBS) $(KIMPANEL_LIBS)

# moc gets the compiler's include paths so QT_VERSION and the feature macros
# reach it from qglobal.h, matching what the compiler sees. Without them moc
# cannot resolve the Qt includes and quietly parses on with those macros
# undefined -- a #if guarding a slot then drops it from the metaobject while
# the compiler keeps it, with no diagnostic from either.
#
# On the Makefile too, since that is where those flags arrive: a Qt upgrade
# moves the versioned include paths, and the header alone would not say so.
moc_scimqtinputcontext.cpp: $(QT_SRCDIR)/scimqtinputcontext.h \
			    $(QT_SRCDIR)/scim.json Makefile
	$(AM_V_GEN) @QT5_MOC@ @QT5_MOC_CFLAGS@ -I$(QT_SRCDIR) \
		$(QT_SRCDIR)/scimqtinputcontext.h -o $@

include $(top_srcdir)/dlopen-module.am
