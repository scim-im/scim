/** @file scimgtkimcommon.cpp
 *  @brief the toolkit-independent half of the GTK immodule.
 *
 *  See scimgtkimcommon.h for what lives here and why. Compiled once per GTK
 *  version, against that version's headers: the code is the same, the toolkit
 *  it is compiled against is not.
 */

/*
 * Smart Common Input Method
 *
 * Copyright (c) 2002-2005 James Su <suzhe@tsinghua.org.cn>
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

#define Uses_SCIM_DEBUG
#define Uses_SCIM_BACKEND
#define Uses_SCIM_IMENGINE
#define Uses_SCIM_IMENGINE_MODULE
#define Uses_SCIM_CONFIG
#define Uses_SCIM_CONFIG_MODULE
#define Uses_SCIM_CONFIG_PATH
#define Uses_SCIM_TRANSACTION
#define Uses_SCIM_HOTKEY
#define Uses_SCIM_PANEL_CLIENT
#define Uses_C_STRING
#define Uses_C_STDIO
#define Uses_C_STDLIB
#define Uses_STL_IOSTREAM

#include <sys/types.h>
#include <unistd.h>
#include <gtk/gtk.h>

#include "scim_private.h"
#include "scim.h"

#include "scimgtkimcommon.h"

using namespace scim;

/* --- the state itself ----------------------------------------------------- */

ConfigModule            *_config_module              = 0;
ConfigPointer            _config;
BackEndPointer           _backend;

GtkIMContextSCIM        *_focused_ic                 = 0;
GObjectClass            *_parent_klass               = 0;
GType                    _gtk_type_im_context_scim   = 0;

GtkIMContextSCIMImpl    *_free_ic_impl_list          = 0;
GtkIMContextSCIMImpl    *_used_ic_impl_list          = 0;

bool                     _scim_initialized           = false;
// Set when the panel's Exit shut us down; keeps a context created later from
// starting SCIM again.
bool                     _scim_exited                = false;
int                      _instance_count             = 0;
int                      _context_count              = 0;

IMEngineInstancePointer  _default_instance;
IMEngineFactoryPointer   _fallback_factory;
IMEngineInstancePointer  _fallback_instance;

FrontEndHotkeyMatcher    _frontend_hotkey_matcher;
IMEngineHotkeyMatcher    _imengine_hotkey_matcher;

String                   _language;
bool                     _on_the_spot                = true;
bool                     _shared_input_method        = false;
int                      _valid_key_mask             = 0;
KeyboardLayout           _keyboard_layout            = SCIM_KEYBOARD_Default;

PanelClient              _panel_client;
GIOChannel              *_panel_iochannel            = 0;
guint                    _panel_iochannel_read_source= 0;
guint                    _panel_iochannel_err_source = 0;
guint                    _panel_iochannel_hup_source = 0;

#ifdef SCIM_HAS_CANDIDATES_SINK
CandidatesSink          *_sink                       = 0;
#endif

#ifdef SCIM_HAS_KIMPANEL
KimpanelAgent            _kimpanel;
GIOChannel              *_kimpanel_iochannel         = 0;
guint                    _kimpanel_iochannel_source  = 0;
static GSource          *_kimpanel_pending_source    = 0;
#endif

/* --- the work ------------------------------------------------------------- */

GtkIMContextSCIMImpl *
new_ic_impl (GtkIMContextSCIM *parent)
{
    GtkIMContextSCIMImpl *impl;

    if (_free_ic_impl_list != NULL) {
        impl = _free_ic_impl_list;
        _free_ic_impl_list = _free_ic_impl_list->next;
    } else {
        impl = new GtkIMContextSCIMImpl;
    }

    impl->next = _used_ic_impl_list;
    _used_ic_impl_list = impl;

    impl->parent = parent;

    return impl;
}

void
delete_all_ic_impl ()
{
    GtkIMContextSCIMImpl *it;

    it = _used_ic_impl_list;
    while (it != 0) {
        _used_ic_impl_list = it->next;
        delete it;
        it = _used_ic_impl_list;
    }

    it = _free_ic_impl_list;
    while (it != 0) {
        _free_ic_impl_list = it->next;
        delete it;
        it = _free_ic_impl_list;
    }
}

GtkIMContextSCIM *
find_ic (int id)
{
    GtkIMContextSCIMImpl *rec = _used_ic_impl_list;
 
    while (rec != 0) {
        if (rec->parent && rec->parent->id == id)
            return rec->parent;
        rec = rec->next;
    }

    return 0;
}

GtkIMContext *
gtk_im_context_scim_new (void)
{
    SCIM_DEBUG_FRONTEND(1) << "gtk_im_context_scim_new...\n";

    GtkIMContextSCIM *result;
 
    result = GTK_IM_CONTEXT_SCIM (g_object_new (GTK_TYPE_IM_CONTEXT_SCIM, NULL));

    return GTK_IM_CONTEXT (result);
}

void
gtk_im_context_scim_shutdown (void)
{
    SCIM_DEBUG_FRONTEND(1) << "gtk_im_context_scim_shutdown...\n";

    if (_scim_initialized) {
        SCIM_DEBUG_FRONTEND(1) << "gtk_im_context_scim_shutdown: call finalize ()...\n";
        finalize ();
        _scim_initialized = false;
    }
}

