/*
 * Smart Common Input Method
 * 
 * Copyright (c) 2002-2005 James Su <suzhe@tsinghua.org.cn>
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
 *
 * $Id: scim.cpp,v 1.51 2005/06/15 00:19:08 suzhe Exp $
 *
 */

#define Uses_SCIM_FRONTEND_MODULE
#define Uses_SCIM_IMENGINE_MODULE
#define Uses_SCIM_BACKEND
#define Uses_SCIM_CONFIG_PATH
#define Uses_SCIM_TRANSACTION
#define Uses_C_LOCALE
#include "scim_private.h"
#include <scim.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <signal.h>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <atomic>
#include <functional>
#include <mutex>
#include <thread>

using namespace scim;
using std::cout;
using std::cerr;
using std::endl;

// Set by SIGTERM, SIGINT or SIGHUP: whoever started us -- the user, a script,
// ibus-daemon stopping the relay -- wants SCIM to end. The child we wait for
// is stopped by the kernel when we go (see scim_launch ()), so all that is
// left to us is to stop supervising, and to let go of the -d backend.
static volatile sig_atomic_t _stop_requested = 0;

static void stop_handler (int)
{
    _stop_requested = 1;
}

static void install_stop_handlers ()
{
    struct sigaction sa;
    memset (&sa, 0, sizeof (sa));
    sa.sa_handler = stop_handler;
    sigemptyset (&sa.sa_mask);
    // No SA_RESTART: the signal has to interrupt the waitpid () in
    // scim_launch (), or we would only notice once the child exited.
    sa.sa_flags = 0;

    sigaction (SIGTERM, &sa, 0);
    sigaction (SIGINT,  &sa, 0);
    sigaction (SIGHUP,  &sa, 0);
}

// Run @launch (which blocks until the child exits, returning its status). When
// @supervise is set, restart a crashed child with exponential backoff; a clean
// exit (status 0) stops supervision. Without @supervise, run once and return.
// Either way a termination signal ends it, as a clean exit.
//
// Supervision is meant for a child that ran and then crashed. A child that dies
// immediately, every time, is failing for a reason no restart can mend -- an
// unusable launcher, a FrontEnd that cannot initialize -- and in daemon mode we
// have already backgrounded ourselves, so respawning it would go on unseen for
// the life of the session. Give up after a few such failures instead.
static int run_supervised (bool supervise, const std::function<int ()> &launch)
{
    // Shorter than this counts as "died immediately" rather than "crashed".
    const time_t MIN_UPTIME = 3;
    // Consecutive immediate failures tolerated before giving up.
    const int    MAX_RAPID_FAILURES = 5;

    unsigned backoff = 1;
    int      rapid_failures = 0;

    for (;;) {
        if (_stop_requested)
            return 0;

        time_t start = time (0);
        int rc = launch ();
        // Checked before anything reads rc: the signal interrupted the wait,
        // so rc says nothing about how the child is doing.
        if (_stop_requested) {
            cerr << "SCIM: stopping on a signal.\n";
            return 0;
        }
        if (!supervise)
            return rc;
        if (rc == 0) {
            cerr << "SCIM: supervised child exited cleanly; stopping.\n";
            return 0;
        }

        // scim_launch () reports 127 when it could not execute the launcher at
        // all. That is a missing or unusable binary, identical on every retry.
        if (rc == 127) {
            cerr << "SCIM: the SCIM launcher could not be executed; giving up.\n";
            return rc;
        }

        if (time (0) - start >= MIN_UPTIME) {
            backoff = 1;   // ran a while before dying: reset the backoff
            rapid_failures = 0;
        } else if (++rapid_failures >= MAX_RAPID_FAILURES) {
            cerr << "SCIM: supervised child failed " << rapid_failures
                 << " times without staying up (rc=" << rc << "); giving up.\n";
            return rc;
        }

        cerr << "SCIM: supervised child died (rc=" << rc << "); restarting in "
             << backoff << "s.\n";
        sleep (backoff);
        if (backoff < 30)
            backoff *= 2;
    }
}

// Whether anything is listening on the backend socket. Answers "is a backend
// already running", i.e. whether we need to launch one.
bool check_socket_frontend ()
{
    SocketAddress address;
    SocketClient client;

    uint32 magic;

    address.set_address (scim_get_default_socket_frontend_address ());

    if (!client.connect (address))
        return false;

    if (!scim_socket_open_connection (magic,
                                      String ("ConnectionTester"),
                                      String ("SocketFrontEnd"),
                                      client,
                                      1000)) {
        return false;
    }

    return true;
}

