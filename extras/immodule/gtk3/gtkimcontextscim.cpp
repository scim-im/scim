/** @file gtkimcontextscim.cpp
 *  @brief immodule for GTK.
 */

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
 * $Id: gtkimcontextscim.cpp,v 1.170.2.13 2007/06/16 06:23:38 suzhe Exp $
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
#include <sys/wait.h>
#include <sys/time.h>
#include <unistd.h>
#include <gtk/gtk.h>
#include <gdk/gdk.h>
#include <gdk/gdkkeysyms.h>

#ifdef GDK_WINDOWING_X11 
#include <X11/X.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <gdk/gdkx.h>
#endif

#include "scim_private.h"
#include "scim.h"

// SCIM's X11 helpers are only linked into a build with SCIM's X11 support, so
// GTK being able to talk to X11 is not enough on its own.
#if defined (GDK_WINDOWING_X11) && defined (SCIM_ENABLE_X11)
#define SCIM_GTK3_USE_X11 1
#include "scim_x11_utils.h"
#endif
#ifdef SCIM_HAS_CANDIDATES
#include "scim_candidates.h"
// A standalone override-redirect window, for a client the popover cannot anchor
// to. Needs GTK's X11 backend to translate coordinates, and the X11 candidate
// library to draw with -- which a Wayland-only build does not have, even though
// GTK itself may still carry X11 support.
#if defined (SCIM_HAS_CANDIDATES_X11_LIB) && defined (GDK_WINDOWING_X11)
#define SCIM_HAS_CANDIDATES_X11 1
#include "scim_candidates_x11.h"
#endif
#endif
#include "scim_candidates_sink.h"
#ifdef SCIM_HAS_KIMPANEL
#include "scim_kimpanel_agent.h"
#endif

// kimpanel draws nothing itself and needs no cairo, so it is a candidate UI in
// builds that have no Cairo renderer at all. The sink plumbing -- the _sink
// pointer, select_sink () and the callbacks it wires up -- therefore belongs to
// either backend, not to the renderer.

#define SEND_EVENT_MASK 0x02

using namespace scim;

#include "gtkimcontextscim.h"
#include "scimgtkimcommon.h"




/* Typedef */

/* Input Context handling functions. */
static void                   delete_ic_impl            (GtkIMContextSCIMImpl   *impl);

#ifdef SCIM_HAS_CANDIDATES
// Follow the application's own light/dark setting, so the candidate panel matches
// the window it is drawn over. Read straight off GtkSettings: sampling a widget's
// colour is more accurate, but doing it the way the panel does -- realizing a
// throwaway GtkWindow -- creates and destroys a surface every time, which is far
// too much to pay inside an application's input path.
static void
candidates_sync_dark_hint (void)
{
    GtkSettings *settings = gtk_settings_get_default ();
    if (!settings)
        return;

    gboolean prefer_dark = FALSE;
    gchar   *theme       = 0;
    g_object_get (settings,
                  "gtk-application-prefer-dark-theme", &prefer_dark,
                  "gtk-theme-name", &theme, NULL);

    bool dark = prefer_dark ||
                (theme && g_str_has_suffix (theme, "-dark")) ||
                (theme && g_str_has_suffix (theme, "-Dark"));
    g_free (theme);

    scim_candidates_set_dark_hint (dark);
}
#endif




/* Methods declaration */
static void     gtk_im_context_scim_class_init          (GtkIMContextSCIMClass  *klass,
                                                         gpointer               *klass_data);
static void     gtk_im_context_scim_init                (GtkIMContextSCIM       *context_scim,
                                                         GtkIMContextSCIMClass  *klass);
 void     gtk_im_context_scim_finalize_partial    (GtkIMContextSCIM       *context_scim);
static void     gtk_im_context_scim_set_client_window   (GtkIMContext           *context,
                                                         GdkWindow              *client_window);
static gboolean gtk_im_context_scim_filter_keypress     (GtkIMContext           *context,
                                                         GdkEventKey            *key);
static void     gtk_im_context_scim_focus_in            (GtkIMContext           *context);
static void     gtk_im_context_scim_focus_out           (GtkIMContext           *context);
static void     gtk_im_context_scim_set_cursor_location (GtkIMContext           *context,
                                                         GdkRectangle           *area);
static void     gtk_im_context_scim_get_preedit_string  (GtkIMContext           *context,
                                                         gchar                 **str,
                                                         PangoAttrList         **attrs,
                                                         gint                   *cursor_pos);

static gboolean process_key_event                       (GdkEventKey            *event);


/* private functions */
static void     panel_slot_process_key_event            (int                     context,
                                                         const KeyEvent         &key);
static void     panel_slot_forward_key_event            (int                     context,
                                                         const KeyEvent         &key);

 void     panel_req_update_screen                 (GtkIMContextSCIM       *ic);

/* Panel iochannel handler*/
#ifdef SCIM_HAS_CANDIDATES_SINK
 void     select_sink                             ();
#endif

/* utility functions */


static KeyEvent keyevent_gdk_to_scim                    (const GtkIMContextSCIM *ic,
                                                         const GdkEventKey      &gdkevent);

static GdkEventKey keyevent_scim_to_gdk                 (const GtkIMContextSCIM *ic,
                                                         const KeyEvent         &scimkey);

static void     initialize                              (void);





/* slot functions */
 void     slot_show_preedit_string                (IMEngineInstanceBase   *si);
 void     slot_show_aux_string                    (IMEngineInstanceBase   *si);
 void     slot_show_lookup_table                  (IMEngineInstanceBase   *si);

 void     slot_hide_preedit_string                (IMEngineInstanceBase   *si);
 void     slot_hide_aux_string                    (IMEngineInstanceBase   *si);
 void     slot_hide_lookup_table                  (IMEngineInstanceBase   *si);

 void     slot_update_preedit_caret               (IMEngineInstanceBase   *si,
                                                         int                     caret);
 void     slot_update_preedit_string              (IMEngineInstanceBase   *si,
                                                         const WideString       &str,
                                                         const AttributeList    &attrs);
 void     slot_update_aux_string                  (IMEngineInstanceBase   *si,
                                                         const WideString       &str,
                                                         const AttributeList    &attrs);
 void     slot_forward_key_event                  (IMEngineInstanceBase   *si,
                                                         const KeyEvent         &key);
 void     slot_update_lookup_table                (IMEngineInstanceBase   *si,
                                                         const LookupTable      &table);

 void     slot_beep                               (IMEngineInstanceBase   *si);
 bool     slot_get_surrounding_text               (IMEngineInstanceBase   *si,
                                                         WideString             &text,
                                                         int                    &cursor,
                                                         int                     maxlen_before,
                                                         int                     maxlen_after);

static void     reload_config_callback                  (const ConfigPointer    &config);





/* Local variables declaration */








static GdkRGBA                                          _normal_bg;
static GdkRGBA                                          _normal_text;
static GdkRGBA                                          _active_bg;
static GdkRGBA                                          _active_text;

// GdkRGBA carries each channel as a double in [0,1], while Pango's color
// attributes take 16-bit components. Handing a GdkRGBA channel straight to
// pango_attr_foreground_new () truncates every color to 0, which paints the
// preedit black on black -- a solid rectangle where the text should be.
static inline guint16
rgba_to_pango (double channel)
{
    if (channel <= 0.0) return 0;
    if (channel >= 1.0) return 65535;
    return (guint16) (channel * 65535.0 + 0.5);
}






#ifdef SCIM_HAS_CANDIDATES_SINK
// The candidate UI in use: the popover below, kimpanel when a Plasma panel
// widget is there to draw for us, or the standalone X11 window. Null while none
// of them is available -- a kimpanel-only build with no panel widget present.
#endif

#ifdef SCIM_HAS_KIMPANEL
#endif

#ifdef SCIM_HAS_CANDIDATES
static CandidatesUI                                     _candidates_ui;

static GtkWidget                                       *_candidates_popover          = 0;
static GtkWidget                                       *_candidates_area             = 0;

// Defined further down; needed by the popover code above it.
static void candidates_hide ();

// Sub-step scroll carried between events. Cleared with the candidate list, so a
// remainder left by one composition cannot page the next.
static gdouble _candidates_scroll_accum = 0.0;

#ifdef SCIM_HAS_CANDIDATES_X11
// The fallback for a client whose GdkWindow has no widget behind it: a Chromium
// browser creates the window itself, so a GtkPopover has nothing to anchor to
// and the candidates would simply never appear. Opened the first time such a
// client is focused, so an ordinary application never pays for the extra
// display connection.
static CandidatesUIX11                                  _candidates_x11;
static GIOChannel                                      *_candidates_x11_iochannel    = 0;
static guint                                            _candidates_x11_source       = 0;
static bool                                             _candidates_x11_unavailable  = false;
#endif
#endif





/* Function Implementations */


static void
delete_ic_impl (GtkIMContextSCIMImpl   *impl)
{
    GtkIMContextSCIMImpl *rec, *last = 0;

    for (rec = _used_ic_impl_list; rec != 0; last = rec, rec = rec->next) {
        if (rec == impl) {
            if (last != 0)
                last->next = rec->next;
            else
                _used_ic_impl_list = rec->next;

            rec->next = _free_ic_impl_list;
            _free_ic_impl_list = rec;

            rec->parent = 0;
            rec->si.reset ();
            rec->client_window = 0;
            rec->preedit_string = WideString ();
            rec->preedit_attrlist.clear ();

            return;
        }
    }
}





/* Public functions */