void
gtk_im_context_scim_finalize (GObject *obj)
{
    GtkIMContextSCIM *context_scim = GTK_IM_CONTEXT_SCIM (obj);

    SCIM_DEBUG_FRONTEND(1) << "gtk_im_context_scim_finalize id=" << context_scim->id << "\n";

    g_signal_handlers_disconnect_by_func(context_scim->slave,
                                         (void *)gtk_im_slave_commit_cb,
                                         (void *)context_scim);
    g_signal_handlers_disconnect_by_func(context_scim->slave,
                                         (void *)gtk_im_slave_preedit_changed_cb,
                                         (void *)context_scim);
    g_signal_handlers_disconnect_by_func(context_scim->slave,
                                         (void *)gtk_im_slave_preedit_start_cb,
                                         (void *)context_scim);
    g_signal_handlers_disconnect_by_func(context_scim->slave,
                                         (void *)gtk_im_slave_preedit_end_cb,
                                         (void *)context_scim);
    g_object_unref(context_scim->slave);

    gtk_im_context_scim_finalize_partial (context_scim);

    _parent_klass->finalize (obj);
}

void
gtk_im_context_scim_reset (GtkIMContext *context)
{
    SCIM_DEBUG_FRONTEND(1) << "gtk_im_context_scim_reset...\n";

    GtkIMContextSCIM *context_scim = GTK_IM_CONTEXT_SCIM (context);

    if (context_scim && context_scim->impl && context_scim == _focused_ic) {
        _panel_client.prepare (context_scim->id);
        context_scim->impl->si->reset ();
        _panel_client.send ();
    }
}

void
gtk_im_context_scim_set_use_preedit (GtkIMContext *context,
                                     gboolean      use_preedit)
{
    SCIM_DEBUG_FRONTEND(1) << "gtk_im_context_scim_set_use_preedit = " << (use_preedit ? "true" : "false") << "...\n";

    GtkIMContextSCIM *context_scim = GTK_IM_CONTEXT_SCIM (context);

    if (context_scim && context_scim->impl) {
        bool old = context_scim->impl->use_preedit;
        context_scim->impl->use_preedit = use_preedit;

        // A widget that stops drawing the preedit drops it now, focused or
        // not: it reads an empty one, and a later hide would not tell it.
        if (old != use_preedit && context_scim->impl->preedit_started &&
            !preedit_in_client (context_scim)) {
            g_signal_emit_by_name (context_scim, "preedit-changed");
            g_signal_emit_by_name (context_scim, "preedit-end");
            context_scim->impl->preedit_started = false;
        }

        if (context_scim == _focused_ic) {
            _panel_client.prepare (context_scim->id);

            if (old != use_preedit) {
                set_ic_capabilities (context_scim);

#ifdef SCIM_HAS_CANDIDATES_SINK
                // The in-process window stops drawing it, or takes it over:
                // it was not sent this context's preedit while inline.
                if (_sink) {
                    if (preedit_in_client (context_scim)) {
                        _sink->show_preedit_string (false);
                    } else {
                        _sink->update_preedit_string (context_scim->impl->preedit_string,
                                                      context_scim->impl->preedit_attrlist);
                        _sink->update_preedit_caret (context_scim->impl->preedit_caret);
                    }
                }
#endif
            }

            if (context_scim->impl->preedit_string.length ())
                slot_show_preedit_string (context_scim->impl->si);

            _panel_client.send ();
        }
    }
}

void
gtk_im_slave_commit_cb (GtkIMContext     */* context */,
                        const char       *str,
                        GtkIMContextSCIM *context_scim)
{
    g_return_if_fail(str);
    g_signal_emit_by_name(context_scim, "commit", str);
}

void
gtk_im_slave_preedit_changed_cb (GtkIMContext     */* context */,
                        GtkIMContextSCIM *context_scim)
{
    context_scim->slave_preedit = true;
    g_signal_emit_by_name(context_scim, "preedit-changed");
}

void
gtk_im_slave_preedit_start_cb (GtkIMContext     */* context */,
                        GtkIMContextSCIM *context_scim)
{
    context_scim->slave_preedit = true;
    g_signal_emit_by_name(context_scim, "preedit-start");
}

void
gtk_im_slave_preedit_end_cb (GtkIMContext     */* context */,
                        GtkIMContextSCIM *context_scim)
{
    context_scim->slave_preedit = false;
    g_signal_emit_by_name(context_scim, "preedit-end");
}

void
panel_slot_reload_config (int /* context */)
{
    SCIM_DEBUG_FRONTEND(1) << "panel_slot_reload_config...\n";
    _config->reload ();
}

void
panel_slot_exit (int /* context */)
{
    SCIM_DEBUG_FRONTEND(1) << "panel_slot_exit...\n";

    // Nothing is left to hide what is on screen once the engines are gone, and
    // an engine that keeps its composition across focus-out does not hide it
    // when finalize () focuses it out. Done here rather than in finalize (),
    // which also runs at unload, when emitting on a context is not safe.
    GtkIMContextSCIM *ic = _focused_ic;
    if (ic && ic->impl) {
        bool had_preedit = ic->impl->preedit_string.length () > 0;
        ic->impl->preedit_string = WideString ();
        ic->impl->preedit_caret = 0;
        ic->impl->preedit_attrlist.clear ();
        if (preedit_in_client (ic)) {
            if (had_preedit) g_signal_emit_by_name (ic, "preedit-changed");
            if (ic->impl->preedit_started) {
                g_signal_emit_by_name (ic, "preedit-end");
                ic->impl->preedit_started = false;
            }
        }
        sink_take_down ();
    }

    _scim_exited = true;
    finalize ();
}