// Taken around "is the backend up, and if not, launch it", which both the
// supervisor and the watcher below do, so that they cannot both launch one.
static std::mutex _backend_mutex;

// Set once the watcher is told to stop, so a relaunch it has under way stops
// waiting for the backend instead of holding up our exit.
static std::atomic<bool> _backend_watch_stopping (false);

static bool stopping ()
{
    return _stop_requested || _backend_watch_stopping;
}

// Under -d the shared backend is a daemon of its own rather than a child we
// wait for, so nothing noticed when it crashed: the worker kept running with
// no engines until the session ended. Hold a probe connection to it -- the
// backend never writes to one, so it turns readable only when the backend goes
// -- and bring the backend back through @ensure. The worker's SocketIMEngine
// reconnects by itself. Like run_supervised (), give up on a backend that
// keeps dying at once. Returns when @wake_fd turns readable.
static void watch_backend (int wake_fd, std::function<bool ()> ensure)
{
    const time_t MIN_UPTIME = 3;
    const int    MAX_RAPID_FAILURES = 5;

    unsigned backoff = 1;
    int      rapid_failures = 0;

    for (;;) {
        time_t start = time (0);

        SocketAddress address (scim_get_default_socket_frontend_address ());
        SocketClient client;
        uint32 magic;

        struct pollfd fds [2] = { { -1, POLLIN, 0 }, { wake_fd, POLLIN, 0 } };
        if (client.connect (address) &&
            scim_socket_open_connection (magic, String ("SocketFrontEndProbe"),
                                         String ("SocketFrontEnd"), client, 1000)) {
            fds [0].fd = client.get_id ();
            // Not for the workers we fork: theirs would hold it open too.
            fcntl (fds [0].fd, F_SETFD, FD_CLOEXEC);
        }

        // Without a connection, only see whether we are being stopped.
        while (poll (fds, 2, fds [0].fd >= 0 ? -1 : 0) < 0 && errno == EINTR)
            ;
        if (fds [1].revents)
            return;
        client.close ();

        if (time (0) - start >= MIN_UPTIME) {
            backoff = 1;
            rapid_failures = 0;
        } else if (++rapid_failures >= MAX_RAPID_FAILURES) {
            cerr << "SCIM: the socket backend failed " << rapid_failures
                 << " times without staying up; no longer relaunching it.\n";
            return;
        }

        // Wait even after a long run: at logout the backend is stopped along
        // with us, and the signal that stops us can come a moment later.
        fds [0].fd = -1;
        while (poll (fds, 2, backoff * 1000) < 0 && errno == EINTR)
            ;
        if (fds [1].revents || stopping ())
            return;
        if (rapid_failures && backoff < 30)
            backoff *= 2;

        cerr << "SCIM: the socket backend is gone; relaunching it.\n";
        ensure ();
    }
}

class BackendWatcher
{
    int         m_wake [2] = { -1, -1 };
    std::thread m_thread;

public:
    void start (const std::function<bool ()> &ensure) {
        if (pipe (m_wake) < 0)
            return;
        fcntl (m_wake [0], F_SETFD, FD_CLOEXEC);
        fcntl (m_wake [1], F_SETFD, FD_CLOEXEC);
        // Stop signals must keep landing on the supervisor's thread, where
        // they interrupt the wait for the worker.
        sigset_t stop, old;
        sigemptyset (&stop);
        sigaddset (&stop, SIGTERM);
        sigaddset (&stop, SIGINT);
        sigaddset (&stop, SIGHUP);
        pthread_sigmask (SIG_BLOCK, &stop, &old);
        m_thread = std::thread (watch_backend, m_wake [0], ensure);
        pthread_sigmask (SIG_SETMASK, &old, 0);
    }

    // Before releasing the backend, or its going would be relaunched.
    void stop () {
        _backend_watch_stopping = true;
        if (m_thread.joinable ()) {
            if (write (m_wake [1], "x", 1) < 0) { /* the thread is gone */ }
            m_thread.join ();
        }
        for (int i = 0; i < 2; ++i)
            if (m_wake [i] >= 0) { close (m_wake [i]); m_wake [i] = -1; }
    }
};