void
gtk_im_context_scim_register_type (GTypeModule *type_module)
{
    static const GTypeInfo im_context_scim_info =
    {
        sizeof               (GtkIMContextSCIMClass),
        (GBaseInitFunc)       NULL,
        (GBaseFinalizeFunc)   NULL,
        (GClassInitFunc)      gtk_im_context_scim_class_init,
        NULL,                 /* class_finalize */
        NULL,                 /* class_data */
        sizeof               (GtkIMContextSCIM),
        0,
        (GInstanceInitFunc)  gtk_im_context_scim_init,
        NULL,                 /* value_table */
    };

    SCIM_DEBUG_FRONTEND(1) << "gtk_im_context_scim_register_type...\n";

    if (!_gtk_type_im_context_scim) {
        _gtk_type_im_context_scim = 
            g_type_module_register_type (type_module,
                                     GTK_TYPE_IM_CONTEXT,
                                     "GtkIMContextSCIM",
                                     &im_context_scim_info,
                                     (GTypeFlags) 0);
        g_type_module_use (type_module);
    }
}


/* Private functions */
static void
gtk_im_context_scim_class_init (GtkIMContextSCIMClass *klass,
                                gpointer              */* klass_data */)
{
    SCIM_DEBUG_FRONTEND(1) << "gtk_im_context_scim_class_init...\n";

    GtkIMContextClass *im_context_klass = GTK_IM_CONTEXT_CLASS (klass);
    GObjectClass      *gobject_klass    = G_OBJECT_CLASS (klass);

    _parent_klass = (GObjectClass *) g_type_class_peek_parent (klass);

    im_context_klass->set_client_window   = gtk_im_context_scim_set_client_window;
    im_context_klass->filter_keypress     = gtk_im_context_scim_filter_keypress;
    im_context_klass->reset               = gtk_im_context_scim_reset;
    im_context_klass->get_preedit_string  = gtk_im_context_scim_get_preedit_string;
    im_context_klass->focus_in            = gtk_im_context_scim_focus_in;
    im_context_klass->focus_out           = gtk_im_context_scim_focus_out;
    im_context_klass->set_cursor_location = gtk_im_context_scim_set_cursor_location;
    im_context_klass->set_use_preedit     = gtk_im_context_scim_set_use_preedit;
    gobject_klass->finalize               = gtk_im_context_scim_finalize;

    if (!_scim_initialized) {
        initialize ();
        _scim_initialized = true;
    }
}

static void
gtk_im_context_scim_init (GtkIMContextSCIM      *context_scim,
                          GtkIMContextSCIMClass */* klass */)
{
    SCIM_DEBUG_FRONTEND(1) << "gtk_im_context_scim_init...\n";

    context_scim->impl = NULL;

    /* slave exists for using gtk+'s table based input method */
    context_scim->slave_preedit = false;
    context_scim->slave = gtk_im_context_simple_new ();
    g_signal_connect(G_OBJECT(context_scim->slave),
                     "commit",
                     G_CALLBACK(gtk_im_slave_commit_cb),
                     context_scim);
    
    g_signal_connect(G_OBJECT(context_scim->slave),
                     "preedit-changed",
                     G_CALLBACK(gtk_im_slave_preedit_changed_cb),
                     context_scim);
    
    g_signal_connect(G_OBJECT(context_scim->slave),
                     "preedit-start",
                     G_CALLBACK(gtk_im_slave_preedit_start_cb),
                     context_scim);
    
    g_signal_connect(G_OBJECT(context_scim->slave),
                     "preedit-end",
                     G_CALLBACK(gtk_im_slave_preedit_end_cb),
                     context_scim);




    if (_backend.null ()) return;

    IMEngineInstancePointer si;

    // Use the default instance if "shared input method" mode is enabled.
    if (_shared_input_method && !_default_instance.null ()) {
        si = _default_instance;
        SCIM_DEBUG_FRONTEND(2) << "use default instance: " << si->get_id () << " " << si->get_factory_uuid () << "\n";
    }

    // Not in "shared input method" mode, or no default instance, create an instance.
    if (si.null ()) {
        IMEngineFactoryPointer factory = _backend->get_default_factory (_language, "UTF-8");
        if (factory.null ()) return;
        si = factory->create_instance ("UTF-8", _instance_count++);
        if (si.null ()) return;
        attach_instance (si);
        SCIM_DEBUG_FRONTEND(2) << "create new instance: " << si->get_id () << " " << si->get_factory_uuid () << "\n";
    }

    // If "shared input method" mode is enabled, and there is no default instance,
    // then store this instance as default one.
    if (_shared_input_method && _default_instance.null ()) {
        SCIM_DEBUG_FRONTEND(2) << "update default instance.\n";
        _default_instance = si;
    }

    context_scim->impl = new_ic_impl (context_scim);

    context_scim->impl->si = si;
    context_scim->impl->client_window = NULL;
    context_scim->impl->preedit_caret = 0;
    context_scim->impl->cursor_x = 0;
    context_scim->impl->cursor_y = 0;
    context_scim->impl->spot_absolute = false;
    context_scim->impl->cand_x = 0;
    context_scim->impl->cand_y = 0;
    context_scim->impl->cand_w = 0;
    context_scim->impl->cand_h = 0;
    context_scim->impl->is_on = FALSE;
    context_scim->impl->shared_si = _shared_input_method;
    // The toolkit's answer, not ours: GTK reports it through set_use_preedit ()
    // for widgets that cannot host a preedit, and defaults to being able to.
    context_scim->impl->use_preedit = TRUE;
    context_scim->impl->preedit_started = false;
    context_scim->impl->preedit_updating = false;

    context_scim->id = _context_count++;

    if (_shared_input_method)
        context_scim->impl->is_on = _config->read (String (SCIM_STATE_FRONTEND_IM_OPENED_BY_DEFAULT), _config->read (String (SCIM_CONFIG_FRONTEND_IM_OPENED_BY_DEFAULT), context_scim->impl->is_on));

    _panel_client.prepare (context_scim->id);
    _panel_client.register_input_context (context_scim->id, si->get_factory_uuid ());
    set_ic_capabilities (context_scim);
    _panel_client.send ();

    SCIM_DEBUG_FRONTEND(2) << "input context created: id = " << context_scim->id << "\n";
}

 void
gtk_im_context_scim_finalize_partial (GtkIMContextSCIM *context_scim)
{
    SCIM_DEBUG_FRONTEND(1) << "gtk_im_context_scim_finalize_partial id=" << context_scim->id << "\n";

    if (context_scim->impl) {
        _panel_client.prepare (context_scim->id);

        if (context_scim == _focused_ic)
            context_scim->impl->si->focus_out ();
 
        // Delete the instance.
        // FIXME:
        // In case the instance send out some helper event,
        // and this context has been focused out,
        // we need set the focused_ic to this context temporary.
        GtkIMContextSCIM *old_focused = _focused_ic;
        _focused_ic = context_scim;
        context_scim->impl->si.reset ();
        _focused_ic = old_focused;

        if (context_scim == _focused_ic) {
            _panel_client.turn_off (context_scim->id);
            _panel_client.focus_out (context_scim->id);
        }

        _panel_client.remove_input_context (context_scim->id);
        _panel_client.send ();

        if (context_scim->impl->client_window)
            g_object_unref (context_scim->impl->client_window);

        delete_ic_impl (context_scim->impl);

        context_scim->impl = 0;
    }

    if (context_scim == _focused_ic)
        _focused_ic = 0;
}


static void
gtk_im_context_scim_set_client_window (GtkIMContext *context,
                                       GdkWindow    *client_window)
{
    SCIM_DEBUG_FRONTEND(1) << "gtk_im_context_scim_set_client_window...\n";

    GtkIMContextSCIM *context_scim = GTK_IM_CONTEXT_SCIM (context);

    if (context_scim && context_scim->impl) {
        if (client_window)
            g_object_ref (client_window);

        if (context_scim->impl->client_window)
            g_object_unref (context_scim->impl->client_window);

        context_scim->impl->client_window = client_window;
    }
}

static gboolean
gtk_im_context_scim_filter_keypress (GtkIMContext *context,
                                     GdkEventKey  *event)
{
    SCIM_DEBUG_FRONTEND(1) << "gtk_im_context_scim_filter_keypress...\n";

    GtkIMContextSCIM *context_scim = GTK_IM_CONTEXT_SCIM (context);

    gboolean ret = FALSE;

    if (context_scim) {
        // process_key_event () serves the focused context: a key GTK gives
        // to another one, e.g. one never focused in, is not its to have.
        if (context_scim == _focused_ic)
            ret = process_key_event (event);

        if (context_scim->slave) {
            if (!ret ) {
                ret = gtk_im_context_filter_keypress (context_scim->slave, event);
            }
            else if (context_scim->slave_preedit) {
                context_scim->slave_preedit = false;
                gtk_im_context_reset (context_scim->slave);
            }
        }
    }

    return ret;
}