void
panel_slot_lookup_table_page_up (int context)
{
    GtkIMContextSCIM *ic = find_ic (context);
    SCIM_DEBUG_FRONTEND(1) << "panel_slot_lookup_table_page_up context=" << context << " ic=" << ic << "\n";
    if (ic && ic->impl) {
        _panel_client.prepare (ic->id);
        ic->impl->si->lookup_table_page_up ();
        _panel_client.send ();
    }
}

void
panel_slot_lookup_table_page_down (int context)
{
    GtkIMContextSCIM *ic = find_ic (context);
    SCIM_DEBUG_FRONTEND(1) << "panel_slot_lookup_table_page_down context=" << context << " ic=" << ic << "\n";
    if (ic && ic->impl) {
        _panel_client.prepare (ic->id);
        ic->impl->si->lookup_table_page_down ();
        _panel_client.send ();
    }
}

void
panel_slot_trigger_property (int context, const String &property)
{
    GtkIMContextSCIM *ic = find_ic (context);
    SCIM_DEBUG_FRONTEND(1) << "panel_slot_trigger_property context=" << context << " property=" << property << " ic=" << ic << "\n";
    if (ic && ic->impl) {
        _panel_client.prepare (ic->id);
        ic->impl->si->trigger_property (property);
        _panel_client.send ();
    }
}

void
panel_slot_process_helper_event (int context, const String &target_uuid, const String &helper_uuid, const Transaction &trans)
{
    GtkIMContextSCIM *ic = find_ic (context);
    SCIM_DEBUG_FRONTEND(1) << "panel_slot_process_helper_event context=" << context << " target=" << target_uuid
                           << " helper=" << helper_uuid << " ic=" << ic << " ic->impl=" << (ic ? ic->impl : 0) << " ic-uuid="
                           << ((ic && ic->impl) ? ic->impl->si->get_factory_uuid () : "" ) << "\n";
    if (ic && ic->impl && ic->impl->si->get_factory_uuid () == target_uuid) {
        _panel_client.prepare (ic->id);
        SCIM_DEBUG_FRONTEND(2) << "call process_helper_event\n";
        ic->impl->si->process_helper_event (helper_uuid, trans);
        _panel_client.send ();
    }
}

void
panel_slot_move_preedit_caret (int context, int caret_pos)
{
    GtkIMContextSCIM *ic = find_ic (context);
    SCIM_DEBUG_FRONTEND(1) << "panel_slot_move_preedit_caret context=" << context << " caret=" << caret_pos << " ic=" << ic << "\n";
    if (ic && ic->impl) {
        _panel_client.prepare (ic->id);
        ic->impl->si->move_preedit_caret (caret_pos);
        _panel_client.send ();
    }
}

void
panel_slot_select_candidate (int context, int cand_index)
{
    GtkIMContextSCIM *ic = find_ic (context);
    SCIM_DEBUG_FRONTEND(1) << "panel_slot_select_candidate context=" << context << " candidate=" << cand_index << " ic=" << ic << "\n";
    if (ic && ic->impl) {
        _panel_client.prepare (ic->id);
        ic->impl->si->select_candidate (cand_index);
        _panel_client.send ();
    }
}

void
panel_slot_commit_string (int context, const WideString &wstr)
{
    GtkIMContextSCIM *ic = find_ic (context);
    SCIM_DEBUG_FRONTEND(1) << "panel_slot_commit_string context=" << context << " str=" << utf8_wcstombs (wstr) << " ic=" << ic << "\n";
    if (ic && ic->impl)
        g_signal_emit_by_name (ic, "commit", utf8_wcstombs (wstr).c_str ());
}

void
panel_slot_request_help (int context)
{
    GtkIMContextSCIM *ic = find_ic (context);
    SCIM_DEBUG_FRONTEND(1) << "panel_slot_request_help context=" << context << " ic=" << ic << "\n";
    if (ic && ic->impl) {
        _panel_client.prepare (ic->id);
        panel_req_show_help (ic);
        _panel_client.send ();
    }
}

void
panel_slot_request_factory_menu (int context)
{
    GtkIMContextSCIM *ic = find_ic (context);
    SCIM_DEBUG_FRONTEND(1) << "panel_slot_request_factory_menu context=" << context << " ic=" << ic << "\n";
    if (ic && ic->impl) {
        _panel_client.prepare (ic->id);
        panel_req_show_factory_menu (ic);
        _panel_client.send ();
    }
}

void
panel_slot_change_factory (int context, const String &uuid)
{
    GtkIMContextSCIM *ic = find_ic (context);
    SCIM_DEBUG_FRONTEND(1) << "panel_slot_change_factory context=" << context << " factory=" << uuid << " ic=" << ic << "\n";
    if (ic && ic->impl) {
        _panel_client.prepare (ic->id);
        open_specific_factory (ic, uuid);
        _panel_client.send ();
    }
}

void
panel_req_show_help (GtkIMContextSCIM *ic)
{
    String help;

    help =  String (_("Smart Common Input Method platform ")) +
            String (SCIM_VERSION) +
            String (_("\n(C) 2002-2005 James Su <suzhe@tsinghua.org.cn>\n\n"));

    if (ic && ic->impl) {
        IMEngineFactoryPointer sf = _backend->get_factory (ic->impl->si->get_factory_uuid ());
        help += utf8_wcstombs (sf->get_name ());
        help += String (_(":\n\n"));

        help += utf8_wcstombs (sf->get_authors ());
        help += String (_("\n\n"));

        help += utf8_wcstombs (sf->get_help ());
        help += String (_("\n\n"));

        help += utf8_wcstombs (sf->get_credits ());
    }

    _panel_client.show_help (ic->id, help);
}

