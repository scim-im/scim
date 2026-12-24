/** @file scim_atomic_file.h
 *  Replace a file's contents atomically. Private: not installed.
 */

/*
 * Smart Common Input Method
 *
 * Copyright (c) 2026 Tz-Huan Huang <tzhuan@gmail.com>
 *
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

#include <atomic>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <ctime>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "scim_types.h"

#ifndef PATH_MAX
#define PATH_MAX 4096                   // GNU/Hurd has no fixed limit
#endif

namespace scim {

// Follows a chain of symbolic links at the last path component, so a dotfile
// manager's link stays a link and the file it points to is the one replaced,
// even when that file does not exist yet. Symlinked directories need no such
// care: a rename within them works through the link.
static inline String
scim_atomic_file_resolve (const String &file)
{
    String target = file;

    for (int depth = 0; depth < 40; ++depth) {
        char buf [PATH_MAX];
        ssize_t n = readlink (target.c_str (), buf, sizeof (buf) - 1);
        if (n < 0)
            break;                      // not a link, or it does not exist

        String link (buf, (size_t) n);
        if (link [0] != '/') {
            String::size_type slash = target.rfind ('/');
            if (slash != String::npos)
                link = target.substr (0, slash + 1) + link;
        }
        target = link;
    }

    return target;
}

static inline bool
scim_atomic_file_write_all (int fd, const String &content)
{
    const char *p = content.data ();
    size_t left = content.size ();

    while (left > 0) {
        ssize_t n = write (fd, p, left);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        p += n;
        left -= (size_t) n;
    }

    return fsync (fd) == 0;
}

// The non-atomic fallback: truncate and rewrite the file itself.
static inline bool
scim_atomic_file_write_in_place (const String &file, const String &content)
{
    int fd = open (file.c_str (), O_WRONLY | O_TRUNC | O_CLOEXEC);
    if (fd < 0)
        return false;

    bool ok = scim_atomic_file_write_all (fd, content);
    if (close (fd) != 0)
        ok = false;
    return ok;
}

// Writes content to a temporary file beside file and renames it over file
// once it is complete and synced, so a full disk, a crash or a concurrent
// reader sees either the old contents or the new ones, never a truncated
// file.
//
// - A file the user made read-only is left alone, as a plain write would.
// - An existing file keeps its permission bits; a new one gets 0666 & ~umask.
//   It also keeps its owner when the writer may set it (root saving a user's
//   config with sudo), so the user can still save it afterwards.
// - Symbolic links at the last component are followed (see above).
// - The temporary file is created with O_EXCL under a name unique to this
//   call, so concurrent writers, even in other PID namespaces, never share or
//   remove each other's temporary file.
// - Where a writable file cannot be replaced (a directory the user cannot
//   create files in, a bind-mounted file, another user's file in a sticky
//   directory), it is still written in place, as before, though without the
//   atomicity.
//
// Header-only on purpose: libscim and the config modules share it without
// adding a symbol to libscim's ABI.
static inline bool
scim_write_file_atomically (const String &file, const String &content)
{
    static std::atomic<unsigned long> counter (0);

    String target = scim_atomic_file_resolve (file);

    struct stat st;
    bool existed = (stat (target.c_str (), &st) == 0);

    if (existed && access (target.c_str (), W_OK) != 0)
        return false;

    String::size_type slash = target.rfind ('/');
    String dir  = (slash == String::npos) ? String () : target.substr (0, slash + 1);
    String base = (slash == String::npos) ? target : target.substr (slash + 1);

    // Hidden, so a file left behind by a crash does not look like a config.
    String tmp;
    int fd = -1;
    for (int attempt = 0; attempt < 100 && fd < 0; ++attempt) {
        struct timespec now;
        clock_gettime (CLOCK_REALTIME, &now);

        char suffix [96];
        snprintf (suffix, sizeof (suffix), ".%ld.%lu.%ld.tmp",
                  (long) getpid (), counter.fetch_add (1),
                  (long) now.tv_nsec);

        tmp = dir + "." + base + suffix;
        fd = open (tmp.c_str (), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
        if (fd < 0 && errno != EEXIST)
            break;
    }

    if (fd < 0) {
        if (!existed || (errno != EACCES && errno != EPERM))
            return false;

        return scim_atomic_file_write_in_place (target, content);
    }

    bool ok = true;

    // open () applied the umask; an existing file keeps the mode it had.
    // Ownership is restored only where permitted, so a failure is ignored.
    if (existed) {
        if ((st.st_uid != geteuid () || st.st_gid != getegid ()) &&
            fchown (fd, st.st_uid, st.st_gid) != 0) {
            // not permitted: keep the writer's ownership
        }
        if (fchmod (fd, st.st_mode & 07777) != 0)
            ok = false;
    }

    if (ok && !scim_atomic_file_write_all (fd, content))
        ok = false;
    if (close (fd) != 0)
        ok = false;
    if (!ok) {
        unlink (tmp.c_str ());
        return false;
    }

    if (rename (tmp.c_str (), target.c_str ()) != 0) {
        int err = errno;
        unlink (tmp.c_str ());

        // The file cannot be replaced, though it may still be writable: it
        // is a mount point itself (EBUSY, EXDEV), or another user's file in
        // a sticky directory (EPERM).
        if (existed && (err == EBUSY || err == EXDEV || err == EPERM))
            return scim_atomic_file_write_in_place (target, content);
        return false;
    }

    return true;
}

} // namespace scim