static void
gtk_im_context_scim_focus_in (GtkIMContext *context)
{
    GtkIMContextSCIM *context_scim = GTK_IM_CONTEXT_SCIM (context);

    SCIM_DEBUG_FRONTEND(1) << "gtk_im_context_scim_focus_in(" << context_scim->id << ")...\n";

    if (_focused_ic) {
        if (_focused_ic == context_scim) {
            SCIM_DEBUG_FRONTEND(1) << "It's already focused.\n";
            return;
        }
        SCIM_DEBUG_FRONTEND(1) << "Focus out previous IC first: " << _focused_ic->id << "\n";
        gtk_im_context_scim_focus_out (GTK_IM_CONTEXT (_focused_ic));
    }

    bool need_cap = false;
    bool need_reset = false;
    bool need_reg = false;

    if (context_scim && context_scim->impl) {
        _focused_ic = context_scim;
        _panel_client.prepare (context_scim->id);

        // Handle the "Shared Input Method" mode.
        if (_shared_input_method) {
            SCIM_DEBUG_FRONTEND(2) << "shared input method.\n";
            IMEngineFactoryPointer factory = _backend->get_default_factory (_language, "UTF-8");
            if (!factory.null ()) {
                if (_default_instance.null () || _default_instance->get_factory_uuid () != factory->get_uuid ()) {
                    _default_instance = factory->create_instance ("UTF-8", _default_instance.null () ? _instance_count++ : _default_instance->get_id ());
                    attach_instance (_default_instance);
                    SCIM_DEBUG_FRONTEND(2) << "create new default instance: " << _default_instance->get_id () << " " << _default_instance->get_factory_uuid () << "\n";
                }

                context_scim->impl->shared_si = true;
                context_scim->impl->si = _default_instance;

                context_scim->impl->is_on = _config->read (String (SCIM_STATE_FRONTEND_IM_OPENED_BY_DEFAULT), _config->read (String (SCIM_CONFIG_FRONTEND_IM_OPENED_BY_DEFAULT), context_scim->impl->is_on));
                context_scim->impl->preedit_string.clear ();
                context_scim->impl->preedit_attrlist.clear ();
                context_scim->impl->preedit_caret = 0;
                context_scim->impl->preedit_started = false;
                need_cap = true;
                need_reset = true;
                need_reg = true;
            }
        } else if (context_scim->impl->shared_si) {
            SCIM_DEBUG_FRONTEND(2) << "exit shared input method.\n";
            IMEngineFactoryPointer factory = _backend->get_default_factory (_language, "UTF-8");
            if (!factory.null ()) {
                context_scim->impl->si = factory->create_instance ("UTF-8", _instance_count++);
                context_scim->impl->preedit_string.clear ();
                context_scim->impl->preedit_attrlist.clear ();
                context_scim->impl->preedit_caret = 0;
                context_scim->impl->preedit_started = false;
                attach_instance (context_scim->impl->si);
                need_cap = true;
                need_reg = true;
                context_scim->impl->shared_si = false;
                SCIM_DEBUG_FRONTEND(2) << "create new instance: " << context_scim->impl->si->get_id () << " " << context_scim->impl->si->get_factory_uuid () << "\n";
            }
        }

        context_scim->impl->si->set_frontend_data (static_cast <void*> (context_scim));

        if (need_reg) _panel_client.register_input_context (context_scim->id, context_scim->impl->si->get_factory_uuid ());
        if (need_cap) set_ic_capabilities (context_scim);
        if (need_reset) context_scim->impl->si->reset ();

        panel_req_focus_in (context_scim);
        panel_req_update_screen (context_scim);
        panel_req_update_factory_info (context_scim);

#ifdef SCIM_HAS_CANDIDATES_SINK
        // Whether a popover can be anchored is a property of the client, so the
        // choice is re-made for whoever just took focus.
        select_sink ();
#endif

        if (context_scim->impl->is_on) {
            _panel_client.turn_on (context_scim->id);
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
            context_scim->impl->si->focus_in ();
        } else {
            _panel_client.turn_off (context_scim->id);
        }

        _panel_client.send ();
    }
}

static void
gtk_im_context_scim_focus_out (GtkIMContext *context)
{
    GtkIMContextSCIM *context_scim = GTK_IM_CONTEXT_SCIM (context);

    SCIM_DEBUG_FRONTEND(1) << "gtk_im_context_scim_focus_out(" << context_scim->id << ")...\n";

    if (context_scim && context_scim->impl && context_scim == _focused_ic) {

        _panel_client.prepare (context_scim->id);
        context_scim->impl->si->focus_out ();
        if (context_scim->impl->shared_si) context_scim->impl->si->reset ();
        sink_take_down ();
        _panel_client.turn_off (context_scim->id);
        _panel_client.focus_out (context_scim->id);
        _panel_client.send ();
        _focused_ic = 0;
    }
}

static void
gtk_im_context_scim_set_cursor_location (GtkIMContext *context,
                                         GdkRectangle *area)
{
    SCIM_DEBUG_FRONTEND(4) << "gtk_im_context_scim_set_cursor_location...\n";

    gint x, y;
    GtkIMContextSCIM *context_scim = GTK_IM_CONTEXT_SCIM (context);
 
    if (context_scim && context_scim->impl && context_scim->impl->client_window && context_scim == _focused_ic) {
        // Don't update spot location while updating preedit string.
        if (context_scim->impl->preedit_updating)
            return;

        gdk_window_get_origin(context_scim->impl->client_window, &x, &y);

        // GTK works in logical pixels; on X11 everything told the spot (the
        // candidate window, kimpanel, helpers) places in device pixels. With
        // GDK_SCALE=2 the spot was otherwise at half the caret's position.
        //
        // On Wayland the origin is not a screen position at all, so the spot
        // is kept for the X11 window only and nobody else is told it.
        gint scale = 1;
        bool absolute = false;
#ifdef GDK_WINDOWING_X11
        if (GDK_IS_X11_DISPLAY (gdk_window_get_display (context_scim->impl->client_window))) {
            scale = gdk_window_get_scale_factor (context_scim->impl->client_window);
            absolute = true;
        }
#endif
        context_scim->impl->spot_absolute = absolute;
        const gint spot_x = (x + area->x + area->width) * scale;
        const gint spot_y = (y + area->y + area->height + 8) * scale;
#ifdef SCIM_HAS_CANDIDATES_X11
        // The spot is 8 px below the caret; a window flipped above it has to
        // clear the caret's line too.
        _candidates_x11.set_spot_clearance ((area->height + 8) * scale);
#endif
        if (context_scim->impl->cursor_x != spot_x ||
            context_scim->impl->cursor_y != spot_y) {
            context_scim->impl->cursor_x = spot_x;
            context_scim->impl->cursor_y = spot_y;
            // The popover is told to point at the caret rectangle itself, not
            // at a nudged-away point: it places itself clear of that rectangle,
            // so an offset here only pushes the candidates further from the
            // text. Kept in client-window coordinates here; candidates_show ()
            // turns them into the widget's, which is what pointing_to is in.
            context_scim->impl->cand_x = area->x;
            context_scim->impl->cand_y = area->y;
            context_scim->impl->cand_w = area->width;
            context_scim->impl->cand_h = area->height;
            // A delegated panel draws a window of its own somewhere on the
            // screen, so it needs the absolute spot; the popover ignores this
            // and anchors to the widget instead.
#ifdef SCIM_HAS_CANDIDATES_SINK
            if (_sink && absolute)
                _sink->update_spot_location (context_scim->impl->cursor_x,
                                             context_scim->impl->cursor_y);
#endif
            // Helpers position their own windows from this, and the panel agent
            // is the only route to them.
            if (absolute) {
                _panel_client.prepare (context_scim->id);
                _panel_client.update_spot_location (context_scim->id,
                                                    context_scim->impl->cursor_x,
                                                    context_scim->impl->cursor_y);
                _panel_client.send ();
            }
            SCIM_DEBUG_FRONTEND(2) << "new cursor location = " << context_scim->impl->cursor_x << "," << context_scim->impl->cursor_y << "\n";
        } 
    }
}