void
panel_req_show_factory_menu (GtkIMContextSCIM *ic)
{
    std::vector<IMEngineFactoryPointer> factories;
    std::vector <PanelFactoryInfo> menu;

    _backend->get_factories_for_encoding (factories, "UTF-8");

    for (size_t i = 0; i < factories.size (); ++ i) {
        menu.push_back (PanelFactoryInfo (
                                    factories [i]->get_uuid (),
                                    utf8_wcstombs (factories [i]->get_name ()),
                                    factories [i]->get_language (),
                                    factories [i]->get_icon_file (),
                                    factories [i]->get_symbol ()));
    }

    if (menu.size ())
        _panel_client.show_factory_menu (ic->id, menu);
}

void
panel_req_update_factory_info (GtkIMContextSCIM *ic)
{
    if (ic && ic->impl && ic == _focused_ic) {
        PanelFactoryInfo info;
        if (ic->impl->is_on) {
            IMEngineFactoryPointer sf = _backend->get_factory (ic->impl->si->get_factory_uuid ());
            info = PanelFactoryInfo (sf->get_uuid (), utf8_wcstombs (sf->get_name ()), sf->get_language (), sf->get_icon_file (), sf->get_symbol ());
        } else {
            info = PanelFactoryInfo (String (""), String (_("English/Keyboard")), String ("C"), String (SCIM_KEYBOARD_ICON_FILE), String (_("En")));
        }
        _panel_client.update_factory_info (ic->id, info);
    }
}

void
panel_req_focus_in (GtkIMContextSCIM *ic)
{
    _panel_client.focus_in (ic->id, ic->impl->si->get_factory_uuid ());
}

bool
filter_hotkeys (GtkIMContextSCIM *ic, const KeyEvent &key)
{
    bool ret = false;

    _frontend_hotkey_matcher.push_key_event (key);
    _imengine_hotkey_matcher.push_key_event (key);

    FrontEndHotkeyAction hotkey_action = _frontend_hotkey_matcher.get_match_result ();

    if (hotkey_action == SCIM_FRONTEND_HOTKEY_TRIGGER) {
        if (!ic->impl->is_on)
            turn_on_ic (ic);
        else
            turn_off_ic (ic);
        ret = true;
    } else if (hotkey_action == SCIM_FRONTEND_HOTKEY_ON) {
        if (!ic->impl->is_on)
            turn_on_ic (ic);
        ret = true;
    } else if (hotkey_action == SCIM_FRONTEND_HOTKEY_OFF) {
        if (ic->impl->is_on)
            turn_off_ic (ic);
        ret = true;
    } else if (hotkey_action == SCIM_FRONTEND_HOTKEY_NEXT_FACTORY) {
        open_next_factory (ic);
        ret = true;
    } else if (hotkey_action == SCIM_FRONTEND_HOTKEY_PREVIOUS_FACTORY) {
        open_previous_factory (ic);
        ret = true;
    } else if (hotkey_action == SCIM_FRONTEND_HOTKEY_SHOW_FACTORY_MENU) {
        panel_req_show_factory_menu (ic);
        ret = true;
    } else if (_imengine_hotkey_matcher.is_matched ()) {
        String sfid = _imengine_hotkey_matcher.get_match_result ();
        open_specific_factory (ic, sfid);
        ret = true;
    } 
    return ret;
}

static guint _panel_retry_source  = 0;
static int   _panel_retries       = 0;

static void
panel_stop_retry ()
{
    if (_panel_retry_source) {
        g_source_remove (_panel_retry_source);
        _panel_retry_source = 0;
    }
}

// A panel that just connected knows nothing about this process, so tell it
// about the focused context; the others register again as they take focus.
static void
panel_announce ()
{
    GtkIMContextSCIM *ic = _focused_ic;
    if (!ic || !ic->impl || ic->impl->si.null ())
        return;

    _panel_client.prepare (ic->id);
    _panel_client.register_input_context (ic->id, ic->impl->si->get_factory_uuid ());
    panel_req_focus_in (ic);
    panel_req_update_screen (ic);
    panel_req_update_factory_info (ic);
    if (ic->impl->spot_absolute)
        _panel_client.update_spot_location (ic->id, ic->impl->cursor_x, ic->impl->cursor_y);
    if (ic->impl->is_on) {
        _panel_client.turn_on (ic->id);
        // Engines send their properties on focus-in, and only then.
        ic->impl->si->focus_in ();
    } else {
        _panel_client.turn_off (ic->id);
    }
    _panel_client.send ();
}

// Connect to the panel if one is listening; never wait for one to start.
// PanelClient::open_connection () would launch it and then poll for over a
// minute if it cannot start, with the application frozen meanwhile.
static bool
panel_open ()
{
    int fd = _panel_client.try_open_connection ();
    if (fd < 0)
        return false;

    _panel_iochannel = g_io_channel_unix_new (fd);

    _panel_iochannel_read_source = g_io_add_watch (_panel_iochannel, G_IO_IN,  panel_iochannel_handler, 0);
    _panel_iochannel_err_source  = g_io_add_watch (_panel_iochannel, G_IO_ERR, panel_iochannel_handler, 0);
    _panel_iochannel_hup_source  = g_io_add_watch (_panel_iochannel, G_IO_HUP, panel_iochannel_handler, 0);

    SCIM_DEBUG_FRONTEND(2) << " Panel FD= " << fd << "\n";

    panel_announce ();
    return true;
}

