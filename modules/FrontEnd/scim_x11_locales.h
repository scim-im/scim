/** @file scim_x11_locales.h
 * UTF-8 locale names the X11 FrontEnd offers to XIM clients.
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

#pragma once

#include <string>
#include <vector>

namespace scim {

/*
 * Return NAME in the form an XIM client asks for it, "ll_TT.UTF-8", or an
 * empty string if NAME is not a UTF-8 locale.  The "@modifier" is dropped.
 * A NAME without a codeset counts as UTF-8 only if ASSUME_UTF8 is true.
 */
std::string x11_normalize_utf8_locale (const std::string &name, bool assume_utf8);

/*
 * Append the UTF-8 locale names this system may have, in the form above.
 * They are only candidates: the caller still has to test each of them.
 * The first source that gives any names is used:
 *   1. glibc's list of supported locales (SCIM_LOCALE_LIST_FILE), as glibc
 *      ships it or as Debian installs it;
 *   2. the locale directories of the BSDs (PATH_LOCALE, or
 *      SCIM_SYSTEM_LOCALE_DIR), which hold every installed locale;
 *   3. the built-in copy of glibc's list.
 */
void x11_get_utf8_locale_candidates (std::vector<std::string> &candidates);

} // namespace scim
