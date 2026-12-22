/** @file scimgtkimcommon.h
 *  @brief the part of the GTK immodule that does not depend on the toolkit
 *         version.
 *
 *  GTK2, GTK3 and GTK4 each need their own immodule -- their input-method and
 *  event APIs differ far too much to branch inside one file -- but most of what
 *  those modules do is not GTK at all. Talking to the panel, driving the
 *  backend, matching hotkeys, switching engines and keeping the input-context
 *  list are identical work whatever draws the window, and were carried three
 *  times.
 *
 *  That work lives here, compiled into each module. What stays behind in
 *  gtkN/ is the toolkit: creating widgets and surfaces, translating events,
 *  drawing or delegating the candidates, and the GObject boilerplate that
 *  differs with the GTK version.
 *
 *  The seam is this header. Everything below @c "implemented per version" is
 *  called from here and defined there, which is why those functions are not
 *  static in the module sources.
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

#pragma once

#include <gtk/gtk.h>
#include <scim.h>

/* Each version declares GtkIMContextSCIM itself; the files differ only in
 * name, and the compile picks up its own directory first. */
#if GTK_CHECK_VERSION(4, 0, 0)
#include "scimgtkimcontext.h"
#else
#include "gtkimcontextscim.h"
#endif

// kimpanel draws nothing itself and needs no cairo, so it is a candidate UI in
// builds that have no Cairo renderer at all. The sink plumbing -- the _sink
// pointer, select_sink () and the callbacks it wires up -- therefore belongs to
// either backend, not to the renderer.
//
// Derived here rather than in each module: both halves have to agree, and when
// only one of them defined it the shared half left _sink undefined at link.
#if defined (SCIM_HAS_CANDIDATES) || defined (SCIM_HAS_KIMPANEL)
#define SCIM_HAS_CANDIDATES_SINK 1
#endif

#ifdef SCIM_HAS_CANDIDATES_SINK
#include "scim_candidates_sink.h"
#endif
#ifdef SCIM_HAS_KIMPANEL
#include "scim_kimpanel_agent.h"
#endif

using namespace scim;

/* The GType is registered by the version module (the class and instance init
 * are toolkit code); everything else casts through these. */
extern GType _gtk_type_im_context_scim;

#define GTK_TYPE_IM_CONTEXT_SCIM             _gtk_type_im_context_scim
#define GTK_IM_CONTEXT_SCIM(obj)             (G_TYPE_CHECK_INSTANCE_CAST ((obj), GTK_TYPE_IM_CONTEXT_SCIM, GtkIMContextSCIM))
#define GTK_IM_CONTEXT_SCIM_CLASS(klass)     (G_TYPE_CHECK_CLASS_CAST ((klass), GTK_TYPE_IM_CONTEXT_SCIM, GtkIMContextSCIMClass))
#define GTK_IS_IM_CONTEXT_SCIM(obj)          (G_TYPE_CHECK_INSTANCE_TYPE ((obj), GTK_TYPE_IM_CONTEXT_SCIM))
#define GTK_IS_IM_CONTEXT_SCIM_CLASS(klass)  (G_TYPE_CHECK_CLASS_TYPE ((klass), GTK_TYPE_IM_CONTEXT_SCIM))
#define GTK_IM_CONTEXT_SCIM_GET_CLASS(obj)   (G_TYPE_INSTANCE_GET_CLASS ((obj), GTK_TYPE_IM_CONTEXT_SCIM, GtkIMContextSCIMClass))

#ifndef SCIM_KEYBOARD_ICON_FILE
  #define SCIM_KEYBOARD_ICON_FILE            (SCIM_ICONDIR "/keyboard.png")
#endif

/**
 * @brief Per-input-context state.
 *
 * Shared but for the handle on the client: GTK4 has no GdkWindow, and an
 * immodule there is given the widget instead. The candidate rectangle is
 * GTK3-and-later; GTK2 has no popover to point at one.
 */