static gboolean
panel_retry_cb (gpointer /* user_data */)
{
    if (panel_open ()) {
        _panel_retry_source = 0;
        return FALSE;
    }
    if (++_panel_retries >= 40) {
        _panel_retry_source = 0;
        fprintf (stderr, "GTK IM Module SCIM: Cannot connect to Panel!\n");
        return FALSE;
    }
    return TRUE;
}

// Connect, or launch a panel and keep looking for it from the main loop:
// every 250 ms, for up to 10 s.
void
panel_initialize ()
{
    SCIM_DEBUG_FRONTEND(1) << "panel_initialize..\n";

    panel_stop_retry ();
    if (panel_open ())
        return;

    if (!_config.null ())
        _panel_client.launch_panel (_config->get_name ());

    _panel_retries = 0;
    _panel_retry_source = g_timeout_add (250, panel_retry_cb, 0);
}

void
panel_finalize ()
{
    panel_stop_retry ();
    _panel_client.close_connection ();

    if (_panel_iochannel) {
        g_io_channel_unref (_panel_iochannel);
        g_source_remove (_panel_iochannel_read_source);
        g_source_remove (_panel_iochannel_err_source);
        g_source_remove (_panel_iochannel_hup_source);
        _panel_iochannel = 0;
        _panel_iochannel_read_source = 0;
        _panel_iochannel_err_source = 0;
        _panel_iochannel_hup_source = 0;
    }
}

gboolean
panel_iochannel_handler (GIOChannel */* source */, GIOCondition condition, gpointer /* user_data */)
{
    if (condition == G_IO_IN) {
        if (!_panel_client.filter_event ()) {
            panel_finalize ();
            panel_initialize ();
            return FALSE;
        }
    } else if (condition == G_IO_ERR || condition == G_IO_HUP) {
        panel_finalize ();
        panel_initialize ();
        return FALSE;
    }
    return TRUE;
}

void
sink_select_candidate (int index)
{
    if (!_focused_ic || !_focused_ic->impl || _focused_ic->impl->si.null ())
        return;
    _panel_client.prepare (_focused_ic->id);
    _focused_ic->impl->si->select_candidate (index);
    _panel_client.send ();
}

void
sink_page_up ()
{
    if (!_focused_ic || !_focused_ic->impl || _focused_ic->impl->si.null ())
        return;
    _panel_client.prepare (_focused_ic->id);
    _focused_ic->impl->si->lookup_table_page_up ();
    _panel_client.send ();
}

void
sink_page_down ()
{
    if (!_focused_ic || !_focused_ic->impl || _focused_ic->impl->si.null ())
        return;
    _panel_client.prepare (_focused_ic->id);
    _focused_ic->impl->si->lookup_table_page_down ();
    _panel_client.send ();
}

void
sink_move_preedit_caret (int pos)
{
    if (!_focused_ic || !_focused_ic->impl || _focused_ic->impl->si.null ())
        return;
    _panel_client.prepare (_focused_ic->id);
    _focused_ic->impl->si->move_preedit_caret (pos);
    _panel_client.send ();
}

void
turn_on_ic (GtkIMContextSCIM *ic)
{
    if (ic && ic->impl && !ic->impl->is_on) {
        ic->impl->is_on = true;

        if (ic == _focused_ic) {
            panel_req_focus_in (ic);
            panel_req_update_screen (ic);
            panel_req_update_factory_info (ic);
            _panel_client.turn_on (ic->id);
            // This context just became active. The candidate UI is shared by
            // every context in this process -- and with the whole desktop when
            // Plasma is drawing -- so mark it active and clear anything the
            // previously focused context left on screen.
#ifdef SCIM_HAS_CANDIDATES_SINK
            if (_sink) {
                _sink->enable (true);
                _sink->show_preedit_string (false);
                _sink->show_aux_string (false);
                _sink->show_lookup_table (false);
            }
#endif
            ic->impl->si->focus_in ();
        }

        //Record the IC on/off status
        if (_shared_input_method)
            _config->write (String (SCIM_STATE_FRONTEND_IM_OPENED_BY_DEFAULT), true);

        if (preedit_in_client (ic) && ic->impl->preedit_string.length ()) {
            g_signal_emit_by_name(ic, "preedit-start");
            g_signal_emit_by_name(ic, "preedit-changed");
            ic->impl->preedit_started = true;
        }
    }
}

void
sink_take_down ()
{
#ifdef SCIM_HAS_CANDIDATES_SINK
    // The panel used to hide its lookup window on turn-off and focus-out; the
    // in-process UI has to be told, or the list stays on screen -- and after
    // focus-out nothing else would, since the engine's later hides are
    // filtered out once this context is no longer the focused one.
    if (!_sink)
        return;
    _sink->show_preedit_string (false);
    _sink->show_aux_string (false);
    _sink->show_lookup_table (false);
    _sink->enable (false);
#endif
}

