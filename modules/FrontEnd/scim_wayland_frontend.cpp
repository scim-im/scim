/*
 * Smart Common Input Method
 *
 * Copyright (c) 2026 SCIM developers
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

#define Uses_SCIM_FRONTEND
#define Uses_SCIM_BACKEND
#define Uses_SCIM_IMENGINE
#define Uses_SCIM_PANEL_CLIENT
#define Uses_SCIM_HOTKEY
#define Uses_SCIM_CONFIG_BASE
#define Uses_SCIM_CONFIG_PATH
#define Uses_SCIM_LOOKUP_TABLE
#define Uses_SCIM_UTILITY
#define Uses_SCIM_DEBUG
#define Uses_C_STRING

#include <sys/mman.h>
#include <unistd.h>
#include <errno.h>
#include <cstring>
#include <sys/select.h>
#include <poll.h>
#include <sys/timerfd.h>
#include <linux/input-event-codes.h>
#include <time.h>

#include "scim_private.h"
#include "scim.h"

#include "scim_wayland_frontend.h"

#include <iostream>

#define scim_module_init           wayland_LTX_scim_module_init
#define scim_module_exit           wayland_LTX_scim_module_exit
#define scim_frontend_module_init  wayland_LTX_scim_frontend_module_init
#define scim_frontend_module_run   wayland_LTX_scim_frontend_module_run
#define scim_frontend_module_poll_fds       wayland_LTX_scim_frontend_module_poll_fds
#define scim_frontend_module_process_events wayland_LTX_scim_frontend_module_process_events
#define scim_frontend_module_has_exited     wayland_LTX_scim_frontend_module_has_exited
#define scim_frontend_module_exit_requested wayland_LTX_scim_frontend_module_exit_requested

// Shared with wayland.so: the language override applies to either protocol
// generation, and only one of the two modules ever runs on a given desktop.
#define SCIM_CONFIG_FRONTEND_WAYLAND_LANGUAGE  "/FrontEnd/Wayland/Language"

// Shown by the panel while the engine is off.
#define SCIM_KEYBOARD_ICON_FILE                (SCIM_ICONDIR "/keyboard.png")

using namespace scim;

//Local static data
static Pointer <WaylandFrontEnd> _scim_frontend (0);

//Module Interface
extern "C" {
    void scim_module_init (void)
    {
        SCIM_DEBUG_FRONTEND(1) << "Initializing Wayland FrontEnd module...\n";
    }

    void scim_module_exit (void)
    {
        SCIM_DEBUG_FRONTEND(1) << "Exiting Wayland FrontEnd module...\n";
        _scim_frontend.reset ();
    }

    void scim_frontend_module_init (const BackEndPointer &backend,
                                    const ConfigPointer &config,
                                    int argc,
                                    char **argv)
    {
        if (config.null () || backend.null ())
            throw FrontEndError (String ("Wayland FrontEnd couldn't run without Config and BackEnd.\n"));

        if (_scim_frontend.null ()) {
            SCIM_DEBUG_FRONTEND(1) << "Initializing Wayland FrontEnd module (more)...\n";
            _scim_frontend = new WaylandFrontEnd (backend, config);
            _scim_frontend->init (argc, argv);
        }
    }

    void scim_frontend_module_run (void)
    {
        if (!_scim_frontend.null ()) {
            SCIM_DEBUG_FRONTEND(1) << "Starting Wayland FrontEnd module...\n";
            _scim_frontend->run ();
        }
    }

    bool scim_frontend_module_poll_fds (std::vector<int> &fds)
    {
        return !_scim_frontend.null () ? _scim_frontend->poll_fds (fds) : false;
    }

    void scim_frontend_module_process_events (void)
    {
        if (!_scim_frontend.null ())
            _scim_frontend->process_events ();
    }

    bool scim_frontend_module_has_exited (void)
    {
        return !_scim_frontend.null () ? _scim_frontend->has_exited () : false;
    }

    bool scim_frontend_module_exit_requested (void)
    {
        return !_scim_frontend.null () ? _scim_frontend->exit_requested () : false;
    }
}

/* ------------------------------------------------------------------ */
/* Listener tables                                                     */
/* ------------------------------------------------------------------ */

static const struct wl_registry_listener registry_listener = {
    WaylandFrontEnd::handle_registry_global,
    WaylandFrontEnd::handle_registry_global_remove
};

static const struct wl_seat_listener seat_listener = {
    WaylandFrontEnd::handle_seat_capabilities,
    WaylandFrontEnd::handle_seat_name
};

static const struct zwp_input_method_v1_listener v1_im_listener = {
    WaylandFrontEnd::handle_v1_activate,
    WaylandFrontEnd::handle_v1_deactivate
};

static const struct zwp_input_method_v2_listener v2_im_listener = {
    WaylandFrontEnd::handle_v2_activate,
    WaylandFrontEnd::handle_v2_deactivate,
    WaylandFrontEnd::handle_v2_surrounding_text,
    WaylandFrontEnd::handle_v2_text_change_cause,
    WaylandFrontEnd::handle_v2_content_type,
    WaylandFrontEnd::handle_v2_done,
    WaylandFrontEnd::handle_v2_unavailable
};

static const struct zwp_input_method_keyboard_grab_v2_listener v2_grab_listener = {
    WaylandFrontEnd::handle_grab_keymap,
    WaylandFrontEnd::handle_grab_key,
    WaylandFrontEnd::handle_grab_modifiers,
    WaylandFrontEnd::handle_grab_repeat_info
};

static const struct zwp_input_method_context_v1_listener v1_context_listener = {
    WaylandFrontEnd::handle_ctx_surrounding_text,
    WaylandFrontEnd::handle_ctx_reset,
    WaylandFrontEnd::handle_ctx_content_type,
    WaylandFrontEnd::handle_ctx_invoke_action,
    WaylandFrontEnd::handle_ctx_commit_state,
    WaylandFrontEnd::handle_ctx_preferred_language
};

static const struct wl_keyboard_listener v1_kb_listener = {
    WaylandFrontEnd::handle_kb_keymap,
    WaylandFrontEnd::handle_kb_enter,
    WaylandFrontEnd::handle_kb_leave,
    WaylandFrontEnd::handle_kb_key,
    WaylandFrontEnd::handle_kb_modifiers,
    WaylandFrontEnd::handle_kb_repeat_info
};

// The seat's own keyboard on v1, there only for repeat_info.
static const struct wl_keyboard_listener seat_kb_listener = {
    WaylandFrontEnd::handle_seat_kb_keymap,
    WaylandFrontEnd::handle_kb_enter,
    WaylandFrontEnd::handle_kb_leave,
    WaylandFrontEnd::handle_seat_kb_key,
    WaylandFrontEnd::handle_seat_kb_modifiers,
    WaylandFrontEnd::handle_kb_repeat_info
};

/* ------------------------------------------------------------------ */
/* Construction                                                        */
/* ------------------------------------------------------------------ */