struct _GtkIMContextSCIMImpl
{
    GtkIMContextSCIM        *parent;
    IMEngineInstancePointer  si;
#if GTK_CHECK_VERSION(4, 0, 0)
    GtkWidget               *client_widget;
#else
    GdkWindow               *client_window;
#endif
    WideString               preedit_string;
    AttributeList            preedit_attrlist;
    gint                     preedit_caret;
    gint                     cursor_x;
    gint                     cursor_y;
    // cursor_x/y are a screen position, which only X11 can tell; anything
    // drawing a window of its own is told the spot only then.
    bool                     spot_absolute;
#if GTK_CHECK_VERSION(3, 0, 0)
    gint                     cand_x;
    gint                     cand_y;
    gint                     cand_w;
    gint                     cand_h;
#endif
    gboolean                 use_preedit;
    bool                     is_on;
    bool                     shared_si;
    bool                     preedit_started;
    bool                     preedit_updating;

    GtkIMContextSCIMImpl    *next;
};

/* --- state shared by both halves ------------------------------------------ */

extern ConfigModule             *_config_module;
extern ConfigPointer             _config;
extern BackEndPointer            _backend;

extern GtkIMContextSCIM         *_focused_ic;
extern GObjectClass             *_parent_klass;

extern GtkIMContextSCIMImpl     *_free_ic_impl_list;
extern GtkIMContextSCIMImpl     *_used_ic_impl_list;

extern bool                      _scim_initialized;
extern bool                      _scim_exited;
extern int                       _instance_count;
extern int                       _context_count;

extern IMEngineInstancePointer   _default_instance;
extern IMEngineFactoryPointer    _fallback_factory;
extern IMEngineInstancePointer   _fallback_instance;

extern FrontEndHotkeyMatcher     _frontend_hotkey_matcher;
extern IMEngineHotkeyMatcher     _imengine_hotkey_matcher;

extern String                    _language;
extern bool                      _on_the_spot;
extern bool                      _shared_input_method;
extern int                       _valid_key_mask;
extern KeyboardLayout            _keyboard_layout;

extern PanelClient               _panel_client;
extern GIOChannel               *_panel_iochannel;
extern guint                     _panel_iochannel_read_source;
extern guint                     _panel_iochannel_err_source;
extern guint                     _panel_iochannel_hup_source;

#ifdef SCIM_HAS_CANDIDATES_SINK
/**
 * The candidate UI in use, or null when none is available -- a kimpanel-only
 * build with no panel widget on the desktop. Which one it points at is the
 * version's business; the shared half only ever asks whether there is one.
 */
extern CandidatesSink           *_sink;
#endif

#ifdef SCIM_HAS_KIMPANEL
extern KimpanelAgent             _kimpanel;
extern GIOChannel               *_kimpanel_iochannel;
extern guint                     _kimpanel_iochannel_source;
#endif

/* --- implemented here, called from the version modules -------------------- */