void
turn_off_ic (GtkIMContextSCIM *ic)
{
    if (ic && ic->impl && ic->impl->is_on) {
        ic->impl->is_on = false;

        if (ic == _focused_ic) {
            ic->impl->si->focus_out ();
            sink_take_down ();

            panel_req_update_factory_info (ic);
            _panel_client.turn_off (ic->id);
        }

        //Record the IC on/off status
        if (_shared_input_method)
            _config->write (String (SCIM_STATE_FRONTEND_IM_OPENED_BY_DEFAULT), false);

        if (preedit_in_client (ic) && ic->impl->preedit_string.length ()) {
            g_signal_emit_by_name(ic, "preedit-changed");
            g_signal_emit_by_name(ic, "preedit-end");
            ic->impl->preedit_started = false;
        }
    }
}

bool
preedit_in_client (const GtkIMContextSCIM *ic)
{
    return _on_the_spot && ic && ic->impl && ic->impl->use_preedit;
}

void
set_ic_capabilities (GtkIMContextSCIM *ic)
{
    if (ic && ic->impl) {
        unsigned int cap = SCIM_CLIENT_CAP_ALL_CAPABILITIES;

        // Strictly what the client can do. Where the preedit is drawn is the
        // user's preference (/FrontEnd/OnTheSpot) and says nothing about the
        // client's ability, so it must not be folded in here.
        if (!ic->impl->use_preedit)
            cap -= SCIM_CLIENT_CAP_ONTHESPOT_PREEDIT;

        ic->impl->si->update_client_capabilities (cap);
    }
}

#ifdef SCIM_HAS_KIMPANEL
// Only built with the kimpanel backend: the agent these drive does not exist
// otherwise, and the call sites in the version modules are guarded to match.

// libdbus reads ahead: the flush after an update, and the Introspect made when
// a panel appears, can pull an incoming message -- a click on a candidate --
// into its queue, where the fd watch no longer sees it. Asked before every
// poll, this source dispatches such a queue instead of leaving it there until
// the next message arrives.
static gboolean
kimpanel_pending_prepare (GSource *source, gint *timeout)
{
    (void) source;
    *timeout = -1;
    return _kimpanel.has_pending ();
}

static gboolean
kimpanel_pending_check (GSource *source)
{
    (void) source;
    return _kimpanel.has_pending ();
}

// The bus connection died. Stop watching and go back to drawing candidates
// ourselves, rather than pushing them at something no longer listening.
// libdbus closes the socket when it notices, so the fd watch has to go too:
// left on a closed fd it never fires again and the main loop spins.
static void
kimpanel_lost (bool remove_watch)
{
    _kimpanel.close ();
    if (_kimpanel_iochannel) {
        if (remove_watch && _kimpanel_iochannel_source)
            g_source_remove (_kimpanel_iochannel_source);
        g_io_channel_unref (_kimpanel_iochannel);
        _kimpanel_iochannel = 0;
        _kimpanel_iochannel_source = 0;
    }
    if (_kimpanel_pending_source) {
        g_source_destroy (_kimpanel_pending_source);
        g_source_unref (_kimpanel_pending_source);
        _kimpanel_pending_source = 0;
    }
    select_sink ();
}