static void
gtk_im_context_scim_get_preedit_string (GtkIMContext   *context,
                                        gchar         **str,
                                        PangoAttrList **attrs,
                                        gint           *cursor_pos)
{
    SCIM_DEBUG_FRONTEND(1) << "gtk_im_context_scim_get_preedit_string...\n";

    GtkIMContextSCIM *context_scim = GTK_IM_CONTEXT_SCIM (context);
    
    if (context_scim->slave_preedit == true) {
        gtk_im_context_get_preedit_string (context_scim->slave, str, attrs, cursor_pos);
        return;
    }

    // A preedit drawn elsewhere is not the widget's to draw too, which it
    // would whenever it lays its text out again.
    if (context_scim && context_scim->impl && context_scim->impl->is_on &&
        preedit_in_client (context_scim)) {
        String mbs = utf8_wcstombs (context_scim->impl->preedit_string);

        if (str) {
            if (mbs.length ())
                *str = g_strdup (mbs.c_str ());
            else
                *str = g_strdup ("");
        }

        // In characters of the UTF-8 string, which can be shorter than the
        // engine's: the conversion drops what is not a valid character.
        const glong mlen = g_utf8_strlen (mbs.c_str (), mbs.length ());

        if (cursor_pos) {
            *cursor_pos = CLAMP (context_scim->impl->preedit_caret, 0, (gint) mlen);
        }

        if (attrs) {
            *attrs = pango_attr_list_new ();

            if (mbs.length ()) {
                guint start_index, end_index;
                guint wlen = (guint) mlen;

                PangoAttribute *attr;
                AttributeList::const_iterator i;
                bool *attrs_flag = new bool [mbs.length ()];

                memset (attrs_flag, 0, mbs.length () * sizeof (bool));

                for (i = context_scim->impl->preedit_attrlist.begin ();
                     i != context_scim->impl->preedit_attrlist.end (); ++i) {
                    start_index = i->get_start ();
                    end_index = i->get_end ();

                    if (end_index <= wlen && start_index < end_index && i->get_type () != SCIM_ATTR_DECORATE_NONE) {
                        start_index = g_utf8_offset_to_pointer (mbs.c_str (), i->get_start ()) - mbs.c_str ();
                        end_index = g_utf8_offset_to_pointer (mbs.c_str (), i->get_end ()) - mbs.c_str ();

                        if (i->get_type () == SCIM_ATTR_DECORATE) {
                            if (i->get_value () == scim::SCIM_ATTR_DECORATE_UNDERLINE) {
                                attr = pango_attr_underline_new (PANGO_UNDERLINE_SINGLE);
                                attr->start_index = start_index;
                                attr->end_index = end_index;
                                pango_attr_list_insert (*attrs, attr);
                            } else if (i->get_value () == SCIM_ATTR_DECORATE_REVERSE) {
                                attr = pango_attr_foreground_new (rgba_to_pango (_normal_bg.red),
                                                 rgba_to_pango (_normal_bg.green),
                                                 rgba_to_pango (_normal_bg.blue));
                                attr->start_index = start_index;
                                attr->end_index = end_index;
                                pango_attr_list_insert (*attrs, attr);
   
                                attr = pango_attr_background_new (rgba_to_pango (_normal_text.red),
                                                 rgba_to_pango (_normal_text.green),
                                                 rgba_to_pango (_normal_text.blue));
                                attr->start_index = start_index;
                                attr->end_index = end_index;
                                pango_attr_list_insert (*attrs, attr);
                            } else if (i->get_value () == SCIM_ATTR_DECORATE_HIGHLIGHT) {
                                attr = pango_attr_foreground_new (rgba_to_pango (_active_text.red),
                                                 rgba_to_pango (_active_text.green),
                                                 rgba_to_pango (_active_text.blue));
                                attr->start_index = start_index;
                                attr->end_index = end_index;
                                pango_attr_list_insert (*attrs, attr);
   
                                attr = pango_attr_background_new (rgba_to_pango (_active_bg.red),
                                                 rgba_to_pango (_active_bg.green),
                                                 rgba_to_pango (_active_bg.blue));
                                attr->start_index = start_index;
                                attr->end_index = end_index;
                                pango_attr_list_insert (*attrs, attr);
                            }
                        } else if (i->get_type () == SCIM_ATTR_FOREGROUND) {
                            unsigned int color = i->get_value ();
   
                            attr = pango_attr_foreground_new (SCIM_RGB_COLOR_RED(color) * 256, SCIM_RGB_COLOR_GREEN(color) * 256, SCIM_RGB_COLOR_BLUE(color) * 256);
                            attr->start_index = start_index;
                            attr->end_index = end_index;
                            pango_attr_list_insert (*attrs, attr);
                        } else if (i->get_type () == SCIM_ATTR_BACKGROUND) {
                            unsigned int color = i->get_value ();
   
                            attr = pango_attr_background_new (SCIM_RGB_COLOR_RED(color) * 256, SCIM_RGB_COLOR_GREEN(color) * 256, SCIM_RGB_COLOR_BLUE(color) * 256);
                            attr->start_index = start_index;
                            attr->end_index = end_index;
                            pango_attr_list_insert (*attrs, attr);
                        }

                        // Record which character has attribute.
                        for (guint pos = start_index; pos < end_index; ++pos)
                            attrs_flag [pos] = 1;
                    }
                }

                // Add underline for all characters which don't have attribute.
                for (guint pos = 0; pos < mbs.length (); ++pos) {
                    if (!attrs_flag [pos]) {
                        guint begin_pos = pos;

                        // Empty body: the loop only advances pos to the end of
                        // the unattributed run.
                        while (pos < mbs.length () && !attrs_flag [pos])
                            ++pos;

                        attr = pango_attr_underline_new (PANGO_UNDERLINE_SINGLE);
                        attr->start_index = begin_pos;
                        attr->end_index = pos;
                        pango_attr_list_insert (*attrs, attr);
                    }
                }

                delete [] attrs_flag;
            }
        }
    } else {
        if (str)
            *str = g_strdup ("");

        if (cursor_pos)
            *cursor_pos = 0;

        if (attrs)
            *attrs = pango_attr_list_new ();
    }
}

// The key path that filter_keypress uses. Once a GtkKeySnoopFunc, hence the
// old name and the two arguments it no longer needs: the snooper was off
// unless a config key nobody sets turned it on, it could only install under
// gtk_main (), and filter_keypress called this directly regardless.
static gboolean
process_key_event (GdkEventKey *event)
{
    SCIM_DEBUG_FRONTEND(3) << "process_key_event...\n";

    gboolean ret = FALSE;

    if (_focused_ic && _focused_ic->impl && (event->type == GDK_KEY_PRESS || event->type == GDK_KEY_RELEASE) && !(event->send_event & SEND_EVENT_MASK)) {

        KeyEvent key = keyevent_gdk_to_scim (_focused_ic, *event);

        key.mask &= _valid_key_mask;

        key.layout = _keyboard_layout;

        _panel_client.prepare (_focused_ic->id);

        if (!filter_hotkeys (_focused_ic, key)) {
            // The engine can make the application move the focus, which
            // clears _focused_ic, so do not look at it again afterwards.
            const bool was_on = _focused_ic->impl->is_on;
            if (!was_on || !_focused_ic->impl->si->process_key_event (key)) {
                SCIM_DEBUG_FRONTEND(3) << "Failed to process: "
                                       << (!was_on ? "IC is off" : "IC doesn't process")
                                       << ".\n";
                ret = _fallback_instance->process_key_event (key);
            } else {
                ret = TRUE;
            }
        } else {
            ret = TRUE;
        }

        _panel_client.send ();

    } else {
        SCIM_DEBUG_FRONTEND(3) << "Key not handled: "
                               << ((!_focused_ic || !_focused_ic->impl) ? "Invalid focused ic" :
                                   ((event->send_event & SEND_EVENT_MASK) ? "send event is set" : "unknown"))
                               << "\n";
    }

    return ret;
}





/* Panel Slot functions */









static void
panel_slot_process_key_event (int context, const KeyEvent &key)
{
    GtkIMContextSCIM *ic = find_ic (context);
    SCIM_DEBUG_FRONTEND(1) << "panel_slot_process_key_event context=" << context << " key=" << key.get_key_string () << " ic=" << ic << "\n";
    if (ic && ic->impl) {
        _panel_client.prepare (ic->id);

        if (!filter_hotkeys (ic, key)) {
            if (!_focused_ic || !_focused_ic->impl->is_on ||
                !_focused_ic->impl->si->process_key_event (key)) {
                if (!_fallback_instance->process_key_event (key)) {
                    // Bypass to the client directly, send_event being set.
                    GdkEventKey gdkevent = keyevent_scim_to_gdk (ic, key);
                    gdk_event_put ((GdkEvent *)&gdkevent);
                }
            }
        }

        _panel_client.send ();
    }
}


static void
panel_slot_forward_key_event (int context, const KeyEvent &key)
{
    GtkIMContextSCIM *ic = find_ic (context);
    SCIM_DEBUG_FRONTEND(1) << "panel_slot_forward_key_event context=" << context << " key=" << key.get_key_string () << " ic=" << ic << "\n";
    if (ic && ic->impl) {
        // Bypass to the client directly, send_event being set.
        GdkEventKey gdkevent = keyevent_scim_to_gdk (ic, key);
        gdk_event_put ((GdkEvent *)&gdkevent);
    }
}





/* Panel Requestion functions. */
 void
panel_req_update_screen (GtkIMContextSCIM *ic)
{
    // GTK 3.22 gave a display exactly one screen and deprecated the numbering
    // with nothing to replace it, so there is only ever screen 0 to report.
    // Same answer as the GTK4 and Qt modules.
    if (ic->impl->client_window)
        _panel_client.update_screen (ic->id, 0);
}








#ifdef SCIM_HAS_KIMPANEL

// Connect the agent if this desktop wants kimpanel, and watch its fd. Watched
// whether or not a panel widget is there yet: that connection is how one
// appearing later is announced, and select_sink () acts on it.
#endif




#ifdef SCIM_HAS_CANDIDATES
// The lookup table is drawn in-process with a GtkPopover (works on both X11
// and native Wayland: the toolkit/compositor positions it, so no global
// coordinates are needed). The Cairo renderer draws into the popover's
// GtkDrawingArea; clicks are hit-tested and routed back to the engine.

// The widget a context's client window belongs to, or null when nothing owns
// that window. Chromium creates its GdkWindow itself and attaches no widget, so
// this is the test for "the popover has nothing to hang off".
static GtkWidget *
ic_widget (GtkIMContextSCIM *ic)
{
    if (!ic || !ic->impl || !ic->impl->client_window)
        return 0;

    GtkWidget *widget = 0;
    gdk_window_get_user_data (ic->impl->client_window, (gpointer *) &widget);
    return widget;
}

#ifdef SCIM_HAS_CANDIDATES_X11
static gboolean
candidates_x11_iochannel_handler (GIOChannel *, GIOCondition, gpointer)
{
    _candidates_x11.process_events ();
    return TRUE;
}

// Open the standalone window the first time one is wanted. A failure is
// remembered rather than retried on every focus change; the caller then keeps
// the popover, which is no worse than what it had.
static bool
candidates_x11_ensure ()
{
    if (_candidates_x11.is_open ())
        return true;
    if (_candidates_x11_unavailable)
        return false;

    GdkDisplay *display = gdk_display_get_default ();

    // Only meaningful on X11: this draws its own toplevel at an absolute screen
    // position, which a Wayland client is never told and cannot ask for.
    if (!display || !GDK_IS_X11_DISPLAY (display)) {
        _candidates_x11_unavailable = true;
        return false;
    }

    String display_name;
    const char *p = gdk_display_get_name (display);
    if (p) display_name = String (p);

    if (!_candidates_x11.open (display_name)) {
        _candidates_x11_unavailable = true;
        return false;
    }

    if (!_config.null ()) {
        candidates_sync_dark_hint ();
        _candidates_x11.ui ().set_theme (scim_candidates_theme_from_config (_config));
    }

    int fd = _candidates_x11.connection_number ();
    if (fd >= 0) {
        _candidates_x11_iochannel = g_io_channel_unix_new (fd);
        _candidates_x11_source =
            g_io_add_watch (_candidates_x11_iochannel, G_IO_IN,
                            candidates_x11_iochannel_handler, 0);
    }

    return true;
}
#endif

static void
candidates_route_click (CandidatesUI::HitType hit, int idx)
{
    if (hit == CandidatesUI::HIT_CANDIDATE && idx >= 0)
        sink_select_candidate (idx);
    else if (hit == CandidatesUI::HIT_PREV_PAGE)
        sink_page_up ();
    else if (hit == CandidatesUI::HIT_NEXT_PAGE)
        sink_page_down ();
}