void attach_instance (const IMEngineInstancePointer &si);
bool check_socket_frontend ();
void delete_all_ic_impl ();
void fallback_commit_string_cb (IMEngineInstanceBase */* si */, const WideString &str);
bool filter_hotkeys (GtkIMContextSCIM *ic, const KeyEvent &key);
void finalize (void);
GtkIMContextSCIM * find_ic (int id);
void gtk_im_context_scim_finalize (GObject *obj);
GtkIMContext * gtk_im_context_scim_new (void);
void gtk_im_context_scim_reset (GtkIMContext *context);
void gtk_im_context_scim_set_use_preedit (GtkIMContext *context, gboolean use_preedit);
void gtk_im_context_scim_shutdown (void);
void gtk_im_slave_commit_cb (GtkIMContext */* context */, const char *str, GtkIMContextSCIM *context_scim);
void gtk_im_slave_preedit_changed_cb (GtkIMContext */* context */, GtkIMContextSCIM *context_scim);
void gtk_im_slave_preedit_end_cb (GtkIMContext */* context */, GtkIMContextSCIM *context_scim);
void gtk_im_slave_preedit_start_cb (GtkIMContext */* context */, GtkIMContextSCIM *context_scim);
#ifdef SCIM_HAS_KIMPANEL
void kimpanel_initialize ();
gboolean kimpanel_iochannel_handler (GIOChannel *source, GIOCondition condition, gpointer user_data);
#endif
GtkIMContextSCIMImpl * new_ic_impl (GtkIMContextSCIM *parent);
void open_next_factory (GtkIMContextSCIM *ic);
void open_previous_factory (GtkIMContextSCIM *ic);
void open_specific_factory (GtkIMContextSCIM *ic, const String &uuid);
void panel_finalize ();
void panel_initialize ();
gboolean panel_iochannel_handler (GIOChannel */* source */, GIOCondition condition, gpointer /* user_data */);
void panel_req_focus_in (GtkIMContextSCIM *ic);
void panel_req_show_factory_menu (GtkIMContextSCIM *ic);
void panel_req_show_help (GtkIMContextSCIM *ic);
void panel_req_update_factory_info (GtkIMContextSCIM *ic);
void panel_slot_change_factory (int context, const String &uuid);
void panel_slot_commit_string (int context, const WideString &wstr);
void panel_slot_exit (int /* context */);
void panel_slot_lookup_table_page_down (int context);
void panel_slot_lookup_table_page_up (int context);
void panel_slot_move_preedit_caret (int context, int caret_pos);
void panel_slot_process_helper_event (int context, const String &target_uuid, const String &helper_uuid, const Transaction &trans);
void panel_slot_reload_config (int /* context */);
void panel_slot_request_factory_menu (int context);
void panel_slot_request_help (int context);
void panel_slot_select_candidate (int context, int cand_index);
void panel_slot_trigger_property (int context, const String &property);
bool preedit_in_client (const GtkIMContextSCIM *ic);
void set_ic_capabilities (GtkIMContextSCIM *ic);
void sink_move_preedit_caret (int pos);
void sink_page_down ();
void sink_page_up ();
void sink_select_candidate (int index);
void slot_commit_string (IMEngineInstanceBase *si, const WideString & str);
bool slot_delete_surrounding_text (IMEngineInstanceBase *si, int offset, int len);
void slot_register_properties (IMEngineInstanceBase *si, const PropertyList & properties);
void slot_send_helper_event (IMEngineInstanceBase *si, const String &helper_uuid, const Transaction &trans);
void slot_start_helper (IMEngineInstanceBase *si, const String &helper_uuid);
void slot_stop_helper (IMEngineInstanceBase *si, const String &helper_uuid);
void slot_update_property (IMEngineInstanceBase *si, const Property & property);
void turn_off_ic (GtkIMContextSCIM *ic);

// Take the candidate UI down when this process stops composing: on focus-out
// and when the IM is turned off. Focus-in brings it back up.
void sink_take_down ();
void turn_on_ic (GtkIMContextSCIM *ic);

/* --- implemented per version, called from here ---------------------------- */
/*
 * Not static in the module sources, and that is the whole seam: the shared half
 * drives the input method and calls back into whichever toolkit is drawing.
 */

void select_sink ();
void candidates_finalize ();
void panel_req_update_screen (GtkIMContextSCIM *ic);
void gtk_im_context_scim_finalize_partial (GtkIMContextSCIM *context_scim);
void slot_show_preedit_string (IMEngineInstanceBase *si);
void slot_show_aux_string (IMEngineInstanceBase *si);
void slot_show_lookup_table (IMEngineInstanceBase *si);
void slot_hide_preedit_string (IMEngineInstanceBase *si);
void slot_hide_aux_string (IMEngineInstanceBase *si);
void slot_hide_lookup_table (IMEngineInstanceBase *si);
void slot_update_preedit_caret (IMEngineInstanceBase *si, int caret);
void slot_update_preedit_string (IMEngineInstanceBase *si, const WideString & str, const AttributeList & attrs);
void slot_update_aux_string (IMEngineInstanceBase *si, const WideString & str, const AttributeList & attrs);
void slot_update_lookup_table (IMEngineInstanceBase *si, const LookupTable & table);
void slot_beep (IMEngineInstanceBase *si);
void slot_forward_key_event (IMEngineInstanceBase *si, const KeyEvent & key);
bool slot_get_surrounding_text (IMEngineInstanceBase *si, WideString &text, int &cursor, int maxlen_before, int maxlen_after);