WaylandFrontEnd::WaylandFrontEnd (const BackEndPointer &backend,
                                      const ConfigPointer  &config)
    : FrontEndBase (backend),
      m_config (config),
      m_instance (-1),
      m_focused (false),
      m_instance_warned (false),
      m_im_on (false),
      m_password_field (false),
      m_valid_key_mask (SCIM_KEY_AllMasks),
      m_display (0),
      m_registry (0),
      m_seat (0),
      m_compositor (0),
      m_shm (0),
      m_seat_name (0),
      m_seat_caps (0),
      m_proto (PROTO_NONE),
      m_forced_proto (PROTO_NONE),
      m_v1_input_method (0),
      m_v1_input_panel (0),
      m_v1_context (0),
      m_v1_early_context (0),
      m_ready (false),
      m_early_content_type_seen (false),
      m_early_hint (0),
      m_early_purpose (0),
      m_early_serial_seen (false),
      m_early_serial (0),
      m_v1_keyboard (0),
      m_seat_keyboard (0),
      m_v2_manager (0),
      m_v2_input_method (0),
      m_v2_grab (0),
      m_vk_manager (0),
      m_virtual_keyboard (0),
      m_serial (0),
      m_preedit_caret (0),
      m_preedit_shown (false),
      m_on_the_spot (true),
      m_xkb_context (0),
      m_xkb_keymap (0),
      m_xkb_state (0),
      m_have_current_key (false),
      m_current_key_serial (0),
      m_current_key_time (0),
      m_current_key_code (0),
      m_current_key_state (0),
      m_current_key_forwarded (false),
      // The common defaults until the compositor says otherwise.
      m_repeat_rate (25),
      m_repeat_delay (600),
      m_repeat_fd (-1),
      m_repeat_key (0),
      m_repeating (false),
      m_should_exit (false),
      m_exit_requested (false),
      // Not under an #ifdef: the member is declared unconditionally, and
      // select_sink () both reads and dereferences it before anything assigns
      // one. Initialising it only where kimpanel was built left a build without
      // it (--disable-kimpanel, or a host with no libdbus) starting up on an
      // indeterminate pointer -- silently, since the file still compiles.
      m_sink (0),
      m_sink_selected (false),
      m_panel_open (false),
      m_panel_retry_fd (-1),
      m_panel_retries (0)
{
    if (!_scim_frontend.null () && _scim_frontend != this)
        throw FrontEndError (String ("Wayland -- only one frontend can be created!"));

    // Non-blocking, so process_events () can try it whatever woke the loop.
    // Without one keys simply do not repeat; nothing else depends on it.
    m_repeat_fd = timerfd_create (CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    m_panel_retry_fd = timerfd_create (CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
}

WaylandFrontEnd::~WaylandFrontEnd ()
{
    stop_repeat ();
    if (m_repeat_fd >= 0)
        close (m_repeat_fd);
    panel_stop_retry ();
    if (m_panel_retry_fd >= 0)
        close (m_panel_retry_fd);

    m_config_reload_connection.disconnect ();
    if (m_instance >= 0)
        delete_instance (m_instance);

    if (m_xkb_state)    xkb_state_unref (m_xkb_state);
    if (m_xkb_keymap)   xkb_keymap_unref (m_xkb_keymap);
    if (m_xkb_context)  xkb_context_unref (m_xkb_context);

    drop_keyboard ();
    if (m_seat_keyboard)    wl_keyboard_release (m_seat_keyboard);
    if (m_v1_context)       zwp_input_method_context_v1_destroy (m_v1_context);
    if (m_v1_early_context) zwp_input_method_context_v1_destroy (m_v1_early_context);
    if (m_v1_input_panel)   zwp_input_panel_v1_destroy (m_v1_input_panel);
    if (m_v1_input_method)  zwp_input_method_v1_destroy (m_v1_input_method);

    if (m_v2_grab)          zwp_input_method_keyboard_grab_v2_release (m_v2_grab);
    if (m_virtual_keyboard) zwp_virtual_keyboard_v1_destroy (m_virtual_keyboard);
    if (m_v2_input_method)  zwp_input_method_v2_destroy (m_v2_input_method);
    if (m_v2_manager)       zwp_input_method_manager_v2_destroy (m_v2_manager);
    if (m_vk_manager)       zwp_virtual_keyboard_manager_v1_destroy (m_vk_manager);
    if (m_seat)          wl_seat_destroy (m_seat);
    if (m_registry)      wl_registry_destroy (m_registry);

#ifdef SCIM_HAS_CANDIDATES_WAYLAND
    // Before the display goes. The candidates UI owns wl_ proxies of its own --
    // its surface, the popup role object and a wl_pointer -- and being a member
    // its destructor runs *after* this body, by which point
    // wl_display_disconnect () has freed everything those proxies refer to.
    // Destroying them there is a use-after-free on every exit that runs
    // destructors at all, which is what turned a compositor going away into a
    // segfault in wl_pointer_destroy () rather than an orderly shutdown.
    // finish () is idempotent, so the member destructor is left with nothing.
    m_candidates_ui.finish ();
#endif

    if (m_display)       wl_display_disconnect (m_display);
}

/* ------------------------------------------------------------------ */
/* Init / run                                                          */
/* ------------------------------------------------------------------ */

void
WaylandFrontEnd::init (int argc, char **argv)
{
    // Escape hatch for testing against a compositor that speaks both, or for
    // reproducing a bug on the other generation. Detection is the default.
    for (int i = 0; i < argc; ++i) {
        if (!argv [i]) continue;
        if (!strcmp (argv [i], "--im-protocol=v1"))
            m_forced_proto = PROTO_V1;
        else if (!strcmp (argv [i], "--im-protocol=v2"))
            m_forced_proto = PROTO_V2;
    }

    reload_config_callback (m_config);
    m_config_reload_connection =
        m_config->signal_connect_reload (slot (this, &WaylandFrontEnd::reload_config_callback));

    m_display = wl_display_connect (0);
    if (!m_display)
        throw FrontEndError (String ("Wayland -- cannot connect to a Wayland display!"));

    m_registry = wl_display_get_registry (m_display);
    wl_registry_add_listener (m_registry, &registry_listener, this);

    // Two roundtrips: the first delivers the globals, the second any
    // dependent state.
    wl_display_roundtrip (m_display);
    wl_display_roundtrip (m_display);

    // Pick the generation the compositor actually offers. v2 wins when both are
    // present: it is the protocol still being developed, and it can anchor
    // candidates to the text cursor, which v1 gives us no way to do.
    if (m_forced_proto == PROTO_V1 && m_v1_input_method)
        m_proto = PROTO_V1;
    else if (m_forced_proto == PROTO_V2 && m_v2_manager)
        m_proto = PROTO_V2;
    else if (m_forced_proto != PROTO_NONE)
        throw FrontEndError (String ("Wayland -- the input-method protocol requested "
                                     "with --im-protocol is not offered by this compositor."));
    else if (m_v2_manager)
        m_proto = PROTO_V2;
    else if (m_v1_input_method)
        m_proto = PROTO_V1;
    else
        throw FrontEndError (String ("Wayland -- compositor offers neither "
                                     "zwp_input_method_manager_v2 nor zwp_input_method_v1 "
                                     "(not supported on this desktop)."));

    if (m_proto == PROTO_V2 && !m_seat)
        throw FrontEndError (String ("Wayland -- no wl_seat available."));

    // Its capabilities came in with the roundtrips, before m_proto was known.
    update_seat_keyboard ();

    // Refuse v2 without a virtual keyboard rather than starting half-working.
    // The grab below routes every key to us, and on v2 the only way back to the
    // application is zwp_virtual_keyboard_v1: with no manager to create one,
    // proto_forward_key () has nothing to send through and silently drops the
    // lot. That is not a missing feature, it is a dead keyboard the user cannot
    // even type their way out of -- the trigger hotkey turns the engine off and
    // the keys still go nowhere. Declining here leaves the launcher to fall back
    // to x11.so, which at least serves XWayland clients.
    if (m_proto == PROTO_V2 && !m_vk_manager)
        throw FrontEndError (String ("Wayland -- the compositor offers "
                                     "zwp_input_method_manager_v2 but no "
                                     "zwp_virtual_keyboard_manager_v1; there would be "
                                     "no way to return unconsumed keys to the "
                                     "application."));

    m_xkb_context = xkb_context_new (XKB_CONTEXT_NO_FLAGS);
    if (!m_xkb_context)
        throw FrontEndError (String ("Wayland -- cannot create xkb context."));

    if (m_proto == PROTO_V1) {
        // Nothing to create up front: the compositor hands us a context when a
        // text field takes focus. The listener is already on, from the bind.
    } else {
        // v2 has one long-lived input-method object for the seat, and the
        // keyboard grab is taken once rather than per activation.
        m_v2_input_method =
            zwp_input_method_manager_v2_get_input_method (m_v2_manager, m_seat);
        zwp_input_method_v2_add_listener (m_v2_input_method, &v2_im_listener, this);

        m_virtual_keyboard =
            zwp_virtual_keyboard_manager_v1_create_virtual_keyboard (m_vk_manager, m_seat);

        // Grab only once there is a route back to the application; see above.
        if (!m_virtual_keyboard)
            throw FrontEndError (String ("Wayland -- cannot create a virtual keyboard."));

        proto_start_grab ();
    }

    // Bring up both candidate UIs that this build has, then let select_sink ()
    // decide which is in use. The overlay panel is created even when kimpanel is
    // taking the updates, so a panel widget removed later leaves something to
    // fall back to.
#ifdef SCIM_HAS_KIMPANEL
    // Defaults to true, and asks nothing about the desktop: kimpanel is a
    // protocol, not a KDE feature, so whether a panel widget is there is
    // answered by looking rather than by guessing from XDG_CURRENT_DESKTOP.
    bool want_kimpanel =
        m_config->read (String ("/Panel/UseKimpanel"), true);
    if (want_kimpanel && m_kimpanel.connect ()) {
        // Clicking the indicator does what the trigger hotkey does. kimpanel
        // has no menu of ours to open, so a toggle is the useful action.
        m_kimpanel.signal_connect_trigger_engine (
            [this] () { if (m_im_on) turn_off_im (); else turn_on_im (); });
        m_kimpanel.signal_connect_panel_presence_changed (
            [this] (bool) { select_sink (); });
    }
#endif

#ifdef SCIM_HAS_CANDIDATES_WAYLAND
    if (proto_candidates_init ()) {
        configure_candidates_ui ();
        m_candidates_ui.set_seat_capabilities (m_seat_caps);
    } else
        SCIM_DEBUG_FRONTEND (1) << "Wayland -- no input panel surface; "
                                   "aux/candidates will not be shown.\n";
#endif

    select_sink ();

    ensure_instance ();

    // Start in whatever state the user left the input method in. The default is
    // off, so enabling SCIM as the compositor's input method never costs the
    // user their plain-ASCII keyboard until they ask for the engine.
    m_im_on = m_config->read (String (SCIM_STATE_FRONTEND_IM_OPENED_BY_DEFAULT),
                  m_config->read (String (SCIM_CONFIG_FRONTEND_IM_OPENED_BY_DEFAULT),
                                  false));

    wl_display_roundtrip (m_display);

    // Status/property UI. Harmless if no panel is available.
    // Connected once, here. The PanelClient keeps its slots across a reconnect,
    // so connecting them in panel_open () -- which every panel restart calls
    // again -- stacked another copy each time, and a toggle property fired
    // twice and flipped straight back.
    m_panel_client.signal_connect_trigger_property (
        slot (this, &WaylandFrontEnd::panel_slot_trigger_property));
    m_panel_client.signal_connect_reload_config (
        slot (this, &WaylandFrontEnd::panel_slot_reload_config));
    m_panel_client.signal_connect_exit (
        slot (this, &WaylandFrontEnd::panel_slot_exit));
    m_panel_client.signal_connect_change_factory (
        slot (this, &WaylandFrontEnd::panel_slot_change_factory));
    m_panel_client.signal_connect_request_factory_menu (
        slot (this, &WaylandFrontEnd::panel_slot_request_factory_menu));

    panel_start ();

    m_ready = true;

    // A field that had focus when we bound got its activate during the
    // roundtrips above; serve it now that everything is up.
    if (m_v1_early_context) {
        struct zwp_input_method_context_v1 *context = m_v1_early_context;
        m_v1_early_context = 0;
        if (m_proto == PROTO_V1) {
            v1_activate (context);
            // After v1_activate (), which starts from a normal field.
            if (m_early_serial_seen)
                m_serial = m_early_serial;
            if (m_early_content_type_seen)
                ctx_content_type (m_early_hint, m_early_purpose);
        } else {
            zwp_input_method_context_v1_destroy (context);
        }
    }

    SCIM_DEBUG_FRONTEND (1) << "Wayland -- ready: protocol=" << proto_name ()
                            << " siid=" << m_instance
                            << " im_on=" << m_im_on
                            << " panel=" << m_panel_open
                            << " input_panel=" << (m_v1_input_panel ? 1 : 0)
                            << " seat=" << (m_seat ? 1 : 0) << "\n";
}

/* ------------------------------------------------------------------ */
/* Panel (status / properties)                                         */
/* ------------------------------------------------------------------ */

// Connect to the panel if one is listening; never wait for one to start.
//
// PanelClient::open_connection () launches the panel itself and then polls for
// it -- 20 s an attempt, four attempts -- and we hold the seat's keyboard grab,
// so a panel that is not installed or cannot start held every key on the
// desktop for over a minute.
bool
WaylandFrontEnd::panel_open ()
{
    if (m_panel_client.try_open_connection () < 0) {
        m_panel_open = false;
        return false;
    }

    m_panel_open = true;
    panel_announce ();
    return true;
}

// Connect, or launch a panel and keep looking for it from the event loop.
// Non-fatal either way: input works without a panel, only the status and
// property UI is missing.
void
WaylandFrontEnd::panel_start ()
{
    panel_stop_retry ();
    if (panel_open ())
        return;

    m_panel_client.launch_panel (m_config->get_name ());

    if (m_panel_retry_fd < 0)
        return;

    // Every 250 ms, for up to 10 s.
    struct itimerspec spec;
    spec.it_value.tv_sec     = 0;
    spec.it_value.tv_nsec    = 250000000L;
    spec.it_interval         = spec.it_value;
    if (timerfd_settime (m_panel_retry_fd, 0, &spec, 0) == 0)
        m_panel_retries = 0;
}

void
WaylandFrontEnd::panel_retry ()
{
    if (panel_open ()) {
        panel_stop_retry ();
    } else if (++m_panel_retries >= 40) {
        panel_stop_retry ();
        SCIM_DEBUG_FRONTEND (1) << "Wayland -- no SCIM panel came up; continuing without one.\n";
    }
}

void
WaylandFrontEnd::panel_stop_retry ()
{
    struct itimerspec off;
    memset (&off, 0, sizeof (off));
    if (m_panel_retry_fd >= 0)
        timerfd_settime (m_panel_retry_fd, 0, &off, 0);
}

// A panel that just connected knows nothing about us, so tell it -- otherwise
// its tray item stays nameless and iconless until the next focus change.
void
WaylandFrontEnd::panel_announce ()
{
    if (!m_panel_open || m_instance < 0 || !m_focused)
        return;

    m_panel_client.prepare (m_instance);
    m_panel_client.register_input_context (m_instance, get_instance_uuid (m_instance));
    m_panel_client.focus_in (m_instance, get_instance_uuid (m_instance));
    if (m_im_on) m_panel_client.turn_on  (m_instance);
    else         m_panel_client.turn_off (m_instance);
    m_panel_client.send ();
    panel_req_update_factory_info ();
}

void
WaylandFrontEnd::panel_close ()
{
    m_panel_client.close_connection ();
    m_panel_open = false;
}

void
WaylandFrontEnd::panel_slot_trigger_property (int context, const String &property)
{
    // The user picked a property in the tray menu or on the toolbar.
    if (context == m_instance)
        trigger_property (context, property);
}

void
WaylandFrontEnd::panel_slot_reload_config (int /*context*/)
{
    m_config->reload ();
}

// The user chose Exit in the panel. The launcher sees exit_requested () and
// ends the whole process, the X11 frontend beside us included.
void
WaylandFrontEnd::panel_slot_exit (int /*context*/)
{
    m_should_exit = true;
    m_exit_requested = true;
}

void
WaylandFrontEnd::panel_slot_change_factory (int context, const String &uuid)
{
    if (context != m_instance)
        return;
    // An empty uuid is the panel's "turn off" entry, which is how the user gets
    // back to plain ASCII from the tray menu instead of the trigger hotkey.
    if (!uuid.length ())
        turn_off_im ();
    else
        switch_factory (uuid);
}

void
WaylandFrontEnd::panel_slot_request_factory_menu (int context)
{
    // The panel is asking which engines exist -- for its tray menu, or to fill
    // the list it shows on the toolbar. Only the frontend knows, so without this
    // reply the panel's engine list stays empty and there is no way to switch
    // engines from the menu at all.
    if (context == m_instance)
        panel_req_show_factory_menu ();
}

void
WaylandFrontEnd::register_properties (int id, const PropertyList &properties)
{
    if (m_panel_open && id == m_instance) {
        m_panel_client.prepare (id);
        m_panel_client.register_properties (id, properties);
        m_panel_client.send ();
    }
}

void
WaylandFrontEnd::update_property (int id, const Property &property)
{
    if (m_panel_open && id == m_instance) {
        m_panel_client.prepare (id);
        m_panel_client.update_property (id, property);
        m_panel_client.send ();
    }
}

bool
WaylandFrontEnd::poll_fds (std::vector<int> &fds)
{
    if (m_display)
        fds.push_back (wl_display_get_fd (m_display));
    // Only readable while a repeat is armed and due.
    if (m_repeat_fd >= 0)
        fds.push_back (m_repeat_fd);
    // Likewise, only while we are waiting for a panel to come up.
    if (m_panel_retry_fd >= 0)
        fds.push_back (m_panel_retry_fd);
    if (m_panel_open) {
        int pfd = m_panel_client.get_connection_number ();
        if (pfd >= 0)
            fds.push_back (pfd);
    }
    if (m_sink) {
        int sink_fd = m_sink->event_fd ();
        if (sink_fd >= 0)
            fds.push_back (sink_fd);
    }
#ifdef SCIM_HAS_KIMPANEL
    // Watched even while kimpanel is not the sink in use: this is the connection
    // a panel widget's arrival is announced on.
    if (m_kimpanel.is_connected () && m_sink != &m_kimpanel) {
        int kfd = m_kimpanel.event_fd ();
        if (kfd >= 0)
            fds.push_back (kfd);
    }
#endif
    return true;
}

void
WaylandFrontEnd::process_events ()
{
    // Drain the panel socket first; a dead connection is reopened so the panel
    // (or its tray item) can come and go without taking the frontend with it.
    if (m_panel_open && m_panel_client.has_pending_event ()) {
        if (!m_panel_client.filter_event ()) {
            // Reconnected the same way as at startup, without blocking: a
            // panel that crashed may not come back, and waiting for it would
            // hold the keyboard. panel_open () tells it about us on success.
            panel_close ();
            // Unless it went because we were told to exit: it is the panel
            // that sent that, and quit right after.
            if (!m_exit_requested)
                panel_start ();
        }
    }

    // Waiting for a panel to come up: look again whenever the timer is due.
    if (m_panel_retry_fd >= 0) {
        uint64_t expirations = 0;
        if (read (m_panel_retry_fd, &expirations, sizeof (expirations)) == (ssize_t) sizeof (expirations) &&
            expirations > 0)
            panel_retry ();
    }

    if (m_sink)
        m_sink->process_events ();

#ifdef SCIM_HAS_KIMPANEL
    if (m_kimpanel.is_connected () && m_sink != &m_kimpanel)
        m_kimpanel.process_events ();
#endif

    if (!m_display)
        return;

    // Non-blocking dispatch: dispatch anything already queued, then read from
    // the fd only if data is actually available (this method may be called by
    // the shared loop when another frontend's fd woke the select).
    if (wl_display_prepare_read (m_display) == 0) {
        struct pollfd pfd;
        pfd.fd = wl_display_get_fd (m_display);
        pfd.events = POLLIN;
        pfd.revents = 0;
        if (poll (&pfd, 1, 0) > 0 && (pfd.revents & POLLIN))
            wl_display_read_events (m_display);
        else
            wl_display_cancel_read (m_display);
    } else {
        wl_display_dispatch_pending (m_display);
    }

    if (wl_display_dispatch_pending (m_display) < 0) {
        std::cerr << "Wayland -- exiting: wayland dispatch failed: "
                  << strerror (errno) << "\n";
        m_should_exit = true;
        return;
    }
    if (wl_display_flush (m_display) < 0 && errno != EAGAIN) {
        std::cerr << "Wayland -- exiting: wayland flush failed: "
                  << strerror (errno) << "\n";
        m_should_exit = true;
        return;
    }

    // After the compositor's events, not before: a release that arrived in
    // the same wakeup has to stop the repeat before it fires once more.
    // However many periods have passed, repeat once -- a late wakeup should
    // not turn into a burst.
    if (m_repeating && m_repeat_fd >= 0) {
        uint64_t expirations = 0;
        if (read (m_repeat_fd, &expirations, sizeof (expirations)) == (ssize_t) sizeof (expirations) &&
            expirations > 0)
            fire_repeat ();
    }

#ifdef SCIM_HAS_KIMPANEL
    // The keys handled above send updates to kimpanel, and libdbus can read
    // an incoming message -- a click on a candidate -- into its queue while
    // flushing them. The fd then reads as idle, and the message would wait
    // for the next keystroke. What its handlers send the compositor goes out
    // with the flush below.
    if (m_kimpanel.has_pending ()) {
        while (m_kimpanel.has_pending ())
            m_kimpanel.process_events ();
        wl_display_flush (m_display);
    }
#endif
}

void
WaylandFrontEnd::run ()
{
    if (!m_display)
        return;

    m_should_exit = false;

    while (!m_should_exit) {
        process_events ();
        if (m_should_exit)
            break;

        std::vector<int> fds;
        poll_fds (fds);
        if (fds.empty ()) {
            std::cerr << "Wayland -- exiting: nothing left to poll.\n";
            break;
        }

        fd_set read_fds;
        FD_ZERO (&read_fds);
        int max_fd = -1;
        for (size_t i = 0; i < fds.size (); ++i) {
            FD_SET (fds[i], &read_fds);
            if (fds[i] > max_fd) max_fd = fds[i];
        }

        if (select (max_fd + 1, &read_fds, NULL, NULL, NULL) < 0) {
            if (errno == EINTR)
                continue;
            std::cerr << "Wayland -- exiting: select failed: "
                      << strerror (errno) << "\n";
            break;
        }
    }
}

void
WaylandFrontEnd::reload_config_callback (const ConfigPointer &config)
{
    m_language = config->read (String (SCIM_CONFIG_FRONTEND_WAYLAND_LANGUAGE),
                               String (""));

    // Shared with x11.so, so the preference applies to a session however its
    // applications happen to be reaching us.
    bool on_the_spot =
        config->read (String (SCIM_CONFIG_FRONTEND_ON_THE_SPOT), true);
    if (on_the_spot != m_on_the_spot) {
        m_on_the_spot = on_the_spot;
        // Drop whatever the path we just left is still showing.
        if (m_on_the_spot) preedit_to_panel (false);
        else               proto_clear_preedit ();
    }

    m_frontend_hotkey_matcher.load_hotkeys (config);
    m_imengine_hotkey_matcher.load_hotkeys (config);

#ifdef SCIM_HAS_CANDIDATES_WAYLAND
    // The candidate appearance is part of the configuration too, and this was the
    // only part of it applied once at startup and never again: a font, color or
    // shape changed in scim-setup did nothing until the session was restarted,
    // however faithfully the reload itself arrived.
    configure_candidates_ui ();
#endif

#ifdef SCIM_HAS_KIMPANEL
    // kimpanel draws its own candidates, so only the orientation reaches it.
    m_kimpanel.load_config (config);
#endif

    KeyEvent mask_key;
    scim_string_to_key (mask_key,
        config->read (String (SCIM_CONFIG_HOTKEYS_FRONTEND_VALID_KEY_MASK),
                      String ("Shift+Control+Alt+Lock")));
    m_valid_key_mask = (mask_key.mask > 0) ? mask_key.mask
                                           : (uint16) SCIM_KEY_AllMasks;
    m_valid_key_mask |= SCIM_KEY_ReleaseMask;

    // The SCIM_DEBUG macros filter by mask/level themselves, so this costs
    // only the hotkey lookup when debugging is off.
    KeyEventList hk;
    m_frontend_hotkey_matcher.find_hotkeys (SCIM_FRONTEND_HOTKEY_TRIGGER, hk);
    SCIM_DEBUG_FRONTEND (2) << "Wayland -- valid key mask 0x"
                            << std::hex << m_valid_key_mask << std::dec
                            << ", " << hk.size () << " trigger hotkey(s).\n";
    for (size_t i = 0; i < hk.size (); ++i) {
        String ks;
        scim_key_to_string (ks, hk [i]);
        SCIM_DEBUG_FRONTEND (2) << "  trigger: " << ks << "\n";
    }
}

/* ------------------------------------------------------------------ */
/* Instance helper                                                      */
/* ------------------------------------------------------------------ */

void
WaylandFrontEnd::ensure_instance ()
{
    if (m_instance >= 0)
        return;

    String encoding = String ("UTF-8");
    String language = m_language;
    if (!language.length ())
        language = scim_get_locale_language (scim_get_current_locale ());

    String sfid = get_default_factory (language, encoding);
    m_instance = new_instance (sfid, encoding);

    if (m_instance >= 0) {
        m_instance_warned = false;
        return;
    }

    // Reachable when the backend cannot name a factory yet -- an empty factory
    // repository is the only way get_default_factory () returns nothing. That
    // happens when we start before the session backend can serve its engine
    // list, so it is transient and every caller retries. Say so once: silence
    // here reads as "the input method is running" while nothing works.
    if (!m_instance_warned) {
        m_instance_warned = true;
        std::cerr << "Wayland -- no IMEngine instance yet (the backend has no "
                     "factories); retrying.\n";
    }
    SCIM_DEBUG_FRONTEND(1) << "Wayland -- failed to create an IMEngine instance.\n";
}

/* ------------------------------------------------------------------ */
/* Hotkeys                                                             */
/* ------------------------------------------------------------------ */

bool
WaylandFrontEnd::filter_hotkeys (const KeyEvent &scimkey)
{
    bool ok = false;

    // Both matchers see every event, presses and releases alike: the default
    // next/previous-factory bindings are release-triggered
    // ("Control+Shift+Shift_L+KeyRelease"), so dropping releases here would
    // make them unmatchable.
    m_frontend_hotkey_matcher.push_key_event (scimkey);
    m_imengine_hotkey_matcher.push_key_event (scimkey);

    FrontEndHotkeyAction action = m_frontend_hotkey_matcher.get_match_result ();

    if (action == SCIM_FRONTEND_HOTKEY_TRIGGER) {
        if (m_im_on) turn_off_im ();
        else         turn_on_im ();
        ok = true;
    } else if (action == SCIM_FRONTEND_HOTKEY_ON) {
        if (!m_im_on) turn_on_im ();
        ok = true;
    } else if (action == SCIM_FRONTEND_HOTKEY_OFF) {
        if (m_im_on) turn_off_im ();
        ok = true;
    } else if (action == SCIM_FRONTEND_HOTKEY_NEXT_FACTORY) {
        if (m_instance >= 0)
            switch_factory (get_next_factory (String (""), String ("UTF-8"),
                                              get_instance_uuid (m_instance)));
        ok = true;
    } else if (action == SCIM_FRONTEND_HOTKEY_PREVIOUS_FACTORY) {
        if (m_instance >= 0)
            switch_factory (get_previous_factory (String (""), String ("UTF-8"),
                                                  get_instance_uuid (m_instance)));
        ok = true;
    } else if (action == SCIM_FRONTEND_HOTKEY_SHOW_FACTORY_MENU) {
        panel_req_show_factory_menu ();
        ok = true;
    } else if (m_imengine_hotkey_matcher.is_matched ()) {
        switch_factory (m_imengine_hotkey_matcher.get_match_result ());
        ok = true;
    }

    return ok;
}

void
WaylandFrontEnd::turn_on_im ()
{
    if (m_im_on || m_instance < 0)
        return;

    m_im_on = true;
    // One input method serves every application here, so the state is global
    // and worth remembering across restarts.
    m_config->write (String (SCIM_STATE_FRONTEND_IM_OPENED_BY_DEFAULT), true);

    panel_req_update_factory_info ();

    if (m_panel_open) {
        m_panel_client.prepare (m_instance);
        m_panel_client.turn_on (m_instance);
        m_panel_client.send ();
    }
    if (m_sink)
        m_sink->enable (true);
}

void
WaylandFrontEnd::turn_off_im ()
{
    stop_repeat ();

    if (!m_im_on)
        return;

    m_im_on = false;
    m_config->write (String (SCIM_STATE_FRONTEND_IM_OPENED_BY_DEFAULT), false);

    panel_req_update_factory_info ();

    // Drop whatever was being composed; leaving a preedit on screen that no
    // further key can affect would strand the text in the application.
    if (m_instance >= 0)
        reset (m_instance);
    m_preedit_str = WideString ();
    m_preedit_attrs = AttributeList ();
    m_preedit_caret = 0;
    m_preedit_shown = false;
    if (m_on_the_spot) {
        clear_preedit_on_app ();
        if (m_display)
            wl_display_flush (m_display);
    } else {
        preedit_to_panel (false);
    }

    if (m_panel_open && m_instance >= 0) {
        m_panel_client.prepare (m_instance);
        m_panel_client.turn_off (m_instance);
        m_panel_client.send ();
    }
    if (m_sink) {
        m_sink->show_aux_string (false);
        m_sink->show_lookup_table (false);
        m_sink->enable (false);
    }
}

void
WaylandFrontEnd::switch_factory (const String &sfid)
{
    if (m_instance < 0 || !sfid.length ())
        return;

    String encoding = String ("UTF-8");
    if (!validate_factory (sfid, encoding))
        return;

    String language = m_language;
    if (!language.length ())
        language = scim_get_locale_language (scim_get_current_locale ());

    turn_off_im ();

    // replace_instance () builds a fresh IMEngineInstance, and a new instance has
    // never been focused -- an engine only becomes active, and only registers its
    // properties, on focus_in. Without this bracket the icon and the panel would
    // show the new engine while keys were still handed to an unfocused one, so
    // switching appeared to do nothing. Switching from the tray menu happened to
    // work only because clicking the tray moved focus off the text field and
    // back, and that activate delivered the focus_in as a side effect.
    if (m_focused)
        focus_out (m_instance);

    replace_instance (m_instance, sfid);

    if (m_panel_open) {
        m_panel_client.prepare (m_instance);
        m_panel_client.register_input_context (m_instance, get_instance_uuid (m_instance));
        m_panel_client.send ();
    }

    set_default_factory (language, sfid);

    if (m_focused)
        focus_in (m_instance);

    // Picking an engine means wanting to use it, so end up on regardless of the
    // state we were in.
    turn_on_im ();
}

void
WaylandFrontEnd::panel_req_show_factory_menu ()
{
    if (!m_panel_open || m_instance < 0)
        return;

    std::vector<String> uuids;
    if (!get_factory_list_for_encoding (uuids, String ("UTF-8")))
        return;

    std::vector<PanelFactoryInfo> menu;
    for (size_t i = 0; i < uuids.size (); ++i)
        menu.push_back (PanelFactoryInfo (uuids [i],
                                          utf8_wcstombs (get_factory_name (uuids [i])),
                                          get_factory_language (uuids [i]),
                                          get_factory_icon_file (uuids [i]),
                                          get_factory_symbol (uuids [i])));

    m_panel_client.prepare (m_instance);
    m_panel_client.show_factory_menu (m_instance, menu);
    m_panel_client.send ();
}

void
WaylandFrontEnd::panel_req_update_factory_info ()
{
    // Without this the panel never learns which engine is active, so its tray
    // item has no name and no icon to show -- it registers and then renders as
    // nothing. x11.so has always sent this; the wayland frontends did not.
    if (m_instance < 0)
        return;

    PanelFactoryInfo info;
    if (m_im_on) {
        String uuid = get_instance_uuid (m_instance);
        info = PanelFactoryInfo (uuid,
                                 utf8_wcstombs (get_factory_name (uuid)),
                                 get_factory_language (uuid),
                                 get_factory_icon_file (uuid),
                                 get_factory_symbol (uuid));
    } else {
        info = PanelFactoryInfo (String (""), String (_("English/Keyboard")),
                                 String ("C"), String (SCIM_KEYBOARD_ICON_FILE),
                                 String (_("En")));
    }

    // kimpanel draws the symbol as text in the panel's own colors, which is
    // the one indicator on this desktop that follows a light or dark theme.
    // Independent of the scim panel: either, both or neither may be running.
    if (m_sink)
        m_sink->update_engine_property (info.symbol, info.name);

#ifdef SCIM_HAS_KIMPANEL
    // The indicator is sent to kimpanel even when the candidates are not --
    // when our own surface took the list. It is drawn in the panel itself,
    // where placement never came into it. Sent with no panel present as well:
    // the agent only keeps it then, so a panel that appears later is shown the
    // engine that is active rather than a stale one.
    if (m_kimpanel.is_connected () && m_sink != &m_kimpanel)
        m_kimpanel.update_engine_property (info.symbol, info.name);
#endif

    if (!m_panel_open)
        return;

    m_panel_client.prepare (m_instance);
    m_panel_client.update_factory_info (m_instance, info);
    m_panel_client.send ();
}

void
WaylandFrontEnd::drop_keyboard ()
{
    stop_repeat ();   // the grab its key came from is going

    if (!m_v1_keyboard)
        return;
    // Destroy the proxy rather than sending wl_keyboard::release: that request
    // only exists since wl_keyboard version 3, and grab_keyboard creates the
    // keyboard as a child new_id of the version-1 zwp_input_method_context_v1,
    // so the proxy inherits version 1. Sending release is a fatal protocol
    // error ("invalid method 0 (since 1 < 3)") that kills the connection. v1
    // has no ungrab request; the grab ends with the context.
    wl_keyboard_destroy (m_v1_keyboard);
    m_v1_keyboard = 0;
}

// v1 grabs the keyboard through the version-1 context, and the wl_keyboard
// that hands back is version 1 too, which has no repeat_info: held keys the
// engine took repeated at our defaults whatever the desktop was set to. The
// seat's own keyboard, bound at its version, has it. Nothing else is read from
// it -- the grab is still where the keys come from.
void
WaylandFrontEnd::update_seat_keyboard ()
{
    bool want = m_proto == PROTO_V1 && m_seat &&
                (m_seat_caps & WL_SEAT_CAPABILITY_KEYBOARD) &&
                wl_proxy_get_version ((struct wl_proxy *) m_seat) >= WL_KEYBOARD_REPEAT_INFO_SINCE_VERSION;

    if (want && !m_seat_keyboard) {
        m_seat_keyboard = wl_seat_get_keyboard (m_seat);
        if (m_seat_keyboard)
            wl_keyboard_add_listener (m_seat_keyboard, &seat_kb_listener, this);
    } else if (!want && m_seat_keyboard) {
        // At least version 4 by the test above, so release exists.
        wl_keyboard_release (m_seat_keyboard);
        m_seat_keyboard = 0;
    }
}

/* ------------------------------------------------------------------ */
/* Registry                                                            */
/* ------------------------------------------------------------------ */

void
WaylandFrontEnd::registry_global (uint32_t name, const char *interface, uint32_t version)
{
    if (!strcmp (interface, wl_seat_interface.name)) {
        if (!m_seat) {
            uint32_t v = version < 7 ? version : 7;
            m_seat = static_cast<wl_seat *> (
                wl_registry_bind (m_registry, name, &wl_seat_interface, v));
            m_seat_name = name;
            // Now, before the next roundtrip: the compositor answers the bind
            // with the seat's capabilities and does not repeat them unless they
            // change, and an event for a proxy with no listener is dropped.
            if (m_seat)
                wl_seat_add_listener (m_seat, &seat_listener, this);
        }
    } else if (!strcmp (interface, zwp_input_method_v1_interface.name)) {
        m_v1_input_method = static_cast<zwp_input_method_v1 *> (
            wl_registry_bind (m_registry, name, &zwp_input_method_v1_interface, 1));
        // Listen from the bind, as for the seat: a compositor with a text field
        // already focused activates us right away (KWin does), and that event
        // would be dropped with no listener. Before init () is done the
        // handlers only note it.
        if (m_v1_input_method)
            zwp_input_method_v1_add_listener (m_v1_input_method, &v1_im_listener, this);
    } else if (!strcmp (interface, zwp_input_method_manager_v2_interface.name)) {
        m_v2_manager = static_cast<zwp_input_method_manager_v2 *> (
            wl_registry_bind (m_registry, name,
                              &zwp_input_method_manager_v2_interface, 1));
    } else if (!strcmp (interface, zwp_virtual_keyboard_manager_v1_interface.name)) {
        m_vk_manager = static_cast<zwp_virtual_keyboard_manager_v1 *> (
            wl_registry_bind (m_registry, name,
                              &zwp_virtual_keyboard_manager_v1_interface, 1));
    } else if (!strcmp (interface, zwp_input_panel_v1_interface.name)) {
        m_v1_input_panel = static_cast<zwp_input_panel_v1 *> (
            wl_registry_bind (m_registry, name, &zwp_input_panel_v1_interface, 1));
    } else if (!strcmp (interface, wl_compositor_interface.name)) {
        // Up to 6, which is where wl_surface gains preferred_buffer_scale --
        // how the candidate surface learns it is on a HiDPI output.
        //
        // The ceiling has to be a compile-time one. The surface listener in
        // utils/candidates is as long as the headers this was built against
        // made it, and libwayland dispatches an event by indexing that array
        // with the opcode, unchecked. Asking for 6 where the headers stopped at
        // 4 would have the compositor send an event past the end of it.
        //
        // wl_compositor_interface.version cannot serve: that struct lives in
        // libwayland-client, so it reports the runtime library rather than the
        // headers. Keep it as a second ceiling anyway, for the reverse case of
        // a library older than the headers.
        //
        // No #ifdef on the 6: configure requires wayland-client 1.22, the
        // release that added both this event and the wl_pointer one the
        // candidate window's listener is initialised with, so headers without
        // it cannot build this tree at all.
        uint32_t want = 6;
        if (want > (uint32_t) wl_compositor_interface.version)
            want = (uint32_t) wl_compositor_interface.version;
        uint32_t v = version < want ? version : want;
        m_compositor = static_cast<wl_compositor *> (
            wl_registry_bind (m_registry, name, &wl_compositor_interface, v));
    } else if (!strcmp (interface, wl_shm_interface.name)) {
        m_shm = static_cast<wl_shm *> (
            wl_registry_bind (m_registry, name, &wl_shm_interface, 1));
    }
}

void
WaylandFrontEnd::registry_global_remove (uint32_t name)
{
    if (name == m_seat_name && m_seat) {
        std::cerr << "Wayland -- exiting: the seat went away.\n";
        m_should_exit = true;
    }
}

/* ------------------------------------------------------------------ */
/* input-method-v1 events                                              */
/* ------------------------------------------------------------------ */

void
WaylandFrontEnd::v1_activate (struct zwp_input_method_context_v1 *context)
{
    // A text field took focus. The context is the only object that accepts text
    // requests, and it lives exactly until the matching deactivate.
    //
    // A compositor may activate the next field without deactivating the last
    // one. End that session as a deactivate would, so the engine sees a
    // focus-out and drops its composition rather than carrying it over.
    if (m_v1_context) {
        leave_focus ();
        zwp_input_method_context_v1_destroy (m_v1_context);
    }
    drop_keyboard ();

    m_v1_context = context;
    m_serial  = 0;
    // An early context got the listener when it was stashed.
    if (!wl_proxy_get_listener (reinterpret_cast<struct wl_proxy *> (m_v1_context)))
        zwp_input_method_context_v1_add_listener (m_v1_context, &v1_context_listener, this);

    // Take the hardware keyboard: without this the compositor keeps routing
    // keys to the application and we never see them. The returned object is a
    // plain wl_keyboard, so the standard listener applies.
    m_v1_keyboard = zwp_input_method_context_v1_grab_keyboard (m_v1_context);
    if (m_v1_keyboard)
        wl_keyboard_add_listener (m_v1_keyboard, &v1_kb_listener, this);

    // A keymap we already compiled stays valid across contexts, but the new
    // context needs its modifier names before it can read our bitmasks.
    send_modifiers_map ();

    enter_focus ();
}

void
WaylandFrontEnd::v2_activate ()
{
    // v2 keeps one input-method object and one grab for the whole session, so
    // there is nothing to create here -- only the focus transition.
    enter_focus ();
}

void
WaylandFrontEnd::v2_deactivate ()
{
    leave_focus ();
}

void
WaylandFrontEnd::v2_done ()
{
    // Each done event bumps the serial that commit () must echo back.
    ++m_serial;
}

void
WaylandFrontEnd::v2_unavailable ()
{
    // Another input method owns this seat; we cannot run.
    std::cerr << "Wayland -- exiting: another input method owns this seat.\n";
    m_should_exit = true;
}

/* ------------------------------------------------------------------ */
/* Focus transitions (shared)                                          */
/* ------------------------------------------------------------------ */

void
WaylandFrontEnd::enter_focus ()
{
    ensure_instance ();
    if (m_instance < 0)
        return;   // ensure_instance () has said why

    m_preedit_str = WideString ();
    m_preedit_caret = 0;
    m_focused = true;
    // Belongs to the text input we just left. The new one says so itself with a
    // content_type event; until then assume an ordinary field, which is what
    // both protocols' initial purpose ("normal") means.
    m_password_field = false;
    SCIM_DEBUG_FRONTEND (2) << "Wayland -- activate: protocol=" << proto_name ()
                            << " siid=" << m_instance
                            << " xkb=" << (m_xkb_state ? 1 : 0) << "\n";

    if (m_panel_open) {
        m_panel_client.prepare (m_instance);
        m_panel_client.register_input_context (m_instance, get_instance_uuid (m_instance));
        m_panel_client.focus_in (m_instance, get_instance_uuid (m_instance));
        // Report the real state: turning the panel on unconditionally would
        // show the engine as active while keys still go straight to the app.
        if (m_im_on) m_panel_client.turn_on  (m_instance);
        else         m_panel_client.turn_off (m_instance);
        m_panel_client.send ();
    }
    // Outside the block above: this also drives the kimpanel engine indicator,
    // which is there whether or not scim-panel-gtk is running. Gating it on the
    // panel connection left the Plasma indicator stale on every focus change in
    // a session without one.
    panel_req_update_factory_info ();

    // The real state, as for the panel above: enabled while the IM is off,
    // kimpanel showed the engine as active for keys going straight through.
    if (m_sink)
        m_sink->enable (m_im_on);
#ifdef SCIM_HAS_CANDIDATES_WAYLAND
    // Only now is there a text input for the compositor to place the popup
    // against; see CandidatesWayland::set_active (). Activation is a protocol
    // state no other candidate UI has, so it stays off the sink interface.
    if (m_candidates_ui.is_ready ())
        m_candidates_ui.set_active (true);
#endif
    focus_in (m_instance);
}

void
WaylandFrontEnd::leave_focus ()
{
    stop_repeat ();   // nothing to repeat into once the field is gone

    if (m_instance >= 0 && m_focused) {
        if (m_panel_open) {
            m_panel_client.prepare (m_instance);
            m_panel_client.turn_off (m_instance);
            m_panel_client.focus_out (m_instance);
            m_panel_client.send ();
        }
        focus_out (m_instance);
        reset (m_instance);
    }

    m_focused = false;
    m_password_field = false;
    m_preedit_str = WideString ();
    m_preedit_attrs = AttributeList ();
    m_preedit_caret = 0;
    m_preedit_shown = false;
    if (!m_on_the_spot)
        preedit_to_panel (false);

    if (m_sink) {
        m_sink->show_aux_string (false);
        m_sink->show_lookup_table (false);
        m_sink->enable (false);
    }
#ifdef SCIM_HAS_CANDIDATES_WAYLAND
    // Staying unmapped until the compositor activates us again: the surface we
    // would be positioned against is going away.
    if (m_candidates_ui.is_ready ())
        m_candidates_ui.set_active (false);
#endif
}

void
WaylandFrontEnd::v1_deactivate (struct zwp_input_method_context_v1 *context)
{
    // The compositor names the context it is retiring. Only the current one
    // ends the session: a late deactivate for an earlier context -- one an
    // activate already replaced, which then arrives as that stale object or,
    // once we destroyed it, as null -- must leave the current field's focus
    // and keyboard grab alone.
    if (!context || context != m_v1_context) {
        if (context)
            zwp_input_method_context_v1_destroy (context);
        return;
    }

    leave_focus ();
    drop_keyboard ();
    zwp_input_method_context_v1_destroy (m_v1_context);
    m_v1_context = 0;
}

/* ------------------------------------------------------------------ */
/* input-method-context-v1 events                                      */
/* ------------------------------------------------------------------ */

void
WaylandFrontEnd::ctx_surrounding_text (const char * /*text*/, uint32_t /*cursor*/,
                                         uint32_t /*anchor*/)
{
    // TODO: feed surrounding text to the engine (update_surrounding_text) once
    // the engine-side plumbing is wired. Same gap as the v2 frontend.
}

void
WaylandFrontEnd::ctx_reset ()
{
    // The application dropped its input state (e.g. the text changed under us).
    if (m_instance >= 0)
        reset (m_instance);
    m_preedit_str = WideString ();
    m_preedit_caret = 0;
}

void
WaylandFrontEnd::ctx_content_type (uint32_t hint, uint32_t purpose)
{
    // Neither input-method XML carries the content_purpose enum -- both defer to
    // the text-input protocol, which lives on the compositor's side and is not
    // vendored here -- so the two values acted on are spelled out.
    // zwp_text_input_v1 (what v1's content_type reports) and zwp_text_input_v3
    // (v2's) agree that password is 8. Only v3 defines 9 as pin; v1 numbers date
    // there, which is why it is read on v2 alone.
    const uint32_t PURPOSE_PASSWORD = 8;
    const uint32_t PURPOSE_V3_PIN   = 9;

    // Qt marks a password field by its hints alone (hidden text, purpose
    // normal). Both protocols give hidden_text the value 0x40. Sensitive_data
    // (0x80) alone is not taken: GTK sends it for its "private" hint, which a
    // browser may set on every field of a private window.
    const uint32_t HINT_HIDDEN_TEXT = 0x40;

    bool sensitive = (purpose == PURPOSE_PASSWORD) ||
                     (m_proto == PROTO_V2 && purpose == PURPOSE_V3_PIN) ||
                     (hint & HINT_HIDDEN_TEXT);

    if (sensitive == m_password_field)
        return;

    m_password_field = sensitive;
    if (!m_password_field)
        return;

    // Entering the field: drop anything the engine was composing before it can
    // be drawn anywhere. Everything from here on is forwarded untouched, so
    // nothing would come along later to clear it.
    if (m_instance >= 0)
        reset (m_instance);
    m_preedit_str   = WideString ();
    m_preedit_attrs = AttributeList ();
    m_preedit_caret = 0;
    m_preedit_shown = false;
    if (m_on_the_spot) clear_preedit_on_app ();
    else               preedit_to_panel (false);
    if (m_sink) {
        m_sink->show_aux_string (false);
        m_sink->show_lookup_table (false);
    }
    if (m_display)
        wl_display_flush (m_display);

    // The hint is only as good as the toolkit that sets it, so say when it was
    // honoured; "the IME did nothing in that one field" is otherwise a puzzle.
    SCIM_DEBUG_FRONTEND (2) << "Wayland -- password/PIN field: "
                               "passing keys through untouched.\n";

    // TODO: the remaining purposes and hints (digits-only, URL, e-mail) could
    // pick a conversion mode per field once the backend exposes one. Only the
    // sensitive ones are acted on here, because those are the ones where doing
    // nothing is a leak rather than a missing convenience.
}

void
WaylandFrontEnd::ctx_invoke_action (uint32_t button, uint32_t index)
{
    // The user clicked in the preedit the application draws, and index is
    // the byte offset of the click in it -- the text_input_v1 client's
    // invoke_action, passed on. Not a click on our candidates: those reach
    // our own surface's wl_pointer, as on v2. Move the caret there, as the
    // reference input methods do with a left click.
    if (button != BTN_LEFT || m_instance < 0 || !m_focused || m_preedit_str.empty ())
        return;

    // Bytes to characters: the engine counts the latter.
    unsigned int pos = 0;
    size_t bytes = 0;
    while (pos < m_preedit_str.length ()) {
        bytes += utf8_wcstombs (m_preedit_str.substr (pos, 1)).length ();
        if (bytes > index)
            break;
        ++pos;
    }
    move_preedit_caret (m_instance, pos);
}

void
WaylandFrontEnd::ctx_commit_state (uint32_t serial)
{
    // Every commit_string / preedit_string must echo the newest serial, or the
    // compositor discards the request as stale.
    m_serial = serial;
}

void
WaylandFrontEnd::ctx_preferred_language (const char * /*language*/)
{
    // The engine is chosen by SCIM config, not per text field; ignoring this
    // keeps the active engine stable while the user moves between fields.
}

/* ------------------------------------------------------------------ */
/* Grabbed keyboard events                                             */
/* ------------------------------------------------------------------ */

void
WaylandFrontEnd::kb_keymap (uint32_t format, int32_t fd, uint32_t size)
{
    stop_repeat ();   // the held key may mean something else now

    // Mirror the keymap onto the virtual keyboard so keycodes we forward are
    // interpreted identically by the compositor. v1 forwards through the
    // context, which already shares the seat keymap, so this is v2 only.
    if (m_proto == PROTO_V2 && m_virtual_keyboard)
        zwp_virtual_keyboard_v1_keymap (m_virtual_keyboard, format, fd, size);

    if (format == XKB_KEYMAP_FORMAT_TEXT_V1 && m_xkb_context) {
        char *map = static_cast<char *> (
            mmap (0, size, PROT_READ, MAP_PRIVATE, fd, 0));
        if (map != MAP_FAILED) {
            struct xkb_keymap *keymap = xkb_keymap_new_from_string (
                m_xkb_context, map, XKB_KEYMAP_FORMAT_TEXT_V1,
                XKB_KEYMAP_COMPILE_NO_FLAGS);
            munmap (map, size);
            if (keymap) {
                if (m_xkb_state)  xkb_state_unref (m_xkb_state);
                if (m_xkb_keymap) xkb_keymap_unref (m_xkb_keymap);
                m_xkb_keymap = keymap;
                m_xkb_state  = xkb_state_new (m_xkb_keymap);
                send_modifiers_map ();
            }
        }
    }

    close (fd);
}

void
WaylandFrontEnd::kb_key (uint32_t serial, uint32_t time, uint32_t key, uint32_t state)
{
    // v1 can only speak through a live context; v2 through its input method.
    bool can_send = (m_proto == PROTO_V2) ? (m_v2_input_method != 0)
                                          : (m_v1_context != 0);

    // Any other key pressed, or the repeated one let go, ends the repeat --
    // as it does in a toolkit's own repeat.
    if (m_repeating && (state == WL_KEYBOARD_KEY_STATE_PRESSED || key == m_repeat_key))
        stop_repeat ();

    if (m_instance < 0 || !m_xkb_state || !can_send) {
        // No engine / keymap / context yet: pass the key straight through.
        if (can_send) {
            m_have_current_key      = true;
            m_current_key_serial    = serial;
            m_current_key_time      = time;
            m_current_key_code      = key;
            m_current_key_state     = state;
            m_current_key_forwarded = false;
            proto_forward_key ();
            m_have_current_key      = false;
            wl_display_flush (m_display);
        }
        return;
    }

    m_have_current_key      = true;
    m_current_key_serial    = serial;
    m_current_key_time      = time;
    m_current_key_code      = key;
    m_current_key_state     = state;
    m_current_key_forwarded = false;

    KeyEvent scimkey = wayland_key_to_scim (key, state);
    scimkey.mask &= m_valid_key_mask;

    // Hotkeys come first and are checked whether or not the engine is on --
    // otherwise the trigger that turns it back on would itself be swallowed.
    // Focus is still required: with no active text input there is nowhere to
    // send a commit, so toggling the engine could only mislead, and consuming
    // the key would take it from an application that may use it as a shortcut.
    // A password or PIN field takes nothing but the hotkeys: the engine never
    // sees the keys, so nothing is composed and nothing is drawn. The hotkeys
    // stay live so the user can still toggle the engine for the next field.
    bool consumed = false;
    bool hotkey = false;
    if (m_focused && filter_hotkeys (scimkey)) {
        consumed = true;
        hotkey = true;
    } else if (m_focused && m_im_on && !m_password_field) {
        consumed = process_key_event (m_instance, scimkey);
    }

    SCIM_DEBUG_FRONTEND (3) << "Wayland key: evdev=" << key
                            << " sym=0x" << std::hex << scimkey.code
                            << " mask=0x" << scimkey.mask << std::dec
                            << " state=" << state
                            << " focused=" << m_focused
                            << " im_on=" << m_im_on
                            << " siid=" << m_instance
                            << " hotkey=" << hotkey
                            << " consumed=" << consumed << "\n";

    // A key release is never consumed, whatever the engine says. Engines report
    // releases as handled (scim-tables returns true for every one) because they
    // have no use for them, but swallowing a release leaves the compositor
    // believing the key is still held, and it autorepeats forever. Same fix as
    // the ibus frontend's IBUS_RELEASE_MASK guard.
    if (state != WL_KEYBOARD_KEY_STATE_PRESSED)
        consumed = false;

    // A key the engine took never reaches the application, so nothing would
    // repeat it: hold BackSpace in a preedit and one character went. Repeat it
    // to the engine ourselves. Not a hotkey, which acts once, and not a key the
    // engine forwarded: the application has that press and repeats it itself,
    // and ours would hand it a second stream of presses.
    if (consumed && !hotkey && !m_current_key_forwarded)
        start_repeat (key);

    if (!consumed && !m_current_key_forwarded)
        forward_current_key ();

    m_have_current_key = false;
    wl_display_flush (m_display);
}

void
WaylandFrontEnd::kb_repeat_info (int32_t rate, int32_t delay)
{
    m_repeat_rate  = rate > 0 ? rate : 0;
    m_repeat_delay = delay > 0 ? delay : 0;
    if (m_repeat_rate == 0)
        stop_repeat ();
}

void
WaylandFrontEnd::start_repeat (uint32_t key)
{
    // Modifiers and the like do not repeat; the keymap says which keys do.
    if (m_repeat_fd < 0 || m_repeat_rate <= 0 || !m_xkb_keymap ||
        !xkb_keymap_key_repeats (m_xkb_keymap, key + 8))
        return;

    long interval_ms = 1000 / m_repeat_rate;
    if (interval_ms < 1) interval_ms = 1;
    long delay_ms = m_repeat_delay > 0 ? m_repeat_delay : 1;

    struct itimerspec spec;
    spec.it_value.tv_sec     = delay_ms / 1000;
    spec.it_value.tv_nsec    = (delay_ms % 1000) * 1000000L;
    spec.it_interval.tv_sec  = interval_ms / 1000;
    spec.it_interval.tv_nsec = (interval_ms % 1000) * 1000000L;

    if (timerfd_settime (m_repeat_fd, 0, &spec, 0) == 0) {
        m_repeat_key = key;
        m_repeating  = true;
    }
}

void
WaylandFrontEnd::stop_repeat ()
{
    if (!m_repeating)
        return;
    m_repeating = false;

    struct itimerspec off;
    memset (&off, 0, sizeof (off));
    if (m_repeat_fd >= 0)
        timerfd_settime (m_repeat_fd, 0, &off, 0);
}

void
WaylandFrontEnd::fire_repeat ()
{
    bool can_send = (m_proto == PROTO_V2) ? (m_v2_input_method != 0)
                                          : (m_v1_context != 0);
    if (m_instance < 0 || !m_xkb_state || !can_send ||
        !m_focused || !m_im_on || m_password_field) {
        stop_repeat ();
        return;
    }

    struct timespec now;
    clock_gettime (CLOCK_MONOTONIC, &now);

    m_have_current_key      = true;
    m_current_key_time      = (uint32_t) (now.tv_sec * 1000 + now.tv_nsec / 1000000);
    m_current_key_code      = m_repeat_key;
    m_current_key_state     = WL_KEYBOARD_KEY_STATE_PRESSED;
    m_current_key_forwarded = false;

    // With the modifiers as they are now, as a toolkit's repeat does.
    KeyEvent scimkey = wayland_key_to_scim (m_repeat_key, WL_KEYBOARD_KEY_STATE_PRESSED);
    scimkey.mask &= m_valid_key_mask;

    bool consumed = process_key_event (m_instance, scimkey);

    // The engine let the key go -- BackSpace has emptied the preedit, say -- or
    // forwarded it itself. Either way the application gets it as a press and
    // repeats it from here on, and the real release reaches it as every
    // unconsumed key does. That is what happens on X11, where BackSpace goes
    // on into the text.
    if (!consumed || m_current_key_forwarded) {
        stop_repeat ();
        if (!m_current_key_forwarded)
            forward_current_key ();
    }

    m_have_current_key = false;
    wl_display_flush (m_display);
}

void
WaylandFrontEnd::kb_modifiers (uint32_t serial, uint32_t mods_depressed,
                                 uint32_t mods_latched, uint32_t mods_locked, uint32_t group)
{
    if (m_xkb_state)
        xkb_state_update_mask (m_xkb_state, mods_depressed, mods_latched,
                               mods_locked, 0, 0, group);
    // Mirror the modifier state back so the application sees the same shift /
    // ctrl state we do while we hold the grab.
    if (m_proto == PROTO_V2) {
        if (m_virtual_keyboard)
            zwp_virtual_keyboard_v1_modifiers (m_virtual_keyboard, mods_depressed,
                                               mods_latched, mods_locked, group);
    } else if (m_v1_context) {
        zwp_input_method_context_v1_modifiers (m_v1_context, serial, mods_depressed,
                                              mods_latched, mods_locked, group);
    }
}

/* ------------------------------------------------------------------ */
/* Key translation / forwarding                                        */
/* ------------------------------------------------------------------ */

void
WaylandFrontEnd::send_modifiers_map ()
{
    // The bitmasks we pass to the context's modifiers/keysym requests are the
    // seat keymap's, so hand over that keymap's modifier names in index order
    // for the compositor to interpret them. wl_array holds the names as a
    // sequence of NUL-terminated strings.
    if (!m_v1_context || !m_xkb_keymap)
        return;

    struct wl_array map;
    wl_array_init (&map);

    xkb_mod_index_t num = xkb_keymap_num_mods (m_xkb_keymap);
    for (xkb_mod_index_t i = 0; i < num; ++i) {
        const char *name = xkb_keymap_mod_get_name (m_xkb_keymap, i);
        if (!name)
            name = "";
        size_t len = strlen (name) + 1;
        void *p = wl_array_add (&map, len);
        if (!p)
            break;
        memcpy (p, name, len);
    }

    zwp_input_method_context_v1_modifiers_map (m_v1_context, &map);
    wl_array_release (&map);
}

KeyEvent
WaylandFrontEnd::wayland_key_to_scim (uint32_t key, uint32_t state) const
{
    // evdev keycode -> xkb keycode.
    xkb_keycode_t keycode = key + 8;
    xkb_keysym_t sym = xkb_state_key_get_one_sym (m_xkb_state, keycode);

    uint16 mask = 0;
    if (xkb_state_mod_name_is_active (m_xkb_state, XKB_MOD_NAME_SHIFT,
                                      XKB_STATE_MODS_EFFECTIVE) > 0)
        mask |= SCIM_KEY_ShiftMask;
    if (xkb_state_mod_name_is_active (m_xkb_state, XKB_MOD_NAME_CAPS,
                                      XKB_STATE_MODS_EFFECTIVE) > 0)
        mask |= SCIM_KEY_CapsLockMask;
    if (xkb_state_mod_name_is_active (m_xkb_state, XKB_MOD_NAME_CTRL,
                                      XKB_STATE_MODS_EFFECTIVE) > 0)
        mask |= SCIM_KEY_ControlMask;
    if (xkb_state_mod_name_is_active (m_xkb_state, XKB_MOD_NAME_ALT,
                                      XKB_STATE_MODS_EFFECTIVE) > 0)
        mask |= SCIM_KEY_AltMask;
    if (xkb_state_mod_name_is_active (m_xkb_state, XKB_MOD_NAME_LOGO,
                                      XKB_STATE_MODS_EFFECTIVE) > 0)
        mask |= SCIM_KEY_SuperMask;
    if (xkb_state_mod_name_is_active (m_xkb_state, XKB_MOD_NAME_NUM,
                                      XKB_STATE_MODS_EFFECTIVE) > 0)
        mask |= SCIM_KEY_NumLockMask;

    if (state != WL_KEYBOARD_KEY_STATE_PRESSED)
        mask |= SCIM_KEY_ReleaseMask;

    // xkb keysyms use the X11 keysym numbering, matching scim's key codes.
    return KeyEvent (static_cast<uint32> (sym), mask);
}

void
WaylandFrontEnd::forward_current_key ()
{
    if (!m_have_current_key || m_current_key_forwarded)
        return;
    proto_forward_key ();
    m_current_key_forwarded = true;
}

/* ------------------------------------------------------------------ */
/* Backend -> compositor (text input transport)                        */
/* ------------------------------------------------------------------ */

void
WaylandFrontEnd::send_preedit ()
{
    // No protocol guard here: proto_send_preedit () checks the object that the
    // negotiated generation actually uses. Testing m_v1_context would silently
    // drop every preedit on v2, where that pointer is always null because v2 has
    // no per-activation context.
    String utf8 = utf8_wcstombs (m_preedit_str);

    int caret = m_preedit_caret;
    if (caret < 0) caret = 0;
    if (caret > (int) m_preedit_str.length ()) caret = (int) m_preedit_str.length ();
    String prefix = utf8_wcstombs (m_preedit_str.substr (0, caret));

    proto_send_preedit (utf8, static_cast<int32_t> (prefix.length ()));
    wl_display_flush (m_display);
}

/* ------------------------------------------------------------------ */
/* Protocol-specific operations                                        */
/* ------------------------------------------------------------------ */

const char *
WaylandFrontEnd::proto_name () const
{
    return m_proto == PROTO_V2 ? "input-method-v2"
         : m_proto == PROTO_V1 ? "input-method-v1"
                               : "none";
}

void
WaylandFrontEnd::proto_start_grab ()
{
    if (m_proto == PROTO_V2) {
        if (!m_v2_input_method || m_v2_grab)
            return;
        m_v2_grab = zwp_input_method_v2_grab_keyboard (m_v2_input_method);
        if (m_v2_grab)
            zwp_input_method_keyboard_grab_v2_add_listener (m_v2_grab,
                                                           &v2_grab_listener, this);
    }
    // v1 grabs per context, from v1_activate ().
}

void
WaylandFrontEnd::proto_send_preedit (const String &utf8, int32_t cursor)
{
    // An empty preedit must reach the application as a null string rather than
    // as "". set_preedit_string's text argument is not nullable, so the only way
    // to send null is to skip the request entirely and let commit apply the
    // pending state's initial value. It matters because GTK raises preedit-start
    // and preedit-end on that string becoming non-null and null again, not on
    // its length: an empty-but-not-null preedit leaves VTE terminals with
    // im_preedit_active still set, and they stop painting their cursor until a
    // focus change. gnome-shell normalizes "" to null on its own, so the symptom
    // only shows on compositors that relay what we send verbatim.
    //
    // A negative cursor index means "no cursor" and is still wanted by v1 below,
    // whose text argument leaves us no equivalent of null.
    if (!utf8.length ())
        cursor = -1;

    if (m_proto == PROTO_V2) {
        if (!m_v2_input_method)
            return;
        if (utf8.length ())
            zwp_input_method_v2_set_preedit_string (m_v2_input_method,
                                                   utf8.c_str (),
                                                   cursor, cursor);
        zwp_input_method_v2_commit (m_v2_input_method, m_serial);
        return;
    }

    if (!m_v1_context)
        return;
    // preedit_cursor is consumed by the following preedit_string, so it has to
    // be sent first; the index is a byte offset into the preedit text.
    zwp_input_method_context_v1_preedit_cursor (m_v1_context, cursor);
    // The "commit" argument is what the application should keep if the preedit
    // is dropped without us committing (e.g. on unfocus). Empty: SCIM discards
    // uncommitted input on reset / focus_out, and every other frontend behaves
    // that way, so leaving raw phonetic keys behind would be inconsistent.
    zwp_input_method_context_v1_preedit_string (m_v1_context, m_serial,
                                               utf8.c_str (), "");
}

void
WaylandFrontEnd::proto_clear_preedit ()
{
    proto_send_preedit (String (""), 0);
}

void
WaylandFrontEnd::proto_commit_string (const String &utf8)
{
    if (m_proto == PROTO_V2) {
        if (!m_v2_input_method)
            return;
        // The preedit is cleared by omission: not sending set_preedit_string in
        // this batch leaves the pending preedit at its initial value, and commit
        // replaces the current state with the pending one. Sending "" instead
        // would clear the text but keep it non-null, which is the case VTE
        // terminals mishandle (see proto_send_preedit ()).
        zwp_input_method_v2_commit_string (m_v2_input_method, utf8.c_str ());
        zwp_input_method_v2_commit (m_v2_input_method, m_serial);
        return;
    }

    if (!m_v1_context)
        return;
    // Drop the preedit before committing: the application would otherwise keep
    // showing the composing text next to the text we just committed.
    proto_clear_preedit ();
    zwp_input_method_context_v1_commit_string (m_v1_context, m_serial, utf8.c_str ());
}

void
WaylandFrontEnd::proto_forward_key ()
{
    // Forward the original evdev keycode rather than reconstructing one from the
    // keysym, so the compositor sees exactly what the user pressed.
    if (m_proto == PROTO_V2) {
        if (m_virtual_keyboard)
            zwp_virtual_keyboard_v1_key (m_virtual_keyboard, m_current_key_time,
                                         m_current_key_code, m_current_key_state);
        return;
    }

    if (m_v1_context)
        // v1 also wants the keyboard event's own serial, as the protocol
        // requires: "the arguments should be the ones from the
        // wl_keyboard::key event".
        zwp_input_method_context_v1_key (m_v1_context, m_current_key_serial,
                                         m_current_key_time, m_current_key_code,
                                         m_current_key_state);
}

bool
WaylandFrontEnd::proto_candidates_init ()
{
#ifdef SCIM_HAS_CANDIDATES_WAYLAND
    if (!m_compositor || !m_shm)
        return false;
    if (m_proto == PROTO_V2)
        return m_v2_input_method &&
               m_candidates_ui.init (m_display, m_compositor, m_shm,
                                     m_v2_input_method, m_seat);
    return m_v1_input_panel &&
           m_candidates_ui.init_input_panel (m_display, m_compositor, m_shm,
                                             m_v1_input_panel, m_seat);
#else
    return false;
#endif
}

void
WaylandFrontEnd::clear_preedit_on_app ()
{
    proto_clear_preedit ();
}

void
WaylandFrontEnd::preedit_to_panel (bool visible)
{
    if (m_sink) {
        m_sink->update_preedit_string (m_preedit_str, m_preedit_attrs);
        m_sink->update_preedit_caret (m_preedit_caret);
        m_sink->show_preedit_string (visible);
    }
}

void
WaylandFrontEnd::update_preedit_caret (int id, int caret)
{
    if (id != m_instance) return;
    m_preedit_caret = caret;
    if (m_on_the_spot) send_preedit ();
    else               preedit_to_panel (m_preedit_shown);
}

void
WaylandFrontEnd::update_preedit_string (int id, const WideString & str,
                                          const AttributeList & attrs)
{
    if (id != m_instance) return;
    m_preedit_str   = str;
    m_preedit_attrs = attrs;
    if (m_preedit_caret > (int) str.length ())
        m_preedit_caret = (int) str.length ();
    if (m_on_the_spot) send_preedit ();
    else               preedit_to_panel (m_preedit_shown);
}

void
WaylandFrontEnd::show_preedit_string (int id)
{
    if (id != m_instance) return;
    m_preedit_shown = true;
    if (m_on_the_spot) send_preedit ();
    else               preedit_to_panel (true);
}

void
WaylandFrontEnd::hide_preedit_string (int id)
{
    if (id != m_instance) return;
    m_preedit_shown = false;
    m_preedit_str   = WideString ();
    m_preedit_attrs = AttributeList ();
    m_preedit_caret = 0;
    if (m_on_the_spot) {
        clear_preedit_on_app ();
        if (m_display)
            wl_display_flush (m_display);
    } else {
        preedit_to_panel (false);
    }
}

void
WaylandFrontEnd::commit_string (int id, const WideString & str)
{
    if (id != m_instance) return;
    proto_commit_string (utf8_wcstombs (str));
    wl_display_flush (m_display);
}

void
WaylandFrontEnd::forward_key_event (int id, const KeyEvent & /*key*/)
{
    if (id != m_instance) return;
    // Forward the physical key currently being processed. We forward the
    // original evdev keycode rather than reconstructing one from the keysym,
    // so the compositor sees exactly what the user pressed.
    forward_current_key ();
}

/* ------------------------------------------------------------------ */
/* Aux + candidate lookup table -> panel renderer or kimpanel           */
/* ------------------------------------------------------------------ */

#ifdef SCIM_HAS_CANDIDATES_WAYLAND

void
WaylandFrontEnd::configure_candidates_ui ()
{
    if (!m_candidates_ui.is_ready ())
        return;
    m_candidates_ui.ui ().set_theme (scim_candidates_theme_from_config (m_config));
}

#endif // SCIM_HAS_CANDIDATES_WAYLAND

// Not under either #ifdef: whichever candidate UI was built reports its actions
// through these, so gating them on one of the two leaves the other calling a
// symbol that does not exist -- and a frontend module only finds that out when
// the launcher dlopen()s it.

void
WaylandFrontEnd::select_sink ()
{
    CandidatesSink *want = 0;

    // kimpanel first when a panel widget is there, then our own surface --
    // the same order the IM modules use, so adding or removing the applet has
    // the same effect wherever SCIM is running.
    //
    // It is not the free choice it is on X11, and the difference is worth
    // knowing. A candidate list has to sit next to the text being typed, and
    // our surface is placed by the compositor for exactly that
    // (zwp_input_popup_surface_v2 is anchored to the text cursor, and a v1
    // overlay panel is positioned against the focused text input). kimpanel is
    // told where to draw with UpdateSpotLocation in screen coordinates -- a
    // number no Wayland client can learn, and could not act on if it did -- so
    // it draws wherever it last did, typically a corner of the screen.
    //
    // Preferring it anyway follows from what its presence means: a kimpanel
    // widget is not on any desktop by default, so one being there is a choice
    // somebody made. Honouring it everywhere, and letting them undo it by
    // removing the applet, beats second-guessing that choice on the session
    // types where we happen to place the list better ourselves.
#ifdef SCIM_HAS_KIMPANEL
    // Only while a panel widget is actually listening; kimpanel draws nothing
    // itself, so without one every update would go nowhere.
    if (m_kimpanel.is_connected () && m_kimpanel.panel_present ())
        want = &m_kimpanel;
#endif
#ifdef SCIM_HAS_CANDIDATES_WAYLAND
    if (!want && m_candidates_ui.is_ready ())
        want = &m_candidates_ui;
#endif

    if (m_sink_selected && want == m_sink)
        return;
    m_sink_selected = true;

    // Take down whatever the outgoing one is showing: it has no idea it is being
    // replaced and would leave a candidate window on screen for good.
    if (m_sink) {
        m_sink->show_preedit_string (false);
        m_sink->show_aux_string (false);
        m_sink->show_lookup_table (false);
        m_sink->remove_engine_property ();
        m_sink->enable (false);
    }

    m_sink = want;

    if (m_sink) {
        m_sink->signal_connect_select_candidate (
            [this] (int idx) { sink_select_candidate (idx); });
        m_sink->signal_connect_page_up (
            [this] () { sink_page_up (); });
        m_sink->signal_connect_page_down (
            [this] () { sink_page_down (); });
        m_sink->signal_connect_move_preedit_caret (
            [this] (int pos) { sink_move_preedit_caret (pos); });

        // Nothing in flight is replayed: the frontend keeps no copy of the aux
        // string or lookup table, and this happens when a panel widget is added
        // or removed rather than mid-composition.
        if (m_im_on && m_focused)
            m_sink->enable (true);
    } else {
        // Preedit still reaches the application, so the user can type and see
        // something -- but any engine that converts through a candidate list is
        // unusable, and silence here makes that look like a broken engine.
        std::cerr << "Wayland -- no candidate UI: the compositor offers no "
                     "surface to draw one on and no kimpanel applet is present. "
                     "Candidates and the aux string will not be shown.\n";
    }

    // Last, and outside the branch: the engine indicator is the one piece of
    // state a panel cannot rediscover on its own, and it goes to kimpanel
    // whether or not kimpanel is the sink.
    panel_req_update_factory_info ();
}

void
WaylandFrontEnd::sink_select_candidate (int cand_index)
{
    if (m_instance >= 0 && m_focused)
        select_candidate (m_instance, cand_index);
}

void
WaylandFrontEnd::sink_page_up ()
{
    if (m_instance >= 0 && m_focused)
        lookup_table_page_up (m_instance);
}

void
WaylandFrontEnd::sink_page_down ()
{
    if (m_instance >= 0 && m_focused)
        lookup_table_page_down (m_instance);
}

void
WaylandFrontEnd::sink_move_preedit_caret (int pos)
{
    if (m_instance >= 0 && m_focused)
        move_preedit_caret (m_instance, pos);
}

#if defined(SCIM_HAS_CANDIDATES_WAYLAND) || defined(SCIM_HAS_KIMPANEL)

void
WaylandFrontEnd::update_aux_string (int id, const WideString & str,
                                      const AttributeList & attrs)
{
    if (id != m_instance) return;
    if (m_sink) m_sink->update_aux_string (str, attrs);
}

void
WaylandFrontEnd::show_aux_string (int id)
{
    if (id != m_instance) return;
    if (m_sink) m_sink->show_aux_string (true);
}

void
WaylandFrontEnd::hide_aux_string (int id)
{
    if (id != m_instance) return;
    if (m_sink) m_sink->show_aux_string (false);
}

void
WaylandFrontEnd::update_lookup_table (int id, const LookupTable & table)
{
    if (id != m_instance) return;
    if (m_sink) m_sink->update_lookup_table (table);
}

void
WaylandFrontEnd::show_lookup_table (int id)
{
    if (id != m_instance) return;
    if (m_sink) m_sink->show_lookup_table (true);
}

void
WaylandFrontEnd::hide_lookup_table (int id)
{
    if (id != m_instance) return;
    if (m_sink) m_sink->show_lookup_table (false);
}

#endif // SCIM_HAS_CANDIDATES_WAYLAND || SCIM_HAS_KIMPANEL

/* ------------------------------------------------------------------ */
/* Static listener trampolines                                         */
/* ------------------------------------------------------------------ */

void
WaylandFrontEnd::handle_registry_global (void *data, struct wl_registry *,
                                           uint32_t name, const char *interface,
                                           uint32_t version)
{
    static_cast<WaylandFrontEnd *> (data)->registry_global (name, interface, version);
}

void
WaylandFrontEnd::handle_registry_global_remove (void *data, struct wl_registry *,
                                                  uint32_t name)
{
    static_cast<WaylandFrontEnd *> (data)->registry_global_remove (name);
}

void
WaylandFrontEnd::handle_seat_capabilities (void *data, struct wl_seat *,
                                           uint32_t caps)
{
    WaylandFrontEnd *self = static_cast<WaylandFrontEnd *> (data);
    self->m_seat_caps = caps;
    self->update_seat_keyboard ();
#ifdef SCIM_HAS_CANDIDATES_WAYLAND
    if (self->m_candidates_ui.is_ready ())
        self->m_candidates_ui.set_seat_capabilities (caps);
#endif
}

void
WaylandFrontEnd::handle_seat_name (void *, struct wl_seat *, const char *)
{
}

void
WaylandFrontEnd::handle_v1_activate (void *data, struct zwp_input_method_v1 *,
                                       struct zwp_input_method_context_v1 *context)
{
    WaylandFrontEnd *self = static_cast<WaylandFrontEnd *> (data);

    if (!self->m_ready) {
        if (self->m_v1_early_context)
            zwp_input_method_context_v1_destroy (self->m_v1_early_context);
        self->m_v1_early_context = context;
        self->m_early_content_type_seen = false;
        self->m_early_serial_seen = false;
        // Listen now: the field's content type (a password field says so here)
        // and serial follow at once, and would be dropped with no listener.
        // Until init () is done the handlers only note them.
        if (context)
            zwp_input_method_context_v1_add_listener (context, &v1_context_listener, self);
    } else if (self->m_proto == PROTO_V1) {
        self->v1_activate (context);
    } else if (context) {
        zwp_input_method_context_v1_destroy (context);   // we run v2
    }
}

void
WaylandFrontEnd::handle_v1_deactivate (void *data, struct zwp_input_method_v1 *,
                                         struct zwp_input_method_context_v1 *context)
{
    WaylandFrontEnd *self = static_cast<WaylandFrontEnd *> (data);

    if (!self->m_ready) {
        if (context && context == self->m_v1_early_context)
            self->m_v1_early_context = 0;
        if (context)
            zwp_input_method_context_v1_destroy (context);
    } else if (self->m_proto == PROTO_V1) {
        self->v1_deactivate (context);
    } else if (context) {
        zwp_input_method_context_v1_destroy (context);
    }
}

void
WaylandFrontEnd::handle_ctx_surrounding_text (void *data, struct zwp_input_method_context_v1 *,
                                                const char *text, uint32_t cursor, uint32_t anchor)
{
    static_cast<WaylandFrontEnd *> (data)->ctx_surrounding_text (text, cursor, anchor);
}

void
WaylandFrontEnd::handle_ctx_reset (void *data, struct zwp_input_method_context_v1 *)
{
    WaylandFrontEnd *self = static_cast<WaylandFrontEnd *> (data);
    if (self->m_ready)   // before, there is nothing to reset yet
        self->ctx_reset ();
}

void
WaylandFrontEnd::handle_ctx_content_type (void *data, struct zwp_input_method_context_v1 *,
                                            uint32_t hint, uint32_t purpose)
{
    WaylandFrontEnd *self = static_cast<WaylandFrontEnd *> (data);

    if (!self->m_ready) {
        self->m_early_content_type_seen = true;
        self->m_early_hint    = hint;
        self->m_early_purpose = purpose;
        return;
    }
    self->ctx_content_type (hint, purpose);
}

void
WaylandFrontEnd::handle_ctx_invoke_action (void *data, struct zwp_input_method_context_v1 *,
                                             uint32_t button, uint32_t index)
{
    WaylandFrontEnd *self = static_cast<WaylandFrontEnd *> (data);
    if (self->m_ready)
        self->ctx_invoke_action (button, index);
}

void
WaylandFrontEnd::handle_ctx_commit_state (void *data, struct zwp_input_method_context_v1 *,
                                            uint32_t serial)
{
    WaylandFrontEnd *self = static_cast<WaylandFrontEnd *> (data);

    if (!self->m_ready) {
        self->m_early_serial_seen = true;
        self->m_early_serial = serial;
        return;
    }
    self->ctx_commit_state (serial);
}

void
WaylandFrontEnd::handle_ctx_preferred_language (void *data, struct zwp_input_method_context_v1 *,
                                                  const char *language)
{
    static_cast<WaylandFrontEnd *> (data)->ctx_preferred_language (language);
}

void
WaylandFrontEnd::handle_v2_activate (void *data, struct zwp_input_method_v2 *)
{
    static_cast<WaylandFrontEnd *> (data)->v2_activate ();
}

void
WaylandFrontEnd::handle_v2_deactivate (void *data, struct zwp_input_method_v2 *)
{
    static_cast<WaylandFrontEnd *> (data)->v2_deactivate ();
}

void
WaylandFrontEnd::handle_v2_surrounding_text (void *data, struct zwp_input_method_v2 *,
                                             const char *text, uint32_t cursor, uint32_t anchor)
{
    static_cast<WaylandFrontEnd *> (data)->ctx_surrounding_text (text, cursor, anchor);
}

void
WaylandFrontEnd::handle_v2_text_change_cause (void *, struct zwp_input_method_v2 *, uint32_t)
{
}

void
WaylandFrontEnd::handle_v2_content_type (void *data, struct zwp_input_method_v2 *,
                                         uint32_t hint, uint32_t purpose)
{
    static_cast<WaylandFrontEnd *> (data)->ctx_content_type (hint, purpose);
}

void
WaylandFrontEnd::handle_v2_done (void *data, struct zwp_input_method_v2 *)
{
    static_cast<WaylandFrontEnd *> (data)->v2_done ();
}

void
WaylandFrontEnd::handle_v2_unavailable (void *data, struct zwp_input_method_v2 *)
{
    static_cast<WaylandFrontEnd *> (data)->v2_unavailable ();
}

void
WaylandFrontEnd::handle_grab_keymap (void *data, struct zwp_input_method_keyboard_grab_v2 *,
                                     uint32_t format, int32_t fd, uint32_t size)
{
    static_cast<WaylandFrontEnd *> (data)->kb_keymap (format, fd, size);
}

void
WaylandFrontEnd::handle_grab_key (void *data, struct zwp_input_method_keyboard_grab_v2 *,
                                  uint32_t serial, uint32_t time, uint32_t key, uint32_t state)
{
    static_cast<WaylandFrontEnd *> (data)->kb_key (serial, time, key, state);
}

void
WaylandFrontEnd::handle_grab_modifiers (void *data, struct zwp_input_method_keyboard_grab_v2 *,
                                        uint32_t serial, uint32_t mods_depressed,
                                        uint32_t mods_latched, uint32_t mods_locked, uint32_t group)
{
    static_cast<WaylandFrontEnd *> (data)->kb_modifiers (serial, mods_depressed,
                                                        mods_latched, mods_locked, group);
}

void
WaylandFrontEnd::handle_grab_repeat_info (void *data, struct zwp_input_method_keyboard_grab_v2 *,
                                          int32_t rate, int32_t delay)
{
    static_cast<WaylandFrontEnd *> (data)->kb_repeat_info (rate, delay);
}

void
WaylandFrontEnd::handle_kb_keymap (void *data, struct wl_keyboard *,
                                     uint32_t format, int32_t fd, uint32_t size)
{
    static_cast<WaylandFrontEnd *> (data)->kb_keymap (format, fd, size);
}

void
WaylandFrontEnd::handle_kb_enter (void *, struct wl_keyboard *, uint32_t,
                                    struct wl_surface *, struct wl_array *)
{
    // The grab is not tied to a surface; focus is tracked via activate.
}

void
WaylandFrontEnd::handle_kb_leave (void *, struct wl_keyboard *, uint32_t,
                                    struct wl_surface *)
{
}

void
WaylandFrontEnd::handle_kb_key (void *data, struct wl_keyboard *, uint32_t serial,
                                  uint32_t time, uint32_t key, uint32_t state)
{
    static_cast<WaylandFrontEnd *> (data)->kb_key (serial, time, key, state);
}

void
WaylandFrontEnd::handle_kb_modifiers (void *data, struct wl_keyboard *, uint32_t serial,
                                        uint32_t mods_depressed, uint32_t mods_latched,
                                        uint32_t mods_locked, uint32_t group)
{
    static_cast<WaylandFrontEnd *> (data)->kb_modifiers (serial, mods_depressed,
                                                           mods_latched, mods_locked, group);
}

void
WaylandFrontEnd::handle_seat_kb_keymap (void *, struct wl_keyboard *, uint32_t,
                                        int32_t fd, uint32_t)
{
    // Ours to close; the grab supplies the keymap that is used.
    if (fd >= 0)
        close (fd);
}

void
WaylandFrontEnd::handle_seat_kb_key (void *, struct wl_keyboard *, uint32_t,
                                     uint32_t, uint32_t, uint32_t)
{
}

void
WaylandFrontEnd::handle_seat_kb_modifiers (void *, struct wl_keyboard *, uint32_t,
                                           uint32_t, uint32_t, uint32_t, uint32_t)
{
}

void
WaylandFrontEnd::handle_kb_repeat_info (void *data, struct wl_keyboard *, int32_t rate, int32_t delay)
{
    static_cast<WaylandFrontEnd *> (data)->kb_repeat_info (rate, delay);
}

/*
vi:ts=4:nowrap:ai:expandtab
*/
