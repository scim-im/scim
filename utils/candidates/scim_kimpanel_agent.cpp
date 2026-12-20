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

#define Uses_SCIM_LOOKUP_TABLE
#define Uses_SCIM_ATTRIBUTE
#define Uses_SCIM_UTILITY
#define Uses_SCIM_DEBUG
#include "scim_private.h"
#include <scim.h>

#include "scim_kimpanel_agent.h"

#include <dbus/dbus.h>
#include <vector>
#include <string>
#include <cstdlib>
#include <cstring>

namespace scim {

// kimpanel D-Bus addresses.
#define KIMPANEL_IM_PATH       "/kimpanel"
#define KIMPANEL_IM_INTERFACE  "org.kde.kimpanel.inputmethod"
#define KIMPANEL_IM_NAME       "org.kde.kimpanel.inputmethod"
#define KIMPANEL_PANEL_IFACE   "org.kde.impanel"
// The panel widget owns this name. Nothing renders our candidates without it.
#define KIMPANEL_PANEL_NAME    "org.kde.impanel"

// The v2 interface is a set of methods on the panel object rather than signals
// broadcast at it. Its SetLookupTable carries the cursor inside the table
// message; the v1 UpdateLookupTable signal cannot, which is why the cursor has
// to be sent separately -- and left stale -- on that path.
#define KIMPANEL_PANEL_PATH    "/org/kde/impanel"
#define KIMPANEL_PANEL_IFACE2  "org.kde.impanel2"

// Values of kimpanel's layout hint. "Not set" is not a missing value: it is
// what tells the panel to keep its own orientation preference, so it stays the
// default until the user configures one here.
#define KIMPANEL_LAYOUT_NOT_SET    0
#define KIMPANEL_LAYOUT_VERTICAL   1
#define KIMPANEL_LAYOUT_HORIZONTAL 2

// Key of the engine indicator property. Properties are colon separated fields
// -- "key:label:icon:tooltip:hint" -- so the key itself must not contain ':'.
#define KIMPANEL_ENGINE_PROP_KEY "/SCIM/Engine"

class KimpanelAgent::KimpanelAgentImpl
{
public:
    DBusConnection *m_conn;

    IntSlot   m_select_candidate;
    VoidSlot  m_page_up;
    VoidSlot  m_page_down;
    IntSlot   m_move_caret;
    VoidSlot  m_exit;
    VoidSlot  m_trigger_engine;

    bool      m_engine_registered;

    // The engine property last sent, empty once removed: what a panel that
    // turns up later has to be told, since it never saw the original.
    String    m_engine_prop;

    // Whether a panel widget is on the bus right now, kept current by
    // NameOwnerChanged rather than sampled once.
    bool      m_panel_present;
    std::function<void (bool)> m_presence_changed;

    // Whether the panel implements org.kde.impanel2.SetLookupTable: -1 until
    // asked, then 0 or 1. Answered once per panel rather than per keystroke,
    // and forgotten again when the panel goes away, since the next one to
    // appear may be a different implementation.
    int       m_has_set_lookup_table;

    // The orientation the user configured, as kimpanel's layout hint.
    int       m_layout;

    // The Enable last sent: -1 if none yet, else 0 or 1. Like the engine
    // property, a panel that only starts listening later never saw it.
    int       m_enabled;

    KimpanelAgentImpl ()
        : m_conn (0), m_engine_registered (false), m_panel_present (false),
          m_has_set_lookup_table (-1), m_layout (KIMPANEL_LAYOUT_NOT_SET),
          m_enabled (-1) { }

    // Tell a panel that has just appeared, or just started listening, what
    // the one before it already knew. Only the process the user is typing
    // in does: each process has an agent, and whichever answered last would
    // otherwise decide what the panel shows.
    void resend_state ()
    {
        if (m_enabled != 1)
            return;
        emit_bool ("Enable", true);
        if (m_engine_prop.length ())
            send_engine_property ();
        else
            flush ();
    }