static gboolean
candidates_draw_cb (GtkWidget *, cairo_t *cr, gpointer)
{
    _candidates_ui.draw (cr);
    return FALSE;
}

static gboolean
candidates_button_cb (GtkWidget *, GdkEventButton *ev, gpointer)
{
    int idx = -1;
    CandidatesUI::HitType hit = _candidates_ui.hit_test ((int) ev->x, (int) ev->y, idx);
    candidates_route_click (hit, idx);
    return TRUE;
}

// The wheel pages the list, as it does in the standalone X11 and Wayland
// candidate windows. Without it an application using this module has no way to
// page with the mouse at all, only the engine's own keys.
static gboolean
candidates_scroll_cb (GtkWidget *, GdkEventScroll *ev, gpointer)
{
    switch (ev->direction) {
    case GDK_SCROLL_UP:
        sink_page_up ();
        return TRUE;
    case GDK_SCROLL_DOWN:
        sink_page_down ();
        return TRUE;
    case GDK_SCROLL_SMOOTH: {
        // A touchpad reports fractions of a step, so paging on any delta at all
        // would send one swipe through a dozen pages. Accumulate instead and
        // page per whole step, which is what GTK4's DISCRETE scroll controller
        // does for the module there. The remainder is kept, so a slow drag still
        // pages once it has added up to a step.
        gdouble dx = 0.0, dy = 0.0;

        // The gesture is over: what did not add up to a step never will.
        if (gdk_event_is_scroll_stop_event ((GdkEvent *) ev)) {
            _candidates_scroll_accum = 0.0;
            return FALSE;
        }

        if (!gdk_event_get_scroll_deltas ((GdkEvent *) ev, &dx, &dy))
            return FALSE;

        // No vertical movement -- the horizontal part of a diagonal swipe.
        // Ignore it without discarding what is accumulated, or a touchpad that
        // never delivers a whole step in one straight run would stop paging.
        if (dy == 0.0)
            return FALSE;

        gdouble &accum = _candidates_scroll_accum;

        // Reversing direction abandons what was accumulated the other way, or
        // the first step back would come early.
        if ((dy < 0.0) != (accum < 0.0))
            accum = 0.0;
        accum += dy;

        // Whole steps now, sub-step remainder carried. Bounded like the gtk4
        // module and the wayland window: a fling can add up to a great many,
        // and each page is a round trip to the engine. Past the cap the rest is
        // dropped rather than kept, or the overshoot would dribble out over the
        // events that follow.
        const int max_steps = 5;
        int steps = (int) accum;
        accum -= steps;

        if (steps >  max_steps) { steps =  max_steps; accum = 0.0; }
        if (steps < -max_steps) { steps = -max_steps; accum = 0.0; }

        for (int i = steps; i < 0; ++ i) sink_page_up ();
        for (int i = 0; i < steps; ++ i) sink_page_down ();

        return steps ? TRUE : FALSE;
    }
    default:
        return FALSE;
    }
}

static bool
candidates_ensure (GtkWidget *relative_to)
{
    if (!relative_to)
        return false;
    if (!_candidates_popover) {
        _candidates_popover = gtk_popover_new (relative_to);
        g_object_ref_sink (_candidates_popover);
        gtk_popover_set_modal (GTK_POPOVER (_candidates_popover), FALSE);
        _candidates_area = gtk_drawing_area_new ();
        gtk_widget_add_events (_candidates_area,
                               GDK_BUTTON_PRESS_MASK | GDK_SCROLL_MASK |
                               GDK_SMOOTH_SCROLL_MASK);
        g_signal_connect (_candidates_area, "draw",
                          G_CALLBACK (candidates_draw_cb), 0);
        g_signal_connect (_candidates_area, "button-press-event",
                          G_CALLBACK (candidates_button_cb), 0);
        g_signal_connect (_candidates_area, "scroll-event",
                          G_CALLBACK (candidates_scroll_cb), 0);
        gtk_container_add (GTK_CONTAINER (_candidates_popover), _candidates_area);
        gtk_widget_set_visible (_candidates_area, TRUE);
        if (!_config.null ()) {
            candidates_sync_dark_hint ();
            _candidates_ui.set_theme (scim_candidates_theme_from_config (_config));
        }
    } else {
        gtk_popover_set_relative_to (GTK_POPOVER (_candidates_popover), relative_to);
    }
    return true;
}

static void
candidates_resize ()
{
    if (!_candidates_area)
        return;
    int w = 0, h = 0;
    _candidates_ui.measure (w, h);
    if (w > 0 && h > 0)
        gtk_widget_set_size_request (_candidates_area, w, h);
    gtk_widget_queue_draw (_candidates_area);
}

// Re-evaluate the popover after anything that can empty it. A popover whose
// sections have all gone has to come down: resizing it to nothing leaves an
// empty frame on screen, which is what stayed behind after a tab switch or
// after backspacing the preedit away.
static void
candidates_refresh ()
{
    if (_candidates_ui.is_visible ())
        candidates_resize ();
    else
        candidates_hide ();
}

static void
candidates_show (GtkIMContextSCIM *ic)
{
    if (!ic || !ic->impl || !ic->impl->client_window)
        return;
    GtkWidget *widget = ic_widget (ic);
    // Nothing to show: make sure we are down rather than popping up an empty
    // frame, which is what happened when a section was cleared while hidden.
    if (!_candidates_ui.is_visible ()) {
        candidates_hide ();
        return;
    }

    if (!candidates_ensure (widget))
        return;
    // Ask for the bottom edge so the top of the candidates lands under the
    // caret rather than over the preedit the application draws on that line.
    //
    // A popover centers itself on the rectangle it points at, so pointing at
    // the caret alone would center the list on the caret and grow it in both
    // directions as candidates are added. Widening the rectangle to the panel's
    // own width puts its center half a panel to the right of the caret, which
    // is where the centered popover has to sit for its left edge to line up with
    // the caret and stay there however many candidates appear.
    int panel_w = 0, panel_h = 0;
    _candidates_ui.measure (panel_w, panel_h);

    // pointing_to is relative to the widget, and the caret was given relative
    // to the client window, which can sit inside it: a GtkEntry's text area is
    // inset by its padding, and the candidates came out that far up and left.
    int cx = ic->impl->cand_x, cy = ic->impl->cand_y;
    GdkWindow *top = gtk_widget_get_window (widget);
    for (GdkWindow *w = ic->impl->client_window; w && w != top; w = gdk_window_get_parent (w)) {
        double px = 0, py = 0;
        gdk_window_coords_to_parent (w, cx, cy, &px, &py);
        cx = (int) px;
        cy = (int) py;
    }
    if (!gtk_widget_get_has_window (widget)) {
        GtkAllocation alloc;
        gtk_widget_get_allocation (widget, &alloc);
        cx -= alloc.x;
        cy -= alloc.y;
    }

    GdkRectangle rect = { cx, cy,
                          panel_w > 0 ? panel_w : 1,
                          ic->impl->cand_h > 0 ? ic->impl->cand_h : 1 };
    gtk_popover_set_position (GTK_POPOVER (_candidates_popover), GTK_POS_BOTTOM);
    gtk_popover_set_pointing_to (GTK_POPOVER (_candidates_popover), &rect);
    candidates_resize ();
    gtk_popover_popup (GTK_POPOVER (_candidates_popover));
}

static void
candidates_hide ()
{
    // Drop a partial step with the list it belonged to.
    _candidates_scroll_accum = 0.0;

    if (_candidates_popover)
        gtk_popover_popdown (GTK_POPOVER (_candidates_popover));
}

/* ------------------------------------------------------------------ */
/* The popover as a CandidatesSink                                     */
/*                                                                     */
/* State goes into the shared renderer and the popover follows, exactly */
/* as the slots used to do inline. It reads _focused_ic itself: the     */
/* interface carries no context, and that is the context every caller   */
/* here was already using.                                             */
/* ------------------------------------------------------------------ */

class PopoverSink : public CandidatesSink
{
public:
    void enable (bool enabled) override
    {
        if (enabled)
            return;
        _candidates_ui.hide_preedit_string ();
        _candidates_ui.hide_aux_string ();
        _candidates_ui.hide_lookup_table ();
        candidates_hide ();
    }

    void update_preedit_string (const WideString &str,
                                const AttributeList &attrs) override
    { _candidates_ui.update_preedit_string (str, attrs); candidates_refresh (); }

    void update_preedit_caret (int caret) override
    { _candidates_ui.update_preedit_caret (caret); candidates_refresh (); }

    void show_preedit_string (bool visible) override
    {
        if (visible) { _candidates_ui.show_preedit_string (); candidates_show (_focused_ic); }
        else         { _candidates_ui.hide_preedit_string (); candidates_refresh (); }
    }

    void update_aux_string (const WideString &str,
                            const AttributeList &attrs) override
    { _candidates_ui.update_aux_string (str, attrs); candidates_refresh (); }

    void show_aux_string (bool visible) override
    {
        if (visible) { _candidates_ui.show_aux_string (); candidates_show (_focused_ic); }
        else         { _candidates_ui.hide_aux_string (); candidates_refresh (); }
    }

    void update_lookup_table (const LookupTable &table) override
    { _candidates_ui.update_lookup_table (table); candidates_refresh (); }

    void show_lookup_table (bool visible) override
    {
        if (visible) { _candidates_ui.show_lookup_table (); candidates_show (_focused_ic); }
        else         { _candidates_ui.hide_lookup_table (); candidates_refresh (); }
    }

    /** @brief Nothing to do: the popover anchors itself to the text widget. */
    void update_spot_location (int x, int y) override { (void) x; (void) y; }

