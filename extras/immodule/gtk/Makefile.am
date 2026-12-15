MAINTAINERCLEANFILES	= Makefile.in

# This directory builds nothing. It holds the toolkit-independent half of the
# immodule, which gtk2/, gtk3/ and gtk4/ each compile against their own GTK,
# and distributing it from here is what keeps it in the tarball: those
# directories reach it through VPATH, and their distdir rule copies from
# $(srcdir), which a VPATH hit is not.
EXTRA_DIST		= scimgtkimcommon.cpp scimgtkimcommon.h