    ~KimpanelAgentImpl () { close (); }

    void close ()
    {
        if (m_conn) {
            dbus_connection_remove_filter (m_conn, filter_trampoline, this);
            dbus_connection_close (m_conn);
            dbus_connection_unref (m_conn);
            m_conn = 0;
        }
    }

    bool connect ()
    {
        if (m_conn)
            return true;

        DBusError err;
        dbus_error_init (&err);

        m_conn = dbus_bus_get_private (DBUS_BUS_SESSION, &err);
        if (!m_conn || dbus_error_is_set (&err)) {
            SCIM_DEBUG_FRONTEND(1) << "kimpanel -- cannot connect to session bus: "
                                   << (err.message ? err.message : "?") << "\n";
            dbus_error_free (&err);
            if (m_conn) { dbus_connection_unref (m_conn); m_conn = 0; }
            return false;
        }

        dbus_connection_set_exit_on_disconnect (m_conn, FALSE);

        // Whether a panel widget is listening decides whether this agent is
        // usable at all: kimpanel is display-only, so with no host every update
        // is silently discarded and the user gets a preedit and no candidates.
        // The caller asks with panel_present () and draws its own instead.
        //
        // Connecting anyway, rather than failing here, is what lets a widget
        // added later be noticed: the subscription below needs a connection, and
        // the caller cannot poll for something it has no fd for.
        // Own the input-method name so the panel knows an IM is present.
        dbus_bus_request_name (m_conn, KIMPANEL_IM_NAME,
                               DBUS_NAME_FLAG_REPLACE_EXISTING |
                               DBUS_NAME_FLAG_ALLOW_REPLACEMENT,
                               &err);
        dbus_error_free (&err);

        // Listen for panel -> IM signals.
        dbus_bus_add_match (m_conn,
                            "type='signal',interface='" KIMPANEL_PANEL_IFACE "'",
                            &err);
        dbus_error_free (&err);

        // ... and for the panel widget coming or going, so adding it to the
        // desktop takes effect without restarting the input method.
        dbus_bus_add_match (m_conn,
                            "type='signal',"
                            "sender='org.freedesktop.DBus',"
                            "interface='org.freedesktop.DBus',"
                            "member='NameOwnerChanged',"
                            "arg0='" KIMPANEL_PANEL_NAME "'",
                            &err);
        dbus_error_free (&err);

        // Asked only now that the subscription is in place (add_match waits for
        // the bus to confirm it): a panel taking the name before this answers
        // here, and one taking it after arrives as NameOwnerChanged. Asked
        // first, a panel starting in between was never seen at all.
        m_panel_present = dbus_bus_name_has_owner (m_conn, KIMPANEL_PANEL_NAME, &err);
        dbus_error_free (&err);
        dbus_connection_flush (m_conn);

        dbus_connection_add_filter (m_conn, filter_trampoline, this, 0);
        return true;
    }

    /* --- outgoing signals --- */

    void emit_bool (const char *name, bool value)
    {
        if (!m_conn) return;
        DBusMessage *msg = dbus_message_new_signal (
            KIMPANEL_IM_PATH, KIMPANEL_IM_INTERFACE, name);
        if (!msg) return;
        dbus_bool_t v = value ? TRUE : FALSE;
        dbus_message_append_args (msg, DBUS_TYPE_BOOLEAN, &v, DBUS_TYPE_INVALID);
        dbus_connection_send (m_conn, msg, 0);
        dbus_message_unref (msg);
    }

    void emit_int (const char *name, int value)
    {
        if (!m_conn) return;
        DBusMessage *msg = dbus_message_new_signal (
            KIMPANEL_IM_PATH, KIMPANEL_IM_INTERFACE, name);
        if (!msg) return;
        dbus_int32_t v = value;
        dbus_message_append_args (msg, DBUS_TYPE_INT32, &v, DBUS_TYPE_INVALID);
        dbus_connection_send (m_conn, msg, 0);
        dbus_message_unref (msg);
    }

