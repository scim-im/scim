/** @file scim_x11_locales.cpp
 * UTF-8 locale names the X11 FrontEnd offers to XIM clients.
 *
 * An XIM client only connects if the server's LOCALES list contains its
 * locale name ("ll_TT.UTF-8", "ll.UTF-8", "ll_TT" or "ll"; Xlib compares
 * whole names).  Every UTF-8 locale works with every IMEngine, so the X11
 * FrontEnd offers all UTF-8 locales this system has.  There is no portable
 * way to list them, so these functions only collect candidate names; the
 * FrontEnd keeps those that setlocale () and XSupportsLocale () accept.
 */

/*
 * Smart Common Input Method
 *
 * Copyright (c) 2027 SCIM developers
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this program; if not, write to the
 * Free Software Foundation, Inc., 59 Temple Place, Suite 330,
 * Boston, MA  02111-1307  USA
 */

#ifdef HAVE_CONFIG_H
  #include <config.h>
#endif

#include <ctype.h>
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <fstream>
#include <sstream>

#include "scim_x11_locales.h"
#include "scim_x11_locale_list.h"

#ifndef SCIM_LOCALE_LIST_FILE
  #define SCIM_LOCALE_LIST_FILE "/usr/share/i18n/SUPPORTED"
#endif

#ifndef SCIM_SYSTEM_LOCALE_DIR
  #define SCIM_SYSTEM_LOCALE_DIR "/usr/share/locale"
#endif

namespace scim {

std::string
x11_normalize_utf8_locale (const std::string &name, bool assume_utf8)
{
    std::string base = name.substr (0, name.find ('@'));
    std::string::size_type dot = base.find ('.');

    if (dot != std::string::npos) {
        std::string codeset;

        for (std::string::size_type i = dot + 1; i < base.length (); ++i)
            if (base [i] != '-')
                codeset += (char) tolower ((unsigned char) base [i]);

        if (codeset != "utf8")
            return std::string ();

        base.erase (dot);
    } else if (!assume_utf8) {
        return std::string ();
    }

    if (base.empty ())
        return std::string ();

    for (std::string::size_type i = 0; i < base.length (); ++i)
        if (!isalnum ((unsigned char) base [i]) && base [i] != '_')
            return std::string ();

    return base + ".UTF-8";
}

// glibc's list: one "name/charset \" per line as glibc ships it, or one
// "name charset" per line as Debian installs it.
static void
read_locale_list (std::vector<std::string> &candidates)
{
    std::ifstream file (SCIM_LOCALE_LIST_FILE);
    std::string line;

    while (std::getline (file, line)) {
        if (line.empty () || line [0] == '#' || line.find ('=') != std::string::npos)
            continue;

        for (std::string::size_type i = 0; i < line.length (); ++i)
            if (line [i] == '/' || line [i] == '\\')
                line [i] = ' ';

        std::istringstream fields (line);
        std::string name, charset;

        if (!(fields >> name >> charset) || charset != "UTF-8")
            continue;

        name = x11_normalize_utf8_locale (name, true);
        if (!name.empty ())
            candidates.push_back (name);
    }
}

// The BSDs install each locale as a directory holding LC_CTYPE and friends.
// libc reads them from PATH_LOCALE when it is set, so do the same.
static void
read_locale_dir (std::vector<std::string> &candidates)
{
    const char *env = getenv ("PATH_LOCALE");
    std::string dir = (env && *env) ? env : SCIM_SYSTEM_LOCALE_DIR;
    DIR *dp = opendir (dir.c_str ());

    if (!dp) return;

    while (struct dirent *entry = readdir (dp)) {
        if (entry->d_name [0] == '.')
            continue;

        std::string name = x11_normalize_utf8_locale (entry->d_name, false);
        std::string ctype = dir + "/" + entry->d_name + "/LC_CTYPE";

        if (!name.empty () && access (ctype.c_str (), R_OK) == 0)
            candidates.push_back (name);
    }

    closedir (dp);
}

void
x11_get_utf8_locale_candidates (std::vector<std::string> &candidates)
{
    std::vector<std::string>::size_type before = candidates.size ();

    read_locale_list (candidates);

    if (candidates.size () == before)
        read_locale_dir (candidates);

    if (candidates.size () == before)
        for (size_t i = 0; __scim_x11_builtin_locales [i]; ++i)
            candidates.push_back (__scim_x11_builtin_locales [i]);
}

} // namespace scim