    // The popover handles its own pointer events and calls the same handlers
    // directly (see candidates_route_click), so there is nothing to connect.
    void signal_connect_select_candidate (IntSlot) override { }
    void signal_connect_page_up (VoidSlot) override { }
    void signal_connect_page_down (VoidSlot) override { }
};

static PopoverSink _popover_sink;

 void
candidates_finalize ()
{
    if (_candidates_popover) {
        g_object_unref (_candidates_popover);
        _candidates_popover = 0;
        _candidates_area = 0;
    }
#ifdef SCIM_HAS_CANDIDATES_X11
    if (_candidates_x11_iochannel) {
        g_source_remove (_candidates_x11_source);
        g_io_channel_unref (_candidates_x11_iochannel);
        _candidates_x11_iochannel = 0;
        _candidates_x11_source = 0;
    }
    _candidates_x11.close ();
#endif
}
#endif // SCIM_HAS_CANDIDATES

#ifdef SCIM_HAS_CANDIDATES_SINK
/* ------------------------------------------------------------------ */
/* Candidate UI actions -> the focused engine                          */
/*                                                                     */
/* Shared by the popover's own pointer handling and by kimpanel, which  */
/* reports the same things over D-Bus. Nothing here touches a renderer, */
/* so it belongs to whichever sink was built.                           */
/* ------------------------------------------------------------------ */





// Choose between kimpanel and the popover from what is available now, handing
// over if that changed. Called at startup and whenever a Plasma panel widget
// appears or goes away.
 void
select_sink ()
{
    CandidatesSink *want = 0;

#ifdef SCIM_HAS_KIMPANEL
    if (_kimpanel.is_connected () && _kimpanel.panel_present ())
        want = &_kimpanel;
#endif
#ifdef SCIM_HAS_CANDIDATES_X11
    // A popover has to hang off a widget. When the focused client has none,
    // draw a window of our own instead -- otherwise there is nowhere to put the
    // candidates and none appear at all.
    if (!want && _focused_ic && !ic_widget (_focused_ic) && candidates_x11_ensure ())
        want = &_candidates_x11;
#endif
#ifdef SCIM_HAS_CANDIDATES
    if (!want)
        want = &_popover_sink;
#endif

    if (want == _sink)
        return;

    // Empty the outgoing one, or it leaves a candidate window behind for good.
    if (_sink) {
        _sink->show_preedit_string (false);
        _sink->show_aux_string (false);
        _sink->show_lookup_table (false);
        _sink->remove_engine_property ();
        _sink->enable (false);
    }

    _sink = want;

    // Nothing left to draw with: a kimpanel-only build whose panel widget went
    // away has no renderer of its own to fall back to.
    if (!_sink)
        return;

    _sink->signal_connect_select_candidate (
        [] (int idx) { sink_select_candidate (idx); });
    _sink->signal_connect_page_up ([] () { sink_page_up (); });
    _sink->signal_connect_page_down ([] () { sink_page_down (); });
    _sink->signal_connect_move_preedit_caret (
        [] (int pos) { sink_move_preedit_caret (pos); });

    // Hand over the caret position we already know. Anything drawing its own
    // window places itself from that, and update_spot_location () will not fire
    // again until the caret moves.
    if (_focused_ic && _focused_ic->impl && _focused_ic->impl->spot_absolute)
        _sink->update_spot_location (_focused_ic->impl->cursor_x,
                                     _focused_ic->impl->cursor_y);

    // Nothing in flight is replayed: no copy of the aux string or lookup table
    // is kept, and this happens when a panel widget is added or removed rather
    // than mid-composition. The next update fills the new one in.
    if (_focused_ic && _focused_ic->impl && _focused_ic->impl->is_on)
        _sink->enable (true);
}
#endif // SCIM_HAS_CANDIDATES_SINK



// Whether the preedit should be handed to the application at all: the user has
// to want it there (/FrontEnd/OnTheSpot) and the client has to be able to host
// it (what the toolkit reports through set_use_preedit ()). Either reason alone
// sends us to the local candidate window instead.


// The X display behind the client, or 0 when it is not on X11.
//
// GTK3's GDK_WINDOW_XDISPLAY () does not check the backend: on Wayland it
// reads an X11 field out of a Wayland display and hands back garbage, which
// crashed native Wayland clients inside Xlib on their first key. Ask first.
#ifdef SCIM_GTK3_USE_X11
static Display *
x11_display_for (const GtkIMContextSCIM *ic)
{
    GdkDisplay *display = (ic && ic->impl && ic->impl->client_window)
                          ? gdk_window_get_display (ic->impl->client_window)
                          : gdk_display_get_default ();

    if (!display || !GDK_IS_X11_DISPLAY (display))
        return 0;

    return GDK_DISPLAY_XDISPLAY (display);
}
#endif

// GDK's own modifier state, for a display that is not X11. GDK resolves the
// virtual modifiers itself there, so read those rather than raw Mod bits.
static uint16
gdk_state_to_scim_mask (const GtkIMContextSCIM *ic, guint state)
{
    uint16 mask = 0;

    if (state & GDK_SHIFT_MASK)   mask |= SCIM_KEY_ShiftMask;
    if (state & GDK_LOCK_MASK)    mask |= SCIM_KEY_CapsLockMask;
    if (state & GDK_CONTROL_MASK) mask |= SCIM_KEY_ControlMask;
    if (state & GDK_MOD1_MASK)    mask |= SCIM_KEY_AltMask;
    if (state & GDK_META_MASK)    mask |= SCIM_KEY_MetaMask;
    if (state & GDK_SUPER_MASK)   mask |= SCIM_KEY_SuperMask;
    if (state & GDK_HYPER_MASK)   mask |= SCIM_KEY_HyperMask;

    GdkDisplay *display = (ic && ic->impl && ic->impl->client_window)
                          ? gdk_window_get_display (ic->impl->client_window)
                          : gdk_display_get_default ();
    if (display && gdk_keymap_get_num_lock_state (gdk_keymap_get_for_display (display)))
        mask |= SCIM_KEY_NumLockMask;

    return mask;
}

static guint
scim_mask_to_gdk_state (uint16 mask)
{
    guint state = 0;

    if (mask & SCIM_KEY_ShiftMask)    state |= GDK_SHIFT_MASK;
    if (mask & SCIM_KEY_CapsLockMask) state |= GDK_LOCK_MASK;
    if (mask & SCIM_KEY_ControlMask)  state |= GDK_CONTROL_MASK;
    if (mask & SCIM_KEY_AltMask)      state |= GDK_MOD1_MASK;
    if (mask & SCIM_KEY_MetaMask)     state |= GDK_META_MASK;
    if (mask & SCIM_KEY_SuperMask)    state |= GDK_SUPER_MASK;
    if (mask & SCIM_KEY_HyperMask)    state |= GDK_HYPER_MASK;

    return state;
}

static KeyEvent
keyevent_gdk_to_scim (const GtkIMContextSCIM *ic, const GdkEventKey &gdkevent)
{
    KeyEvent key;

    // Use Key Symbole provided by gtk.
    key.code = gdkevent.keyval;

#ifdef SCIM_GTK3_USE_X11
    if (Display *display = x11_display_for (ic)) {
        key.mask = scim_x11_keymask_x11_to_scim (display, gdkevent.state);

        // Special treatment for two backslash keys on jp106 keyboard.
        if (key.code == SCIM_KEY_backslash) {
            int keysym_size = 0;
            KeySym *keysyms = XGetKeyboardMapping (display, gdkevent.hardware_keycode, 1, &keysym_size);
            if (keysyms != NULL) {
                if (keysyms[0] == XK_backslash &&
                    (keysym_size > 1 && keysyms[1] == XK_underscore))
                    key.mask |= SCIM_KEY_QuirkKanaRoMask;
                XFree (keysyms);
            }
        }
    } else
#endif
        key.mask = gdk_state_to_scim_mask (ic, gdkevent.state);

    if (gdkevent.type == GDK_KEY_RELEASE) key.mask |= SCIM_KEY_ReleaseMask;

    return key;
}

static GdkKeymap *
get_gdk_keymap (GdkWindow *window)
{
    GdkKeymap *keymap;

    if (window)
        keymap = gdk_keymap_get_for_display (gdk_window_get_display (window));
    else
        // What gdk_keymap_get_default () did before 3.22 deprecated it, spelled
        // the same way as the branch above.
        keymap = gdk_keymap_get_for_display (gdk_display_get_default ());

    return keymap;
}

static guint32
get_time (void)
{
    int tint;
    struct timeval tv;
    struct timezone tz;           /* is not used since ages */
    gettimeofday (&tv, &tz); 
    tint = (int) tv.tv_sec * 1000;
    tint = tint / 1000 * 1000; 
    tint = tint + tv.tv_usec / 1000;
    return ((guint32) tint);
}

static GdkEventKey
keyevent_scim_to_gdk (const GtkIMContextSCIM *ic,
                      const KeyEvent   &scimkey)
{
    GdkEventKey gdkevent;

#ifdef SCIM_GTK3_USE_X11
    if (Display *display = x11_display_for (ic))
        gdkevent.state = scim_x11_keymask_scim_to_x11 (display, scimkey.mask);
    else
#endif
        gdkevent.state = scim_mask_to_gdk_state (scimkey.mask);

    if (scimkey.is_key_release ()) gdkevent.state |= GDK_RELEASE_MASK;

    gdkevent.type = (scimkey.is_key_release () ? GDK_KEY_RELEASE : GDK_KEY_PRESS);
    gdkevent.window = ((ic && ic->impl) ? ic->impl->client_window : 0);
    gdkevent.send_event |= SEND_EVENT_MASK;
    gdkevent.time = get_time ();
    gdkevent.keyval = scimkey.code;
    gdkevent.length = 0;
    gdkevent.string = 0;

    GdkKeymap *keymap = get_gdk_keymap (gdkevent.window);

    GdkKeymapKey *keys   = 0;   // left unset for keyval 0
    gint          n_keys = 0;

    if (gdk_keymap_get_entries_for_keyval (keymap, gdkevent.keyval, &keys, &n_keys)) {
        gdkevent.hardware_keycode = keys [0].keycode;
        gdkevent.group = keys [0].group;
    } else {
        gdkevent.hardware_keycode = 0;
        gdkevent.group = 0;
    }

    if (keys) g_free (keys);

    return gdkevent;
}