    void emit_text_attr (const char *name, const String &text)
    {
        if (!m_conn) return;
        DBusMessage *msg = dbus_message_new_signal (
            KIMPANEL_IM_PATH, KIMPANEL_IM_INTERFACE, name);
        if (!msg) return;
        const char *t = text.c_str ();
        const char *a = "";
        dbus_message_append_args (msg, DBUS_TYPE_STRING, &t,
                                  DBUS_TYPE_STRING, &a, DBUS_TYPE_INVALID);
        dbus_connection_send (m_conn, msg, 0);
        dbus_message_unref (msg);
    }

    void emit_two_ints (const char *name, int a, int b)
    {
        if (!m_conn) return;
        DBusMessage *msg = dbus_message_new_signal (
            KIMPANEL_IM_PATH, KIMPANEL_IM_INTERFACE, name);
        if (!msg) return;
        dbus_int32_t ia = a, ib = b;
        dbus_message_append_args (msg, DBUS_TYPE_INT32, &ia,
                                  DBUS_TYPE_INT32, &ib, DBUS_TYPE_INVALID);
        dbus_connection_send (m_conn, msg, 0);
        dbus_message_unref (msg);
    }

    static void append_string_array (DBusMessageIter *iter,
                                     const std::vector<String> &items)
    {
        DBusMessageIter arr;
        dbus_message_iter_open_container (iter, DBUS_TYPE_ARRAY, "s", &arr);
        for (size_t i = 0; i < items.size (); ++i) {
            const char *s = items[i].c_str ();
            dbus_message_iter_append_basic (&arr, DBUS_TYPE_STRING, &s);
        }
        dbus_message_iter_close_container (iter, &arr);
    }

    void emit_lookup_table (const std::vector<String> &labels,
                            const std::vector<String> &texts,
                            const std::vector<String> &attrs,
                            bool has_prev, bool has_next)
    {
        if (!m_conn) return;
        DBusMessage *msg = dbus_message_new_signal (
            KIMPANEL_IM_PATH, KIMPANEL_IM_INTERFACE, "UpdateLookupTable");
        if (!msg) return;
        DBusMessageIter iter;
        dbus_message_iter_init_append (msg, &iter);
        append_string_array (&iter, labels);
        append_string_array (&iter, texts);
        append_string_array (&iter, attrs);
        dbus_bool_t bp = has_prev ? TRUE : FALSE;
        dbus_bool_t bn = has_next ? TRUE : FALSE;
        dbus_message_iter_append_basic (&iter, DBUS_TYPE_BOOLEAN, &bp);
        dbus_message_iter_append_basic (&iter, DBUS_TYPE_BOOLEAN, &bn);
        dbus_connection_send (m_conn, msg, 0);
        dbus_message_unref (msg);
    }

    void emit_string (const char *name, const String &value)
    {
        if (!m_conn) return;
        DBusMessage *msg = dbus_message_new_signal (
            KIMPANEL_IM_PATH, KIMPANEL_IM_INTERFACE, name);
        if (!msg) return;
        const char *s = value.c_str ();
        dbus_message_append_args (msg, DBUS_TYPE_STRING, &s, DBUS_TYPE_INVALID);
        dbus_connection_send (m_conn, msg, 0);
        dbus_message_unref (msg);
    }

    void emit_string_array (const char *name, const std::vector<String> &items)
    {
        if (!m_conn) return;
        DBusMessage *msg = dbus_message_new_signal (
            KIMPANEL_IM_PATH, KIMPANEL_IM_INTERFACE, name);
        if (!msg) return;
        DBusMessageIter iter;
        dbus_message_iter_init_append (msg, &iter);
        append_string_array (&iter, items);
        dbus_connection_send (m_conn, msg, 0);
        dbus_message_unref (msg);
    }