static gboolean
kimpanel_pending_dispatch (GSource *source, GSourceFunc callback, gpointer user_data)
{
    (void) source; (void) callback; (void) user_data;
    _kimpanel.process_events ();
    // A send can be what found the bus gone, with only this source left to
    // notice.
    if (!_kimpanel.is_connected ()) {
        kimpanel_lost (true);
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static GSourceFuncs kimpanel_pending_funcs = {
    kimpanel_pending_prepare, kimpanel_pending_check, kimpanel_pending_dispatch, 0, 0, 0
};

gboolean
kimpanel_iochannel_handler (GIOChannel *source, GIOCondition condition, gpointer user_data)
{
    (void) source; (void) user_data;

    if (condition == G_IO_IN) {
        _kimpanel.process_events ();
        if (_kimpanel.is_connected ())
            return TRUE;
    }

    // The bus connection died; the watch goes with the FALSE returned here.
    kimpanel_lost (false);
    return FALSE;
}

void
kimpanel_initialize ()
{
    // Defaults to true, and asks nothing about the desktop: kimpanel is a
    // protocol, not a KDE feature -- the Plasma applet, the GNOME shell
    // extension and KIMToy all speak it -- so whether one is there is answered
    // by looking, not by guessing from XDG_CURRENT_DESKTOP. Connecting is what
    // makes that answerable; select_sink () decides what to do with it.
    // Already watching: finalize () leaves the connection up, and initialize ()
    // runs again after a module shutdown. A second watch on the same fd leaked
    // the first channel.
    if (_kimpanel_iochannel)
        return;

    bool want = _config.null ()
                ? true
                : _config->read (String ("/Panel/UseKimpanel"), true);
    if (!want || !_kimpanel.connect ())
        return;

    _kimpanel.signal_connect_panel_presence_changed ([] (bool) { select_sink (); });

    int fd = _kimpanel.event_fd ();
    if (fd >= 0) {
        _kimpanel_iochannel = g_io_channel_unix_new (fd);
        _kimpanel_iochannel_source =
            g_io_add_watch (_kimpanel_iochannel,
                            (GIOCondition) (G_IO_IN | G_IO_ERR | G_IO_HUP),
                            kimpanel_iochannel_handler, 0);
        _kimpanel_pending_source = g_source_new (&kimpanel_pending_funcs, sizeof (GSource));
        g_source_attach (_kimpanel_pending_source, 0);
    }
}
#endif

bool
check_socket_frontend ()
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

void
finalize (void)
{
    SCIM_DEBUG_FRONTEND(1) << "Finalizing GTK SCIM IMModule...\n";

    // Reset this first so that the shared instance could be released correctly afterwards.
    _default_instance.reset ();

    SCIM_DEBUG_FRONTEND(2) << "Finalize all IC partially.\n";
    while (_used_ic_impl_list) {
        // In case in "shared input method" mode,
        // all contexts share only one instance,
        // so we need point the reference pointer correctly before finalizing.
        _used_ic_impl_list->si->set_frontend_data (static_cast <void*> (_used_ic_impl_list->parent));
        gtk_im_context_scim_finalize_partial (_used_ic_impl_list->parent);
    }

    delete_all_ic_impl ();

    _fallback_instance.reset ();
    _fallback_factory.reset ();

    SCIM_DEBUG_FRONTEND(2) << " Releasing BackEnd...\n";
    _backend.reset ();

    SCIM_DEBUG_FRONTEND(2) << " Releasing Config...\n";
    _config.reset ();

    if (_config_module) {
        SCIM_DEBUG_FRONTEND(2) << " Deleting _config_module...\n";
        delete _config_module;
        _config_module = 0;
    }

    _focused_ic = 0;

    _scim_initialized = false;

#ifdef SCIM_HAS_CANDIDATES
    candidates_finalize ();
#endif
    panel_finalize ();
}

void
open_next_factory (GtkIMContextSCIM *ic)
{
    SCIM_DEBUG_FRONTEND(2) << "open_next_factory context=" << ic->id << "\n";
    IMEngineFactoryPointer sf = _backend->get_next_factory ("", "UTF-8", ic->impl->si->get_factory_uuid ());

    if (!sf.null ()) {
        turn_off_ic (ic);
        ic->impl->si = sf->create_instance ("UTF-8", ic->impl->si->get_id ());
        ic->impl->si->set_frontend_data (static_cast <void*> (ic));
        ic->impl->preedit_string = WideString ();
        ic->impl->preedit_caret = 0;
        attach_instance (ic->impl->si);
        _backend->set_default_factory (_language, sf->get_uuid ());
        _panel_client.register_input_context (ic->id, sf->get_uuid ());
        set_ic_capabilities (ic);
        turn_on_ic (ic);

        if (_shared_input_method) {
            _default_instance = ic->impl->si;
            ic->impl->shared_si = true;
        }
    }
}

void
open_previous_factory (GtkIMContextSCIM *ic)
{
    SCIM_DEBUG_FRONTEND(2) << "open_previous_factory context=" << ic->id << "\n";
    IMEngineFactoryPointer sf = _backend->get_previous_factory ("", "UTF-8", ic->impl->si->get_factory_uuid ());

    if (!sf.null ()) {
        turn_off_ic (ic);
        ic->impl->si = sf->create_instance ("UTF-8", ic->impl->si->get_id ());
        ic->impl->si->set_frontend_data (static_cast <void*> (ic));
        ic->impl->preedit_string = WideString ();
        ic->impl->preedit_caret = 0;
        attach_instance (ic->impl->si);
        _backend->set_default_factory (_language, sf->get_uuid ());
        _panel_client.register_input_context (ic->id, sf->get_uuid ());
        set_ic_capabilities (ic);
        turn_on_ic (ic);

        if (_shared_input_method) {
            _default_instance = ic->impl->si;
            ic->impl->shared_si = true;
        }
    }
}

void
open_specific_factory (GtkIMContextSCIM *ic,
                       const String     &uuid)
{
    SCIM_DEBUG_FRONTEND(2) << "open_specific_factory context=" << ic->id << "\n";

    // The same input method is selected, just turn on the IC.
    if (ic->impl->si->get_factory_uuid () == uuid) {
        turn_on_ic (ic);
        return;
    }

    IMEngineFactoryPointer sf = _backend->get_factory (uuid);

    if (uuid.length () && !sf.null ()) {
        turn_off_ic (ic);
        ic->impl->si = sf->create_instance ("UTF-8", ic->impl->si->get_id ());
        ic->impl->si->set_frontend_data (static_cast <void*> (ic));
        ic->impl->preedit_string = WideString ();
        ic->impl->preedit_caret = 0;
        attach_instance (ic->impl->si);
        _backend->set_default_factory (_language, sf->get_uuid ());
        _panel_client.register_input_context (ic->id, sf->get_uuid ());
        set_ic_capabilities (ic);
        turn_on_ic (ic);

        if (_shared_input_method) {
            _default_instance = ic->impl->si;
            ic->impl->shared_si = true;
        }
    } else {
        turn_off_ic (ic);
    }
}

void
attach_instance (const IMEngineInstancePointer &si)
{
    si->signal_connect_show_preedit_string (
        slot (slot_show_preedit_string));
    si->signal_connect_show_aux_string (
        slot (slot_show_aux_string));
    si->signal_connect_show_lookup_table (
        slot (slot_show_lookup_table));

    si->signal_connect_hide_preedit_string (
        slot (slot_hide_preedit_string));
    si->signal_connect_hide_aux_string (
        slot (slot_hide_aux_string));
    si->signal_connect_hide_lookup_table (
        slot (slot_hide_lookup_table));

    si->signal_connect_update_preedit_caret (
        slot (slot_update_preedit_caret));
    si->signal_connect_update_preedit_string (
        slot (slot_update_preedit_string));
    si->signal_connect_update_aux_string (
        slot (slot_update_aux_string));
    si->signal_connect_update_lookup_table (
        slot (slot_update_lookup_table));

    si->signal_connect_commit_string (
        slot (slot_commit_string));

    si->signal_connect_forward_key_event (
        slot (slot_forward_key_event));

    si->signal_connect_register_properties (
        slot (slot_register_properties));

    si->signal_connect_update_property (
        slot (slot_update_property));

    si->signal_connect_beep (
        slot (slot_beep));

    si->signal_connect_start_helper (
        slot (slot_start_helper));

    si->signal_connect_stop_helper (
        slot (slot_stop_helper));

    si->signal_connect_send_helper_event (
        slot (slot_send_helper_event));

    si->signal_connect_get_surrounding_text (
        slot (slot_get_surrounding_text));

    si->signal_connect_delete_surrounding_text (
        slot (slot_delete_surrounding_text));
}

void 
slot_commit_string (IMEngineInstanceBase *si,
                    const WideString & str)
{
    SCIM_DEBUG_FRONTEND(1) << "slot_commit_string...\n";

    GtkIMContextSCIM *ic = static_cast<GtkIMContextSCIM *> (si->get_frontend_data ());

    if (ic)
        g_signal_emit_by_name (ic, "commit", utf8_wcstombs (str).c_str ());
}

void 
slot_register_properties (IMEngineInstanceBase *si,
                          const PropertyList & properties)
{
    SCIM_DEBUG_FRONTEND(1) << "slot_register_properties...\n";

    GtkIMContextSCIM *ic = static_cast<GtkIMContextSCIM *> (si->get_frontend_data ());

    if (ic && ic->impl && _focused_ic == ic)
        _panel_client.register_properties (ic->id, properties);
}

void 
slot_update_property (IMEngineInstanceBase *si,
                      const Property & property)
{
    SCIM_DEBUG_FRONTEND(1) << "slot_update_property ...\n";

    GtkIMContextSCIM *ic = static_cast<GtkIMContextSCIM *> (si->get_frontend_data ());

    if (ic && ic->impl && _focused_ic == ic)
        _panel_client.update_property (ic->id, property);
}

void
slot_start_helper (IMEngineInstanceBase *si,
                   const String &helper_uuid)
{
    GtkIMContextSCIM *ic = static_cast<GtkIMContextSCIM *> (si->get_frontend_data ());

    SCIM_DEBUG_FRONTEND(1) << "slot_start_helper helper= " << helper_uuid << " context="
                           << (ic ? ic->id : -1) << " ic=" << ic
                           << " ic-uuid=" << ((ic && ic->impl) ? ic->impl->si->get_factory_uuid () : "") << "...\n";

    if (ic && ic->impl)
        _panel_client.start_helper (ic->id, helper_uuid);
}

void
slot_stop_helper (IMEngineInstanceBase *si,
                  const String &helper_uuid)
{
    GtkIMContextSCIM *ic = static_cast<GtkIMContextSCIM *> (si->get_frontend_data ());

    SCIM_DEBUG_FRONTEND(1) << "slot_stop_helper helper= " << helper_uuid << " context=" << (ic ? ic->id : -1) << " ic=" << ic << "...\n";

    if (ic && ic->impl)
        _panel_client.stop_helper (ic->id, helper_uuid);
}

void
slot_send_helper_event (IMEngineInstanceBase *si,
                        const String      &helper_uuid,
                        const Transaction &trans)
{
    GtkIMContextSCIM *ic = static_cast<GtkIMContextSCIM *> (si->get_frontend_data ());

    SCIM_DEBUG_FRONTEND(1) << "slot_send_helper_event helper= " << helper_uuid << " context="
                           << (ic ? ic->id : -1) << " ic=" << ic
                           << " ic-uuid=" << ((ic && ic->impl) ? ic->impl->si->get_factory_uuid () : "") << "...\n";

    if (ic && ic->impl)
        _panel_client.send_helper_event (ic->id, helper_uuid, trans);
}

bool
slot_delete_surrounding_text (IMEngineInstanceBase *si,
                              int                    offset,
                              int                    len)
{
    SCIM_DEBUG_FRONTEND(1) << "slot_delete_surrounding_text ...\n";

    GtkIMContextSCIM *ic = static_cast<GtkIMContextSCIM *> (si->get_frontend_data ());

    if (ic && ic->impl && _focused_ic == ic)
        return gtk_im_context_delete_surrounding (GTK_IM_CONTEXT (_focused_ic), offset, len);
    return false;
}

void
fallback_commit_string_cb (IMEngineInstanceBase  */* si */,
                           const WideString      &str)
{
    if (_focused_ic && _focused_ic->impl)
        g_signal_emit_by_name (_focused_ic, "commit", utf8_wcstombs (str).c_str ());
}


// A hack to shut the immodule down cleanly even when im_module_exit () is not
// called on the way out.
//
// Defined here, and last: it tears down the state above, so it has to be
// destroyed before any of it. Within one translation unit that is guaranteed --
// destruction runs in reverse order of definition -- but across two it is not,
// and while this lived in the module it was destroyed after _panel_client had
// already gone, taking the process down on exit.
class FinalizeHandler
{
public:
    FinalizeHandler () {
        SCIM_DEBUG_FRONTEND(1) << "FinalizeHandler::FinalizeHandler ()\n";
    }
    ~FinalizeHandler () {
        if (_scim_initialized) {
            SCIM_DEBUG_FRONTEND(1) << "FinalizeHandler::~FinalizeHandler ()\n";
            gtk_im_context_scim_shutdown ();
        }
    }
};

static FinalizeHandler _finalize_handler;