static void
initialize (void)
{
    std::vector<String>     config_list;
    std::vector<String>     engine_list;
    std::vector<String>     load_engine_list;

    std::vector<String>     debug_mask_list;
    int                     debug_verbose = 0;

    size_t                  i;

    bool                    manual = false;

    bool                    socket = true;

    String                  config_module_name;

    // Get debug info
    {
        char *str;

        str = getenv ("GTK_IM_SCIM_DEBUG_VERBOSE");

        if (str != NULL)
            debug_verbose = atoi (str);

        DebugOutput::set_verbose_level (debug_verbose);

        str = getenv ("GTK_IM_SCIM_DEBUG_MASK");

        if (str != NULL) {
            scim_split_string_list (debug_mask_list, String (str), ',');
    		if (debug_mask_list.size ()) {
                DebugOutput::disable_debug (SCIM_DEBUG_AllMask);
		    	for (i=0; i<debug_mask_list.size (); i++)
			    	DebugOutput::enable_debug_by_name (debug_mask_list [i]);
    		}
        }
    }

    SCIM_DEBUG_FRONTEND(1) << "Initializing GTK SCIM IMModule...\n";

    // Get system language.
    _language = scim_get_locale_language (scim_get_current_locale ());

    //get modules list
    scim_get_imengine_module_list (engine_list);
    scim_get_config_module_list (config_list);

    if (std::find (engine_list.begin (), engine_list.end (), "socket") == engine_list.end () ||
        std::find (config_list.begin (), config_list.end (), "socket") == config_list.end ())
        socket = false;

    //Use simple config module as default if available.
    if (config_list.size ()) {
        config_module_name = scim_global_config_read (SCIM_GLOBAL_CONFIG_DEFAULT_CONFIG_MODULE, String ("simple"));
        if (std::find (config_list.begin (), config_list.end (), config_module_name) == config_list.end ())
            config_module_name = config_list [0];
    } else {
        config_module_name = "dummy";
    }

    const char *engine_list_str = getenv ("GTK_IM_SCIM_IMENGINE_MODULES");
    if (engine_list_str != NULL) {
        std::vector <String> spec_engine_list;
        scim_split_string_list (spec_engine_list, engine_list_str, ',');

        load_engine_list.clear ();

        for (size_t i = 0; i < spec_engine_list.size (); ++i)
            if (std::find (engine_list.begin (), engine_list.end (), spec_engine_list [i]) != engine_list.end ())
                load_engine_list.push_back (spec_engine_list [i]);

        manual = true;
    }

    // If you try to use the socket feature manually,
    // then let you do it by yourself.
    if (config_module_name == "socket" ||
        std::find (load_engine_list.begin (), load_engine_list.end (), "socket") != load_engine_list.end ())
        socket = false;

    // Try to start a SCIM SocketFrontEnd process if necessary.
    if (scim_get_default_socket_frontend_address () != scim_get_default_socket_imengine_address () &&
        scim_get_default_socket_frontend_address () != scim_get_default_socket_config_address ())
        socket = false;

    if (socket) {
        // If no Socket FrontEnd is running, then launch one.
        // And set manual to false.
        if (!check_socket_frontend ()) {
            std::cerr << "Launching a SCIM daemon with Socket FrontEnd...\n";
            char *new_argv [] = { const_cast<char*> ("--no-stay"), 0 };
            scim_launch (true,
                         config_module_name,
                         (load_engine_list.size () ? scim_combine_string_list (load_engine_list, ',') : "all"),
                         "socket",
                         new_argv);
            manual = false;
        }

        // If there is one Socket FrontEnd running and it's not manual mode,
        // then just use this Socket Frontend.
        if (!manual) {
            for (int i = 0; i < 100; ++i) {
                if (check_socket_frontend ()) {
                    config_module_name = "socket";
                    load_engine_list.clear ();
                    load_engine_list.push_back ("socket");
                    break;
                }
                scim_usleep (100000);
            }
        }
    }

    if (config_module_name != "dummy") {
        //load config module
        SCIM_DEBUG_FRONTEND(1) << "Loading Config module: " << config_module_name << "...\n";
        _config_module = new ConfigModule (config_module_name);

        //create config instance
        if (_config_module != NULL && _config_module->valid ())
            _config = _config_module->create_config ();
    }

    if (_config.null ()) {
        SCIM_DEBUG_FRONTEND(1) << "Config module cannot be loaded, using dummy Config.\n";

        if (_config_module) delete _config_module;
        _config_module = NULL;

        _config = new DummyConfig ();
        config_module_name = "dummy";
    }

    // Init colors.
    gdk_rgba_parse (&_normal_bg, "gray92");
    gdk_rgba_parse (&_normal_text, "black");
    gdk_rgba_parse (&_active_bg, "light blue");
    gdk_rgba_parse (&_active_text, "black");

    reload_config_callback (_config); 
    _config->signal_connect_reload (slot (reload_config_callback));

    // create backend
    _backend = new CommonBackEnd (_config, load_engine_list.size () ? load_engine_list : engine_list);

    if (_backend.null ()) {
        fprintf (stderr, "GTK IM Module SCIM: Cannot create BackEnd Object!\n");
    } else {
        _fallback_factory = _backend->get_factory (SCIM_COMPOSE_KEY_FACTORY_UUID);
    }

    if (_fallback_factory.null ()) _fallback_factory = new DummyIMEngineFactory ();

    _fallback_instance = _fallback_factory->create_instance (String ("UTF-8"), 0);
    _fallback_instance->signal_connect_commit_string (slot (fallback_commit_string_cb));

    // Attach Panel Client signal.
    _panel_client.signal_connect_reload_config                 (slot (panel_slot_reload_config));
    _panel_client.signal_connect_exit                          (slot (panel_slot_exit));
    _panel_client.signal_connect_lookup_table_page_up          (slot (panel_slot_lookup_table_page_up));
    _panel_client.signal_connect_lookup_table_page_down        (slot (panel_slot_lookup_table_page_down));
    _panel_client.signal_connect_trigger_property              (slot (panel_slot_trigger_property));
    _panel_client.signal_connect_process_helper_event          (slot (panel_slot_process_helper_event));
    _panel_client.signal_connect_move_preedit_caret            (slot (panel_slot_move_preedit_caret));
    _panel_client.signal_connect_select_candidate              (slot (panel_slot_select_candidate));
    _panel_client.signal_connect_process_key_event             (slot (panel_slot_process_key_event));
    _panel_client.signal_connect_commit_string                 (slot (panel_slot_commit_string));
    _panel_client.signal_connect_forward_key_event             (slot (panel_slot_forward_key_event));
    _panel_client.signal_connect_request_help                  (slot (panel_slot_request_help));
    _panel_client.signal_connect_request_factory_menu          (slot (panel_slot_request_factory_menu));
    _panel_client.signal_connect_change_factory                (slot (panel_slot_change_factory));

    panel_initialize ();

#ifdef SCIM_HAS_KIMPANEL
    kimpanel_initialize ();
#endif
#ifdef SCIM_HAS_CANDIDATES_SINK
    select_sink ();
#endif
}






// Implementation of slot functions
 void
slot_show_preedit_string (IMEngineInstanceBase *si)
{
    SCIM_DEBUG_FRONTEND(1) << "slot_show_preedit_string...\n";

    GtkIMContextSCIM *ic = static_cast<GtkIMContextSCIM *> (si->get_frontend_data ());

    if (ic && ic->impl && _focused_ic == ic) {
        if (preedit_in_client (ic)) {
            if (!ic->impl->preedit_started) {
                g_signal_emit_by_name(_focused_ic, "preedit-start");
                ic->impl->preedit_started = true;
            }
            if (ic->impl->preedit_string.length ())
                g_signal_emit_by_name(_focused_ic, "preedit-changed");
        }
#ifdef SCIM_HAS_CANDIDATES_SINK
        else {
            // The client cannot draw preedit inline, so the in-process
            // renderer does it (matching the x11 frontend).
            if (_sink) _sink->show_preedit_string (true);
        }
#endif
    }
}

 void 
slot_show_aux_string (IMEngineInstanceBase *si)
{
    SCIM_DEBUG_FRONTEND(1) << "slot_show_aux_string...\n";

    GtkIMContextSCIM *ic = static_cast<GtkIMContextSCIM *> (si->get_frontend_data ());

    if (ic && ic->impl && _focused_ic == ic) {
#ifdef SCIM_HAS_CANDIDATES_SINK
        // There is no client-side path for the aux string; the renderer is the
        // only place it can appear.
        if (_sink) _sink->show_aux_string (true);
#endif
    }
}

 void 
slot_show_lookup_table (IMEngineInstanceBase *si)
{
    SCIM_DEBUG_FRONTEND(1) << "slot_show_lookup_table...\n";

    GtkIMContextSCIM *ic = static_cast<GtkIMContextSCIM *> (si->get_frontend_data ());

    if (ic && ic->impl && _focused_ic == ic) {
#ifdef SCIM_HAS_CANDIDATES_SINK
        // Without this the renderer keeps its table section hidden, so the
        // popover measures to nothing and comes up empty.
        if (_sink) _sink->show_lookup_table (true);
#endif
    }
}

 void