    // Send the engine property to the panel, registering it first if this
    // panel has not seen it yet.
    void send_engine_property ()
    {
        if (!m_engine_registered) {
            std::vector<String> props;
            props.push_back (m_engine_prop);
            emit_string_array ("RegisterProperties", props);
            m_engine_registered = true;
        }
        emit_string ("UpdateProperty", m_engine_prop);
        flush ();
    }

    void flush ()
    {
        if (m_conn)
            dbus_connection_flush (m_conn);
    }

    // Ask the panel what it implements, the way fcitx does: introspect and look
    // for the method name. Blocking, but only on the first table after a panel
    // appears -- the answer is cached until that panel goes away.
    bool panel_has_set_lookup_table ()
    {
        if (!m_conn || !m_panel_present)
            return false;
        if (m_has_set_lookup_table >= 0)
            return m_has_set_lookup_table == 1;

        m_has_set_lookup_table = 0;

        DBusMessage *msg = dbus_message_new_method_call (
            KIMPANEL_PANEL_NAME, KIMPANEL_PANEL_PATH,
            "org.freedesktop.DBus.Introspectable", "Introspect");
        if (!msg)
            return false;

        DBusError err;
        dbus_error_init (&err);

        // Bounded: a panel that does not answer must not hold up the keystroke
        // that asked. Failing to answer simply means the v1 path is used.
        DBusMessage *reply =
            dbus_connection_send_with_reply_and_block (m_conn, msg, 500, &err);
        dbus_message_unref (msg);

        if (reply) {
            const char *xml = 0;
            if (dbus_message_get_args (reply, &err, DBUS_TYPE_STRING, &xml,
                                       DBUS_TYPE_INVALID) &&
                xml && strstr (xml, "SetLookupTable"))
                m_has_set_lookup_table = 1;
            dbus_message_unref (reply);
        }

        dbus_error_free (&err);

        SCIM_DEBUG_FRONTEND(1) << "kimpanel -- panel "
                               << (m_has_set_lookup_table == 1 ? "supports"
                                                               : "lacks")
                               << " org.kde.impanel2.SetLookupTable.\n";
        return m_has_set_lookup_table == 1;
    }

    void call_set_lookup_table (const std::vector<String> &labels,
                                const std::vector<String> &texts,
                                const std::vector<String> &attrs,
                                bool has_prev, bool has_next,
                                int cursor, int layout)
    {
        if (!m_conn) return;
        DBusMessage *msg = dbus_message_new_method_call (
            KIMPANEL_PANEL_NAME, KIMPANEL_PANEL_PATH,
            KIMPANEL_PANEL_IFACE2, "SetLookupTable");
        if (!msg) return;

        // A display update, not a question: waiting for the panel to acknowledge
        // every keystroke would put its latency in the input path.
        dbus_message_set_no_reply (msg, TRUE);

        DBusMessageIter iter;
        dbus_message_iter_init_append (msg, &iter);
        append_string_array (&iter, labels);
        append_string_array (&iter, texts);
        append_string_array (&iter, attrs);
        dbus_bool_t  bp  = has_prev ? TRUE : FALSE;
        dbus_bool_t  bn  = has_next ? TRUE : FALSE;
        dbus_int32_t cur = cursor;
        dbus_int32_t lay = layout;
        dbus_message_iter_append_basic (&iter, DBUS_TYPE_BOOLEAN, &bp);
        dbus_message_iter_append_basic (&iter, DBUS_TYPE_BOOLEAN, &bn);
        dbus_message_iter_append_basic (&iter, DBUS_TYPE_INT32, &cur);
        dbus_message_iter_append_basic (&iter, DBUS_TYPE_INT32, &lay);
        dbus_connection_send (m_conn, msg, 0);
        dbus_message_unref (msg);
    }

    /* --- incoming signals --- */

    static DBusHandlerResult filter_trampoline (DBusConnection *,
                                                DBusMessage *msg, void *data)
    {
        return static_cast<KimpanelAgentImpl *> (data)->filter (msg);
    }