int main (int argc, char *argv [])
{
    install_stop_handlers ();

    // stderr is kept when daemonizing, so it can be a pipe whose reader has
    // gone (a session launcher that quit, "scim -d 2>&1 | tee"); the next
    // message would then kill the supervisor.
    signal (SIGPIPE, SIG_IGN);

    // An ignored SIGCHLD survives exec. With it, waitpid () cannot report how a
    // child ended, and run_supervised () would restart a worker that exited
    // cleanly, so the panel's Exit could never stop SCIM.
    signal (SIGCHLD, SIG_DFL);

    BackEndPointer       backend;

    std::vector<String>  frontend_list;
    std::vector<String>  config_list;
    std::vector<String>  engine_list;
    std::vector<String>  exclude_engine_list;
    std::vector<String>  load_engine_list;

    String def_frontend;
    String def_config;

    size_t i;
    bool daemon = false;
    bool socket = true;
    bool manual = false;
    bool engines_given = false;   // -e or -ne was used
    bool ibus_session = false;    // GNOME / ibus: run the sync coordinator
    bool frontend_forced = false; // an explicit -f overrides env detection

    // Grown as needed: the loop that fills this from the arguments after "--"
    // had no bound, and the terminating null went one past the end once the
    // array was full. Only scim_launch () reads it, and only to the null.
    std::vector<char *> new_argv;

    //Display version info (to stderr, so stdout stays clean for --xml / --list)
    cerr << "Smart Common Input Method " << SCIM_VERSION << "\n\n";

    //get modules list
    scim_get_frontend_module_list (frontend_list);
    scim_get_imengine_module_list (engine_list);
    scim_get_config_module_list   (config_list);

    //Choose the default FrontEnd(s) from the environment.
    if (frontend_list.size ()) {
        bool have_x11 = std::find (frontend_list.begin (), frontend_list.end (),
                                   String ("x11")) != frontend_list.end ();
        bool have_wayland = std::find (frontend_list.begin (), frontend_list.end (),
                                       String ("wayland")) != frontend_list.end ();

        const char *wl_display = getenv ("WAYLAND_DISPLAY");
        const char *session    = getenv ("XDG_SESSION_TYPE");
        bool wayland_session = (wl_display && *wl_display) ||
                               (session && String (session) == "wayland");

        // On a Wayland session prefer running wayland.so (native apps) and
        // x11.so (XWayland apps) together in one daemon. The launcher skips
        // wayland.so if it can't bind input-method-v2 (e.g. GNOME), leaving
        // x11.so, so "wayland,x11" is safe to default to everywhere.
        if (wayland_session && have_wayland)
            def_frontend = have_x11 ? String ("wayland,x11") : String ("wayland");
        else if (have_x11)
            def_frontend = String ("x11");
        else
            def_frontend = frontend_list [0];
    }

    // GNOME (and any ibus session) serves the IME through ibus.so, launched by
    // ibus-daemon -- not through our own frontends. There, this process's job
    // is the persistent, backend-free engine-list sync coordinator instead. If
    // the user explicitly picks our GTK module (GTK_IM_MODULE=scim) or our XIM
    // server (XMODIFIERS=@im=SCIM), honor that and stay a normal daemon.
    // GTK_IM_MODULE=xim alone says nothing: IBus can be the XIM server too.
    {
        const char *desktop   = getenv ("XDG_CURRENT_DESKTOP");
        const char *gtk_im    = getenv ("GTK_IM_MODULE");
        const char *ibus_addr = getenv ("IBUS_ADDRESS");
        const char *xmods     = getenv ("XMODIFIERS");
        bool force_scim = (gtk_im && String (gtk_im) == "scim") ||
                          (xmods && strstr (xmods, "@im=SCIM"));
        ibus_session = !force_scim &&
            ((desktop   && strstr (desktop, "GNOME")) ||
             (gtk_im    && String (gtk_im) == "ibus") ||
             (ibus_addr && *ibus_addr));
    }

    //Add a dummy config module, it's not really a module!
    config_list.push_back ("dummy");

    //Use simple Config module as default if available.
    def_config = scim_global_config_read (SCIM_GLOBAL_CONFIG_DEFAULT_CONFIG_MODULE, String ("simple"));
    if (std::find (config_list.begin (),
                   config_list.end (),
                   def_config) == config_list.end ())
        def_config = config_list [0];

    // If no Socket Config/IMEngine/FrontEnd modules
    // then do not try to start a SocketFrontEnd.
    if (std::find (frontend_list.begin (), frontend_list.end (), "socket") == frontend_list.end () ||
        std::find (config_list.begin (), config_list.end (), "socket") == config_list.end () ||
        std::find (engine_list.begin (), engine_list.end (), "socket") == engine_list.end ())
        socket = false;

    //parse command options
    i = 0;
    while (i < (size_t) argc) {
        if (++i >= (size_t) argc) break;

        if (String ("-l") == argv [i] ||
            String ("--list") == argv [i]) {
            std::vector<String>::iterator it;

            cout << endl;
            cout << "Available FrontEnd module:\n";
            for (it = frontend_list.begin (); it != frontend_list.end (); it++)
                cout << "    " << *it << endl;

            cout << endl;
            cout << "Available Config module:\n";
            for (it = config_list.begin (); it != config_list.end (); it++)
                cout << "    " << *it << endl;

            cout << endl;
            cout << "Available IMEngine module:\n";
            for (it = engine_list.begin (); it != engine_list.end (); it++)
                cout << "    " << *it << endl;

            return 0;
        }

        if (String ("-f") == argv [i] ||
            String ("--frontend") == argv [i]) {
            if (++i >= (size_t) argc) {
                cerr << "No argument for option " << argv [i-1] << endl;
                return -1;
            }
            def_frontend = argv [i];
            frontend_forced = true;
            continue;
        }

        if (String ("-c") == argv [i] ||
            String ("--config") == argv [i]) {
            if (++i >= (size_t) argc) {
                cerr << "No argument for option " << argv [i-1] << endl;
                return -1;
            }
            def_config = argv [i];
            continue;
        }

        if (String ("-h") == argv [i] ||
            String ("--help") == argv [i]) {
            cout << "Usage: " << argv [0] << " [option]...\n\n"
                 << "The options are: \n"
                 << "  -l, --list              List all of the available modules.\n"
                 << "  -f, --frontend name     Use the specified FrontEnd module (e.g. x11,\n"
                 << "                          socket, wayland, ibus); auto-detected from the\n"
                 << "                          session when not given.\n"
                 << "  -c, --config name       Use the specified Config module.\n"
                 << "  -e, --engines name      Load the specified set of IMEngines.\n"
                 << "  -ne,--no-engines name   Do not load that set of IMEngines.\n"
                 << "  -d, --daemon            Run in the background as a supervisor (restarts\n"
                 << "                          its children; on a GNOME/IBus session it runs the\n"
                 << "                          input-source coordinator instead of a frontend).\n"
                 << "  --no-socket             Do not try to start a SCIM SocketFrontEnd daemon.\n"
                 << "  --xml                   With '-f ibus' and passed after '--', print the\n"
                 << "                          IBus component manifest for the installed engines\n"
                 << "                          and exit.\n"
                 << "  -h, --help              Show this help message.\n";
            return 0;
        }

        if (String ("-d") == argv [i] ||
            String ("--daemon") == argv [i]) {
            daemon = true;
            continue;
        }

        if (String ("-e") == argv [i] || String ("-s") == argv [i] ||
            String ("--engines") == argv [i] || String ("--servers") == argv [i]) {
            if (++i >= (size_t) argc) {
                cerr << "No argument for option " << argv [i-1] << endl;
                return -1;
            }
            scim_split_string_list (load_engine_list, String (argv [i]), ',');
            manual = true;
            engines_given = true;
            continue;
        }

        if (String ("-ne") == argv [i] || String ("-ns") == argv [i] ||
            String ("--no-engines") == argv [i] || String ("-no-servers") == argv [i]) {
            if (++i >= (size_t) argc) {
                cerr << "No argument for option " << argv [i-1] << endl;
                return -1;
            }
            scim_split_string_list (exclude_engine_list, String (argv [i]), ',');
            manual = true;
            engines_given = true;
            continue;
        }

        if (String ("--no-socket") == argv [i]) {
            socket = false;
            continue;
        }

        if (String ("--") == argv [i])
            break;

        cerr << "Invalid command line option: " << argv [i] << "\n";
        return -1;
    } //End of command line parsing.

    // Store the rest argvs into new_argv.
    for (++i; i < (size_t) argc; ++i)
        new_argv.push_back (argv [i]);

    new_argv.push_back (0);

    // Get the imengine module list which should be loaded.
    if (exclude_engine_list.size ()) {
        load_engine_list.clear ();
        for (i = 0; i < engine_list.size (); ++i) {
            if (std::find (exclude_engine_list.begin (),
                           exclude_engine_list.end (),
                           engine_list [i]) == exclude_engine_list.end () &&
                engine_list [i] != "socket")
                load_engine_list.push_back (engine_list [i]);
        }
    }

    // What an empty list means to the launcher: everything when the user
    // asked for nothing in particular, nothing when -e / -ne left nothing --
    // excluding the only engine there is must not load it after all.
    const String no_engines = engines_given ? String ("none") : String ("all");

    // The engines -e / -ne asked for, as a launcher argument.
    const String selected_engines = load_engine_list.size ()
        ? scim_combine_string_list (load_engine_list, ',') : no_engines;

    // The same, less "socket", for a socket backend: one loading the socket
    // IMEngine would only connect back to itself.
    const String backend_engines = [&] () {
        std::vector<String> list;
        for (size_t k = 0; k < load_engine_list.size (); ++k)
            if (load_engine_list [k] != "socket")
                list.push_back (load_engine_list [k]);
        if (list.size ())
            return scim_combine_string_list (list, ',');
        // Nothing but "socket" was selected: that asks for the socket path,
        // not for a backend without engines, so the backend loads them all.
        return load_engine_list.size () ? String ("all") : no_engines;
    } ();

    // Launch the shared socket backend, daemonized so it is not our child.
    // Without -d it gets --no-stay and exits once its last client goes, so a
    // one-shot run does not leave it behind. Under -d it stays: the frontend
    // we supervise may restart, and must find its backend still there. Either
    // way it only applies to a backend we start; one already running keeps the
    // engines and lifetime it was given.
    auto launch_socket_backend = [&] () {
        char *no_stay_argv [] = { const_cast<char*> ("--no-stay"), 0 };
        scim_launch (true, def_config, backend_engines, "socket",
                     daemon ? 0 : no_stay_argv);
    };

    // Have the shared backend up and serving its engines, launching it if
    // nothing is listening. A backend that answers but serves no engines yet
    // is waited for, not launched again: it still owns the socket.
    std::function<bool ()> ensure_socket_backend = [&] () -> bool {
        std::lock_guard<std::mutex> lock (_backend_mutex);
        if (scim_socket_frontend_ready ())
            return true;
        if (!check_socket_frontend ())
            launch_socket_backend ();
        for (int i = 0; i < 100 && !stopping (); ++i) {
            if (scim_socket_frontend_ready ())
                return true;
            scim_usleep (100000);
        }
        if (!stopping ())
            cerr << "SCIM: the socket backend did not come up.\n";
        return false;
    };
    BackendWatcher backend_watcher;

    // GNOME / any ibus session: the IME is served by ibus.so via ibus-daemon,
    // not by our own input frontends. Here this process runs the shared backend
    // daemon that ibus.so relays to: a SocketFrontEnd (a warm backend, so engine
    // activation is instant and learned state survives ibus-daemon killing and
    // relaunching ibus.so) plus the "ibussync" coordinator frontend, which keeps
    // the enabled engines in sync with GNOME's input-source list off that same
    // backend.
    //
    // The two cannot share a launcher: SocketFrontEnd drives its own blocking
    // SocketServer::run() loop and does not implement the cooperative
    // (poll-fds / process-events) frontend interface, so scim-launcher refuses
    // "socket,ibussync" outright. Run the backend as its own daemon and
    // supervise the coordinator as a separate process that reaches the backend
    // over the socket (ibussync supports being loaded alone).
    //
    // This is decided BEFORE the frontend/config availability checks; skipped
    // when -f was given.
    if (ibus_session && !frontend_forced) {
        bool have_socket =
            std::find (frontend_list.begin (), frontend_list.end (),
                       String ("socket")) != frontend_list.end ();
        bool have_ibussync =
            std::find (frontend_list.begin (), frontend_list.end (),
                       String ("ibussync")) != frontend_list.end ();

        if (have_socket || have_ibussync) {
            cerr << "GNOME/ibus session: running the shared SCIM backend daemon"
                 << (have_socket   ? " (socket)" : "")
                 << (have_ibussync ? " with the ibussync coordinator" : "")
                 << "...\n";

            if (daemon)
                scim_daemon ();   // background ourselves; become the supervisor

            if (!have_ibussync) {
                // Nothing to coordinate: just keep the warm backend running.
                int rc = run_supervised (daemon, [&] () {
                    return scim_launch (false, def_config, backend_engines, "socket", new_argv.data ());
                });
                return rc == 0 ? 0 : rc;
            }

            // Bring up (or adopt) the warm SocketFrontEnd. Under -d it outlives
            // a coordinator restart. Without -d the coordinator is one of its
            // clients, so it lives as long as we do (and any ibus.so still
            // using it).
            std::function<bool ()> ensure_backend = [&] () -> bool {
                return !have_socket || ensure_socket_backend ();
            };

            // With the backend up, the coordinator reaches the engine list and
            // config through it rather than loading its own copy.
            String co_config  = have_socket ? String ("socket") : def_config;
            String co_engines = have_socket ? String ("socket") : selected_engines;

            if (daemon && have_socket && ensure_backend ())
                backend_watcher.start (ensure_socket_backend);
            int rc = run_supervised (daemon, [&] () {
                ensure_backend ();
                // A stop that came during that wait (up to 10 s) is seen only
                // here; past this point we would sit in waitpid () on a new
                // coordinator with nothing left to wake us.
                if (stopping ())
                    return 0;
                return scim_launch (false, co_config, co_engines,
                                    String ("ibussync"), new_argv.data ());
            });
            // As on the native path below: under -d the backend was started
            // to stay for a coordinator we would restart, and now we will not.
            backend_watcher.stop ();
            if (daemon && have_socket)
                scim_socket_frontend_release ();
            return rc == 0 ? 0 : rc;
        }
    }

    if (!def_frontend.length ()) {
        cerr << "No FrontEnd module is available!\n";
        return -1;
    }

    if (!def_config.length ()) {
        cerr << "No Config module is available!\n";
        return -1;
    }

    // Native path: become the supervisor -- in daemon mode background ourselves
    // once, then hold and restart the frontend worker below (run with
    // daemon=false so it stays our child and we can waitpid it).
    if (daemon)
        scim_daemon ();

    // The config and engines the frontend worker loads: the selection, or just
    // "socket" once it is set to use the shared backend below. Kept apart from
    // def_config, which the backend is launched with -- again, if it has to be
    // relaunched.
    String config  = def_config;
    String engines = selected_engines;

    // Whether the worker uses the shared backend we set up for it, as opposed
    // to one the user configured by hand.
    bool shared_backend = false;

    // If you try to use the socket feature manually,
    // then let you do it by yourself.
    if (def_frontend == "socket" || def_config == "socket" ||
        std::find (load_engine_list.begin (), load_engine_list.end (), "socket") != load_engine_list.end ())
        socket = false;

    // If the socket address of SocketFrontEnd and SocketIMEngine/SocketConfig are different,
    // then do not try to start the SocketFrontEnd instance automatically.
    if (scim_get_default_socket_frontend_address () != scim_get_default_socket_imengine_address () ||
        scim_get_default_socket_frontend_address () != scim_get_default_socket_config_address ())
        socket = false;

    // Try to start a SCIM SocketFrontEnd daemon first.
    if (socket) {
        // If no Socket FrontEnd is running, then launch one.
        // And set manual to false.
        if (!check_socket_frontend ()) {
            cerr << "Launching a SCIM daemon with Socket FrontEnd...\n";
            launch_socket_backend ();
            manual = false;
        }

        // If there is one Socket FrontEnd running and it's not manual mode,
        // then just use this Socket Frontend. Wait for it to be able to serve
        // its engine list, not merely to accept us: the frontend we are about to
        // launch asks for that list immediately, and gets one chance at it.
        if (!manual) {
            for (int i = 0; i < 100; ++i) {
                if (scim_socket_frontend_ready ()) {
                    config  = "socket";
                    engines = "socket";
                    shared_backend = true;
                    break;
                }
                scim_usleep (100000);
            }
        }
    }

    cerr << "Launching a SCIM process with " << def_frontend << "...\n";

    // Launch (and, in daemon mode, supervise) the frontend worker. The worker
    // runs with daemon=false so it stays our child; we restart it on a crash.
    if (daemon && shared_backend)
        backend_watcher.start (ensure_socket_backend);
    int rc = run_supervised (daemon, [&] () {
        return scim_launch (false, config, engines, def_frontend, new_argv.data ());
    });
    backend_watcher.stop ();

    // Under -d the backend was started to stay, for the sake of a worker we
    // would restart. However supervision ended -- the user ending SCIM, or our
    // giving up on a worker that kept failing, as at logout with the display
    // gone -- there is nothing left to restart, so let it go as well. Kept
    // only for a clean exit, it was left running with nobody to stop it.
    if (daemon && shared_backend)
        scim_socket_frontend_release ();

    if (rc == 0) {
        cerr << "SCIM has exited successfully.\n";
        return 0;
    }

    cerr << "SCIM has exited abnormally.\n";
    return 1;
}

/*
vi:ts=4:ai:nowrap:expandtab
*/