slot_hide_preedit_string (IMEngineInstanceBase *si)
{
    SCIM_DEBUG_FRONTEND(1) << "slot_hide_preedit_string...\n";

    GtkIMContextSCIM *ic = static_cast<GtkIMContextSCIM *> (si->get_frontend_data ());

    if (ic && ic->impl && _focused_ic == ic) {
        bool emit=false;
        if (ic->impl->preedit_string.length ()) {
            ic->impl->preedit_string = WideString ();
            ic->impl->preedit_caret = 0;
            ic->impl->preedit_attrlist.clear ();
            emit = true;
        }
        if (preedit_in_client (ic)) {
            if (emit) g_signal_emit_by_name(ic, "preedit-changed");
            if (ic->impl->preedit_started) {
                g_signal_emit_by_name(ic, "preedit-end");
                ic->impl->preedit_started = false;
            }
        }
#ifdef SCIM_HAS_CANDIDATES_SINK
        else {
            if (_sink) _sink->show_preedit_string (false);
        }
#endif
    }
}

 void 
slot_hide_aux_string (IMEngineInstanceBase *si)
{
    SCIM_DEBUG_FRONTEND(1) << "slot_hide_aux_string...\n";

    GtkIMContextSCIM *ic = static_cast<GtkIMContextSCIM *> (si->get_frontend_data ());

    if (ic && ic->impl && _focused_ic == ic) {
#ifdef SCIM_HAS_CANDIDATES_SINK
        if (_sink) _sink->show_aux_string (false);
#endif
    }
}

 void 
slot_hide_lookup_table (IMEngineInstanceBase *si)
{
    SCIM_DEBUG_FRONTEND(1) << "slot_hide_lookup_table...\n";

    GtkIMContextSCIM *ic = static_cast<GtkIMContextSCIM *> (si->get_frontend_data ());

    if (ic && ic->impl && _focused_ic == ic) {
#ifdef SCIM_HAS_CANDIDATES_SINK
        if (_sink) _sink->show_lookup_table (false);
#endif
    }
}

 void
slot_update_preedit_caret (IMEngineInstanceBase *si, int caret)
{
    SCIM_DEBUG_FRONTEND(1) << "slot_update_preedit_caret...\n";

    GtkIMContextSCIM *ic = static_cast<GtkIMContextSCIM *> (si->get_frontend_data ());

    if (ic && ic->impl && _focused_ic == ic && ic->impl->preedit_caret != caret) {
        ic->impl->preedit_caret = caret;
        if (preedit_in_client (ic)) {
            if (!ic->impl->preedit_started) {
                g_signal_emit_by_name(_focused_ic, "preedit-start");
                ic->impl->preedit_started = true;
            }
            g_signal_emit_by_name(ic, "preedit-changed");
        }
#ifdef SCIM_HAS_CANDIDATES_SINK
        else {
            if (_sink) _sink->update_preedit_caret (caret);
        }
#endif
    }
}

 void 
slot_update_preedit_string (IMEngineInstanceBase *si,
                            const WideString & str,
                            const AttributeList & attrs)
{
    SCIM_DEBUG_FRONTEND(1) << "slot_update_preedit_string...\n";

    GtkIMContextSCIM *ic = static_cast<GtkIMContextSCIM *> (si->get_frontend_data ());

    if (ic && ic->impl && _focused_ic == ic && (ic->impl->preedit_string != str || str.length ())) {
        ic->impl->preedit_string   = str;
        ic->impl->preedit_attrlist = attrs;
        if (preedit_in_client (ic)) {
            if (!ic->impl->preedit_started) {
                g_signal_emit_by_name(_focused_ic, "preedit-start");
                ic->impl->preedit_started = true;
            }
            ic->impl->preedit_caret    = str.length ();
            ic->impl->preedit_updating = true;
            g_signal_emit_by_name(ic, "preedit-changed");
            ic->impl->preedit_updating = false;
        }
#ifdef SCIM_HAS_CANDIDATES_SINK
        else {
            if (_sink) _sink->update_preedit_string (str, attrs);
        }
#endif
    }
}

 void 
slot_update_aux_string (IMEngineInstanceBase *si,
                        const WideString & str,
                        const AttributeList & attrs)
{
    SCIM_DEBUG_FRONTEND(1) << "slot_update_aux_string...\n";

    GtkIMContextSCIM *ic = static_cast<GtkIMContextSCIM *> (si->get_frontend_data ());

    if (ic && ic->impl && _focused_ic == ic) {
#ifdef SCIM_HAS_CANDIDATES_SINK
        if (_sink) _sink->update_aux_string (str, attrs);
#endif
    }
}


 void 
slot_forward_key_event (IMEngineInstanceBase *si,
                        const KeyEvent & key)
{
    SCIM_DEBUG_FRONTEND(1) << "slot_forward_key_event...\n";

    GtkIMContextSCIM *ic = static_cast<GtkIMContextSCIM *> (si->get_frontend_data ());

    if (ic && _focused_ic == ic) {
        GdkEventKey gdkevent = keyevent_scim_to_gdk (ic, key);
        if (!_fallback_instance->process_key_event (key) &&
            !gtk_im_context_filter_keypress (GTK_IM_CONTEXT (ic->slave), &gdkevent)) {

            // Queued rather than emitted straight at the focused widget: only
            // the key snooper ever knew which widget that was, and it is gone.
            gdk_event_put ((GdkEvent *) &gdkevent);
        }
    }
}

 void 
slot_update_lookup_table (IMEngineInstanceBase *si,
                          const LookupTable & table)
{
    SCIM_DEBUG_FRONTEND(1) << "slot_update_lookup_table...\n";

    GtkIMContextSCIM *ic = static_cast<GtkIMContextSCIM *> (si->get_frontend_data ());

    if (ic && ic->impl && _focused_ic == ic) {
#ifdef SCIM_HAS_CANDIDATES_SINK
        if (_sink) _sink->update_lookup_table (table);
#endif
    }
}



 void
slot_beep (IMEngineInstanceBase *si)
{
    SCIM_DEBUG_FRONTEND(1) << "slot_beep ...\n";

    GtkIMContextSCIM *ic = static_cast<GtkIMContextSCIM *> (si->get_frontend_data ());

    if (ic && ic->impl && _focused_ic == ic)
        gdk_display_beep (gdk_display_get_default ());
}




 bool
slot_get_surrounding_text (IMEngineInstanceBase *si,
                           WideString            &text,
                           int                   &cursor,
                           int                    maxlen_before,
                           int                    maxlen_after)
{
    SCIM_DEBUG_FRONTEND(1) << "slot_get_surrounding_text ...\n";

    GtkIMContextSCIM *ic = static_cast<GtkIMContextSCIM *> (si->get_frontend_data ());

    if (ic && ic->impl && _focused_ic == ic) {
        gchar *surrounding;
        gint   cursor_index;
        if (gtk_im_context_get_surrounding (GTK_IM_CONTEXT (_focused_ic), &surrounding, &cursor_index)) {
            SCIM_DEBUG_FRONTEND(2) << "Surrounding text: " << surrounding <<"\n";
            SCIM_DEBUG_FRONTEND(2) << "Cursor Index    : " << cursor_index <<"\n";
            WideString before (utf8_mbstowcs (String (surrounding, surrounding + cursor_index)));
            WideString after (utf8_mbstowcs (String (surrounding + cursor_index)));
            // The text is ours: the getter transfers it. Freed here rather than
            // at the end, since everything below works off the two copies above.
            g_free (surrounding);
            if (maxlen_before > 0 &&
                (WideString::size_type) maxlen_before < before.length ())
                before = WideString (before.begin () + (before.length () - maxlen_before), before.end ());
            else if (maxlen_before == 0) before = WideString ();
            if (maxlen_after > 0 &&
                (WideString::size_type) maxlen_after < after.length ())
                after = WideString (after.begin (), after.begin () + maxlen_after);
            else if (maxlen_after == 0) after = WideString ();
            text = before + after;
            cursor = before.length ();
            return true;
        }
    }
    return false;
}


static void
reload_config_callback (const ConfigPointer &config)
{
    SCIM_DEBUG_FRONTEND(1) << "reload_config_callback...\n";

    _frontend_hotkey_matcher.load_hotkeys (config);
    _imengine_hotkey_matcher.load_hotkeys (config);

    KeyEvent key;

    scim_string_to_key (key,
        config->read (String (SCIM_CONFIG_HOTKEYS_FRONTEND_VALID_KEY_MASK),
                      String ("Shift+Control+Alt+Lock")));

    _valid_key_mask = (key.mask > 0)?(key.mask):0xFFFF;
    _valid_key_mask |= SCIM_KEY_ReleaseMask;
    // Special treatment for two backslash keys on jp106 keyboard.
    _valid_key_mask |= SCIM_KEY_QuirkKanaRoMask;

    _on_the_spot = config->read (String (SCIM_CONFIG_FRONTEND_ON_THE_SPOT), _on_the_spot);
    _shared_input_method = config->read (String (SCIM_CONFIG_FRONTEND_SHARED_INPUT_METHOD), _shared_input_method);

    // Get keyboard layout setting
    // Flush the global config first, in order to load the new configs from disk.
    scim_global_config_flush ();

    _keyboard_layout = scim_get_default_keyboard_layout ();

    // Re-apply the candidate appearance so a font/color change takes effect
    // without restarting.
#ifdef SCIM_HAS_CANDIDATES
    candidates_sync_dark_hint ();
    _candidates_ui.set_theme (scim_candidates_theme_from_config (config));
#ifdef SCIM_HAS_CANDIDATES_X11
    if (_candidates_x11.is_open ())
        _candidates_x11.ui ().set_theme (scim_candidates_theme_from_config (config));
#endif
#endif

#ifdef SCIM_HAS_KIMPANEL
    // kimpanel draws its own candidates, so only the orientation reaches it.
    _kimpanel.load_config (config);
#endif
}


/*
vi:ts=4:expandtab:nowrap
*/