    DBusHandlerResult filter (DBusMessage *msg)
    {
        // The bus connection is gone (exit_on_disconnect is off), and with it
        // any panel: let the caller draw its own candidates again.
        if (dbus_message_is_signal (msg, DBUS_INTERFACE_LOCAL, "Disconnected")) {
            if (m_panel_present) {
                m_panel_present = false;
                if (m_presence_changed)
                    m_presence_changed (false);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_signal (msg, KIMPANEL_PANEL_IFACE, "SelectCandidate")) {
            int idx = get_int_arg (msg);
            if (m_select_candidate) m_select_candidate (idx);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_signal (msg, KIMPANEL_PANEL_IFACE, "LookupTablePageUp")) {
            if (m_page_up) m_page_up ();
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_signal (msg, KIMPANEL_PANEL_IFACE, "LookupTablePageDown")) {
            if (m_page_down) m_page_down ();
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_signal (msg, KIMPANEL_PANEL_IFACE, "MovePreeditCaret")) {
            int pos = get_int_arg (msg);
            if (m_move_caret) m_move_caret (pos);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_signal (msg, KIMPANEL_PANEL_IFACE, "TriggerProperty")) {
            // The panel echoes back the whole property key it was given.
            const char *key = 0;
            DBusError err;
            dbus_error_init (&err);
            if (dbus_message_get_args (msg, &err, DBUS_TYPE_STRING, &key,
                                       DBUS_TYPE_INVALID) &&
                key && String (key) == String (KIMPANEL_ENGINE_PROP_KEY)) {
                if (m_trigger_engine) m_trigger_engine ();
            }
            dbus_error_free (&err);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_signal (msg, "org.freedesktop.DBus",
                                    "NameOwnerChanged")) {
            const char *name = 0, *old_owner = 0, *new_owner = 0;
            if (dbus_message_get_args (msg, 0,
                                       DBUS_TYPE_STRING, &name,
                                       DBUS_TYPE_STRING, &old_owner,
                                       DBUS_TYPE_STRING, &new_owner,
                                       DBUS_TYPE_INVALID) &&
                name && !strcmp (name, KIMPANEL_PANEL_NAME)) {
                bool present = new_owner && *new_owner;
                // Any change of owner is a different panel, even when the name
                // is handed straight from one to the next: the new one has not
                // seen our property, and what it implements is an open
                // question again too.
                m_engine_registered = false;
                m_has_set_lookup_table = -1;
                // Tell it now rather than at the next engine switch or focus
                // change, which may be a long way off; nothing else would,
                // since a direct handover does not change presence.
                if (present)
                    resend_state ();
                if (present != m_panel_present) {
                    m_panel_present = present;
                    if (m_presence_changed)
                        m_presence_changed (present);
                }
            }
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        }
        if (dbus_message_is_signal (msg, KIMPANEL_PANEL_IFACE, "Exit")) {
            if (m_exit) m_exit ();
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        // The panel says it is ready. It can own its name before it listens
        // to us, so what was sent on NameOwnerChanged may have gone nowhere;
        // this is the moment the protocol offers for telling it again.
        if (dbus_message_is_signal (msg, KIMPANEL_PANEL_IFACE, "PanelCreated")) {
            m_engine_registered = false;
            m_has_set_lookup_table = -1;
            // A panel announcing itself is there, whatever was concluded
            // before; the caller may switch its candidates over to it.
            if (!m_panel_present) {
                m_panel_present = true;
                if (m_presence_changed)
                    m_presence_changed (true);
            }
            resend_state ();
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    static int get_int_arg (DBusMessage *msg)
    {
        DBusMessageIter iter;
        if (!dbus_message_iter_init (msg, &iter))
            return 0;
        if (dbus_message_iter_get_arg_type (&iter) != DBUS_TYPE_INT32)
            return 0;
        dbus_int32_t v = 0;
        dbus_message_iter_get_basic (&iter, &v);
        return v;
    }

    void process_events ()
    {
        if (!m_conn) return;
        dbus_connection_read_write (m_conn, 0);
        while (dbus_connection_dispatch (m_conn) == DBUS_DISPATCH_DATA_REMAINS)
            ;
    }
};

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

KimpanelAgent::KimpanelAgent ()
    : m_impl (new KimpanelAgentImpl ())
{
}

KimpanelAgent::~KimpanelAgent ()
{
    delete m_impl;
}


bool
KimpanelAgent::connect ()
{
    return m_impl->connect ();
}

void
KimpanelAgent::close ()
{
    m_impl->close ();
}

bool
KimpanelAgent::is_connected () const
{
    return m_impl->m_conn != 0 && dbus_connection_get_is_connected (m_impl->m_conn);
}

bool
KimpanelAgent::panel_present () const
{
    return is_connected () && m_impl->m_panel_present;
}

void
KimpanelAgent::signal_connect_panel_presence_changed (PresenceSlot slot)
{
    m_impl->m_presence_changed = slot;
}

void
KimpanelAgent::load_config (const ConfigPointer &config)
{
    // Unset is a meaningful answer, not a missing one: it leaves the panel its
    // own orientation. Recomputed from scratch so a key cleared in scim-setup
    // hands the choice back rather than leaving the last one applied.
    m_impl->m_layout = KIMPANEL_LAYOUT_NOT_SET;

    if (config.null ())
        return;

    // Layered the way scim_candidates_theme_from_config () reads it, so a
    // kimpanel-only override is possible without repeating every other key.
    String orientation =
        config->read (String ("/Candidates/Kimpanel/Orientation"), String (""));

    if (!orientation.length ())
        orientation =
            config->read (String ("/Candidates/Default/Orientation"), String (""));

    if (orientation == "vertical")
        m_impl->m_layout = KIMPANEL_LAYOUT_VERTICAL;
    else if (orientation == "horizontal")
        m_impl->m_layout = KIMPANEL_LAYOUT_HORIZONTAL;
}

int
KimpanelAgent::connection_number () const
{
    if (!m_impl->m_conn)
        return -1;
    int fd = -1;
    if (!dbus_connection_get_unix_fd (m_impl->m_conn, &fd))
        return -1;
    return fd;
}

void
KimpanelAgent::process_events ()
{
    m_impl->process_events ();
}

bool
KimpanelAgent::has_pending () const
{
    return m_impl->m_conn &&
           dbus_connection_get_dispatch_status (m_impl->m_conn) == DBUS_DISPATCH_DATA_REMAINS;
}

void
KimpanelAgent::enable (bool enabled)
{
    m_impl->m_enabled = enabled ? 1 : 0;
    m_impl->emit_bool ("Enable", enabled);
    m_impl->flush ();
}

void
KimpanelAgent::update_preedit_string (const WideString &str,
                                      const AttributeList &attrs)
{
    (void) attrs;   // the protocol carries plain text; the panel styles it

    m_impl->emit_text_attr ("UpdatePreeditText", utf8_wcstombs (str));
    m_impl->flush ();
}

void
KimpanelAgent::update_preedit_caret (int caret)
{
    m_impl->emit_int ("UpdatePreeditCaret", caret);
    m_impl->flush ();
}

void
KimpanelAgent::show_preedit_string (bool visible)
{
    m_impl->emit_bool ("ShowPreedit", visible);
    m_impl->flush ();
}

void
KimpanelAgent::update_aux_string (const WideString &str,
                                  const AttributeList &attrs)
{
    (void) attrs;

    m_impl->emit_text_attr ("UpdateAux", utf8_wcstombs (str));
    m_impl->flush ();
}

void
KimpanelAgent::show_aux_string (bool visible)
{
    m_impl->emit_bool ("ShowAux", visible);
    m_impl->flush ();
}

void
KimpanelAgent::update_lookup_table (const LookupTable &table)
{
    std::vector<String> labels, texts, attrs;
    int page = table.get_current_page_size ();
    for (int i = 0; i < page; ++i) {
        labels.push_back (utf8_wcstombs (table.get_candidate_label (i)));
        texts.push_back (utf8_wcstombs (table.get_candidate_in_current_page (i)));
        attrs.push_back (String ());
    }

    int start = table.get_current_page_start ();
    bool has_prev = start > 0;
    bool has_next = start + page < static_cast<int> (table.number_of_candidates ());

    // -1 is the protocol's "nothing highlighted". A hidden cursor still reports
    // a position -- 0 for a table whose cursor was never moved -- so asking for
    // the index alone would highlight the first candidate; and an index outside
    // the page would point at a candidate that is not on screen.
    int cursor = table.is_cursor_visible ()
               ? table.get_cursor_pos_in_current_page () : -1;
    if (cursor < 0 || cursor >= page)
        cursor = -1;

    if (m_impl->panel_has_set_lookup_table ()) {
        m_impl->call_set_lookup_table (labels, texts, attrs, has_prev, has_next,
                                       cursor, m_impl->m_layout);
    } else {
        m_impl->emit_lookup_table (labels, texts, attrs, has_prev, has_next);
        // Sent even when there is no cursor. The v1 table signal carries none,
        // so the panel keeps highlighting whatever it was last told until this
        // says otherwise.
        m_impl->emit_int ("UpdateLookupTableCursor", cursor);
    }

    m_impl->flush ();
}

void
KimpanelAgent::show_lookup_table (bool visible)
{
    m_impl->emit_bool ("ShowLookupTable", visible);
    m_impl->flush ();
}

void
KimpanelAgent::update_spot_location (int x, int y)
{
    m_impl->emit_two_ints ("UpdateSpotLocation", x, y);
    m_impl->flush ();
}

void
KimpanelAgent::update_engine_property (const String &symbol, const String &name)
{
    // "key:label:icon:tooltip:hint". The icon field is left empty on purpose:
    // given an icon the panel draws that instead of the label, and an icon
    // cannot adapt to the panel's light or dark colors the way text does.
    String prop = String (KIMPANEL_ENGINE_PROP_KEY) + ":" +
                  symbol + "::" + name + ":";

    // Kept even with no panel listening, so one that appears later is shown
    // the engine that is active then rather than whichever was last sent.
    m_impl->m_engine_prop = prop;
    if (m_impl->m_panel_present)
        m_impl->send_engine_property ();
}

void
KimpanelAgent::remove_engine_property ()
{
    // Forgotten even when no panel has it, or the next panel to appear would
    // be shown an indicator that was taken down.
    m_impl->m_engine_prop.clear ();

    if (!m_impl->m_engine_registered)
        return;

    m_impl->emit_string ("RemoveProperty", String (KIMPANEL_ENGINE_PROP_KEY));
    m_impl->m_engine_registered = false;
    m_impl->flush ();
}

void
KimpanelAgent::signal_connect_select_candidate (IntSlot slot)
{
    m_impl->m_select_candidate = slot;
}

void
KimpanelAgent::signal_connect_page_up (VoidSlot slot)
{
    m_impl->m_page_up = slot;
}

void
KimpanelAgent::signal_connect_page_down (VoidSlot slot)
{
    m_impl->m_page_down = slot;
}

void
KimpanelAgent::signal_connect_move_preedit_caret (IntSlot slot)
{
    m_impl->m_move_caret = slot;
}

void
KimpanelAgent::signal_connect_trigger_engine (VoidSlot slot)
{
    m_impl->m_trigger_engine = slot;
}

void
KimpanelAgent::signal_connect_exit (VoidSlot slot)
{
    m_impl->m_exit = slot;
}

} // namespace scim

/*
vi:ts=4:nowrap:ai:expandtab
*/
