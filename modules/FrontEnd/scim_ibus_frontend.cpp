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
#define Uses_SCIM_IMENGINE_MODULE
#define Uses_SCIM_COMPOSE_KEY
#define Uses_SCIM_CONFIG_BASE
#define Uses_SCIM_CONFIG_PATH
#define Uses_SCIM_LOOKUP_TABLE
#define Uses_SCIM_UTILITY
#define Uses_SCIM_DEBUG

#include <csignal>
#include <cstring>
#include <iostream>
#include <vector>

#include <glib-unix.h>

#include "scim_private.h"
#include "scim.h"

#include "scim_ibus_frontend.h"
#include "scim_ibus_sync.h"

#define scim_module_init           ibus_LTX_scim_module_init
#define scim_module_exit           ibus_LTX_scim_module_exit
#define scim_frontend_module_init  ibus_LTX_scim_frontend_module_init
#define scim_frontend_module_run   ibus_LTX_scim_frontend_module_run

#define SCIM_CONFIG_FRONTEND_IBUS_LANGUAGE  "/FrontEnd/IBus/Language"

#define SCIM_IBUS_BUS_NAME          "org.freedesktop.IBus.SCIM"
#define SCIM_IBUS_ENGINE_NAME       "scim"

using namespace scim;

// Per-IBusEngine bridge state.
struct IBusEngineData {
    IBusFrontEnd *frontend;
    IBusEngine   *engine;
    int           siid;

    WideString    preedit_str;
    int           preedit_caret;
    bool          preedit_visible;

    // SCIM separates updating these from showing them; ibus takes visibility
    // with every update, so it is remembered here.
    bool          aux_visible;
    bool          lookup_visible;

    // The physical key being processed, which forward_key_event () re-sends.
    // cur_pending is true only from the start of process_key_event () until
    // the key is re-sent or processing ends, so a forward at any other time --
    // after focus-in, from a timer -- finds nothing to send.
    guint         cur_keyval;
    guint         cur_keycode;
    guint         cur_state;
    bool          cur_pending;

    IBusEngineData ()
        : frontend (0), engine (0), siid (-1),
          preedit_caret (0), preedit_visible (false),
          aux_visible (false), lookup_visible (false),
          cur_keyval (0), cur_keycode (0), cur_state (0), cur_pending (false)
    { }
};

//Local static data
static Pointer <IBusFrontEnd> _scim_frontend (0);

// How ibus modifier state maps onto scim's key mask.
//
// NumLock (Mod2) and ISO_Level3/AltGr (usually Mod5) are left out on purpose:
// the keyval already reflects them (KP_1 vs KP_End), and scim engines and
// hotkeys compare masks exactly, so a latched NumLock would make them reject
// every key.  Forwarded keys go back with the original ibus state.
static const struct {
    guint  ibus;
    uint16 scim;
} __modifier_map [] = {
    { IBUS_SHIFT_MASK,   SCIM_KEY_ShiftMask    },
    { IBUS_LOCK_MASK,    SCIM_KEY_CapsLockMask },
    { IBUS_CONTROL_MASK, SCIM_KEY_ControlMask  },
    { IBUS_MOD1_MASK,    SCIM_KEY_AltMask      },
    { IBUS_MOD4_MASK,    SCIM_KEY_SuperMask    },
    { IBUS_RELEASE_MASK, SCIM_KEY_ReleaseMask  },
};

static uint16
ibus_state_to_scim_mask (guint state)
{
    uint16 mask = 0;
    for (size_t i = 0; i < sizeof (__modifier_map) / sizeof (__modifier_map [0]); ++i)
        if (state & __modifier_map [i].ibus)
            mask |= __modifier_map [i].scim;
    return mask;
}

//Module Interface
extern "C" {
    void scim_module_init (void)
    {
        SCIM_DEBUG_FRONTEND(1) << "Initializing IBus FrontEnd module...\n";
    }

    void scim_module_exit (void)
    {
        SCIM_DEBUG_FRONTEND(1) << "Exiting IBus FrontEnd module...\n";
        _scim_frontend.reset ();
    }

    void scim_frontend_module_init (const BackEndPointer &backend,
                                    const ConfigPointer &config,
                                    int argc,
                                    char **argv)
    {
        if (config.null () || backend.null ())
            throw FrontEndError (String ("IBus FrontEnd couldn't run without Config and BackEnd.\n"));

        if (_scim_frontend.null ()) {
            bool embedded = false;
            bool xml_mode = false;
            for (int i = 0; i < argc; ++i) {
                if (!argv[i]) continue;
                if (String (argv[i]) == "--ibus") embedded = true;
                if (String (argv[i]) == "--xml")  xml_mode = true;
            }

            SCIM_DEBUG_FRONTEND(1) << "Initializing IBus FrontEnd module (more)...\n";
            _scim_frontend = new IBusFrontEnd (backend, config, embedded, xml_mode);
            _scim_frontend->init (argc, argv);
        }
    }

    void scim_frontend_module_run (void)
    {
        if (!_scim_frontend.null ()) {
            SCIM_DEBUG_FRONTEND(1) << "Starting IBus FrontEnd module...\n";
            _scim_frontend->run ();
        }
    }
}

/* ------------------------------------------------------------------ */
/* Construction                                                        */
/* ------------------------------------------------------------------ */

IBusFrontEnd::IBusFrontEnd (const BackEndPointer &backend,
                            const ConfigPointer  &config,
                            bool embedded,
                            bool xml_mode)
    : FrontEndBase (backend),
      m_config (config),
      m_bus (0),
      m_factory (0),
      m_embedded (embedded),
      m_xml_mode (xml_mode),
      m_current (0)
{
    if (!_scim_frontend.null () && _scim_frontend != this)
        throw FrontEndError (String ("IBus -- only one frontend can be created!"));
}

IBusFrontEnd::~IBusFrontEnd ()
{
    m_config_reload_connection.disconnect ();
    // Engines own the scim instances via their bridge data; drop any left.
    // Detach each from its engine first: the engine may outlive us (the bus
    // connection still exports it), and its signal handlers and the weak ref
    // would otherwise reach the freed data -- the weak ref, when the factory
    // below finalizes the engine, by freeing it a second time.
    for (scim_map<int, IBusEngineData *>::iterator it = m_engines.begin ();
         it != m_engines.end (); ++it) {
        IBusEngineData *d = it->second;
        if (d->engine) {
            g_signal_handlers_disconnect_by_data (d->engine, d);
            g_object_weak_unref (G_OBJECT (d->engine), cb_engine_destroy, d);
        }
        delete_instance (it->first);
        delete d;
    }
    m_engines.clear ();
    m_current = 0;
    if (m_factory) g_object_unref (m_factory);
    if (m_bus)     g_object_unref (m_bus);
}

/* ------------------------------------------------------------------ */
/* Init / run                                                          */
/* ------------------------------------------------------------------ */

void
IBusFrontEnd::reload_config_callback (const ConfigPointer & /*config*/)
{
}

void
IBusFrontEnd::init (int /*argc*/, char ** /*argv*/)
{
    reload_config_callback (m_config);
    m_config_reload_connection =
        m_config->signal_connect_reload (slot (this, &IBusFrontEnd::reload_config_callback));

    // --xml: emit the component manifest (one engine per installed SCIM
    // factory) and stop, without touching ibus-daemon. Used to (re)generate the
    // installed component XML when the set of installed engines changes.
    if (m_xml_mode) {
        print_component_xml ();
        return;
    }

    ibus_init ();

    m_bus = ibus_bus_new ();
    if (!m_bus || !ibus_bus_is_connected (m_bus))
        throw FrontEndError (String ("IBus -- cannot connect to ibus-daemon."));

    g_signal_connect (m_bus, "disconnected",
                      G_CALLBACK (IBusFrontEnd::cb_disconnected), this);

    GDBusConnection *conn = ibus_bus_get_connection (m_bus);
    m_factory = ibus_factory_new (conn);
    g_object_ref_sink (m_factory);

    g_signal_connect (m_factory, "create-engine",
                      G_CALLBACK (IBusFrontEnd::cb_create_engine), this);

    if (m_embedded) {
        // Launched by ibus-daemon, which already knows our engines from the
        // installed component XML: just own the well-known name.
        ibus_bus_request_name (m_bus, SCIM_IBUS_BUS_NAME, 0);
    } else {
        // Standalone: register a component carrying every installed SCIM
        // factory as an engine, so a running ibus-daemon learns them for this
        // session.
        IBusComponent *component = build_component ();
        ibus_bus_register_component (m_bus, component);
        g_object_unref (component);
    }

}

void
IBusFrontEnd::run ()
{
    if (m_xml_mode)
        return;
    // The launcher's own handlers only set a flag for a loop of its own to
    // read, which ibus_main () never does: a SIGTERM, ^C or hangup left the
    // relay running until ibus-daemon went away. GLib's take their place.
    guint signal_sources [] = {
        g_unix_signal_add (SIGTERM, cb_signal, 0),
        g_unix_signal_add (SIGINT,  cb_signal, 0),
        g_unix_signal_add (SIGHUP,  cb_signal, 0),
    };

    // Enter the IBus (GLib) main loop; returns when the bus disconnects or a
    // termination signal arrives.
    ibus_main ();

    for (size_t i = 0; i < sizeof (signal_sources) / sizeof (signal_sources [0]); ++i)
        if (signal_sources [i])
            g_source_remove (signal_sources [i]);
}

/* ------------------------------------------------------------------ */
/* Engine enumeration / component manifest                             */
/* ------------------------------------------------------------------ */

// The engine symbol comes from IMEngineFactoryBase::get_symbol (), which an
// engine can set explicitly and which otherwise falls back to the first
// character of the localized name.
//
// gnome-shell shows <symbol> verbatim and otherwise falls back to the language
// code, so two engines for one language both read as "zh" and get numbered.
// A symbol disambiguates them.
//
// The name behind the default is already localized -- TableFactory::get_name ()
// asks the table for scim_get_current_locale () -- so generating the component
// XML under, say, zh_TW yields the CJK name and a CJK symbol, while a C or
// English locale yields the latin name and a latin initial.

void
IBusFrontEnd::enumerate_engines (std::vector<IBusEngineInfo> &out)
{
    // List ALL installed engines, not just the enabled ones the backend loaded:
    // the manifest is the set of engines GNOME/IBus can OFFER, and disabling an
    // engine in scim-setup should not make it un-offerable (you could never
    // re-enable it from GNOME then).  Enumerate the modules directly, ignoring
    // the disabled-factory list, exactly as scim-setup's engine list does.  The
    // active/enabled subset is reconciled separately by the ibussync frontend.
    out.clear ();

    std::vector<String>    module_list;
    IMEngineFactoryPointer factory;
    IMEngineModule         module;
    std::vector<String>    seen;

    scim_get_imengine_module_list (module_list);

    // The built-in "English/European" (compose-key) engine, like the backend.
    factory = new ComposeKeyFactory ();
    {
        IBusEngineInfo info;
        info.uuid     = factory->get_uuid ();
        info.name     = utf8_wcstombs (factory->get_name ());
        info.symbol   = factory->get_symbol ();
        info.language = scim_get_normalized_language (factory->get_language ());
        info.icon     = factory->get_icon_file ();
        if (!info.name.length ()) info.name = info.uuid;
        seen.push_back (info.uuid);
        out.push_back (info);
    }
    factory.reset ();

    for (size_t i = 0; i < module_list.size (); ++i) {
        module.load (module_list[i], m_config);
        if (!module.valid ()) continue;

        for (size_t j = 0; j < module.number_of_factories (); ++j) {
            try {
                factory = module.create_factory (j);
            } catch (...) {
                factory.reset ();
            }
            if (factory.null ()) continue;

            String uuid = factory->get_uuid ();
            if (std::find (seen.begin (), seen.end (), uuid) == seen.end ()) {
                IBusEngineInfo info;
                info.uuid     = uuid;
                info.name     = utf8_wcstombs (factory->get_name ());
                info.symbol   = factory->get_symbol ();
                info.language = scim_get_normalized_language (factory->get_language ());
                info.icon     = factory->get_icon_file ();
                if (!info.name.length ()) info.name = uuid;
                seen.push_back (uuid);
                out.push_back (info);
            }
            factory.reset ();
        }
        module.unload ();
    }
}

IBusComponent *
IBusFrontEnd::build_component ()
{
    IBusComponent *component = ibus_component_new (
        SCIM_IBUS_BUS_NAME,
        "Smart Common Input Method",
        SCIM_VERSION,
        "LGPL",
        SCIM_IBUS_COMPONENT_AUTHOR,
        "https://github.com/scim-im/scim",
        "",
        "scim");

    std::vector<IBusEngineInfo> engines;
    enumerate_engines (engines);

    for (size_t i = 0; i < engines.size (); ++i) {
        IBusEngineDesc *desc = ibus_engine_desc_new_varargs (
            "name",        engines[i].uuid.c_str (),
            "longname",    engines[i].name.c_str (),
            "description", engines[i].name.c_str (),
            "language",    engines[i].language.length () ? engines[i].language.c_str () : "other",
            "license",     "GPL",
            "author",      SCIM_IBUS_COMPONENT_AUTHOR,
            "textdomain",  SCIM_IBUS_ENGINE_TEXTDOMAIN,
            "icon",        engines[i].icon.c_str (),
            // "default" keeps the keyboard layout the user has; a named one
            // makes ibus and gnome-shell switch to it with the engine, which
            // put a German or French keyboard on US for every SCIM engine.
            "layout",      "default",
            "symbol",      engines[i].symbol.c_str (),
            NULL);
        ibus_component_add_engine (component, desc);
    }

    return component;
}

static String
xml_escape (const String &s)
{
    String r;
    for (size_t i = 0; i < s.length (); ++i) {
        char c = s[i];
        switch (c) {
        case '&': r += "&amp;";  break;
        case '<': r += "&lt;";   break;
        case '>': r += "&gt;";   break;
        default:  r += c;        break;
        }
    }
    return r;
}

void
IBusFrontEnd::print_component_xml ()
{
#ifndef SCIM_BINDIR
#define SCIM_BINDIR "/usr/local/bin"
#endif
    std::vector<IBusEngineInfo> engines;
    enumerate_engines (engines);

    std::cout <<
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
        "<!-- Generated by 'scim -f ibus -- --xml'. Regenerate when the set of\n"
        "     installed SCIM engines changes. -->\n"
        "<component>\n"
        "    <name>" SCIM_IBUS_BUS_NAME "</name>\n"
        "    <description>Smart Common Input Method</description>\n"
        "    <exec>" SCIM_BINDIR "/scim -f ibus -- --ibus</exec>\n"
        "    <version>" SCIM_VERSION "</version>\n"
        "    <author>" SCIM_IBUS_COMPONENT_AUTHOR "</author>\n"
        "    <license>LGPL</license>\n"
        "    <homepage>https://github.com/scim-im/scim</homepage>\n"
        "    <textdomain>scim</textdomain>\n"
        "    <engines>\n";

    for (size_t i = 0; i < engines.size (); ++i) {
        std::cout <<
            "        <engine>\n"
            "            <name>"        << xml_escape (engines[i].uuid) << "</name>\n"
            "            <longname>"    << xml_escape (engines[i].name) << "</longname>\n"
            "            <description>" << xml_escape (engines[i].name) << "</description>\n"
            "            <language>"    << xml_escape (engines[i].language.length () ? engines[i].language : String ("other")) << "</language>\n";
        if (engines[i].symbol.length ())
            std::cout <<
            "            <symbol>"      << xml_escape (engines[i].symbol) << "</symbol>\n";
        std::cout <<
            "            <license>GPL</license>\n"
            "            <author>" SCIM_IBUS_COMPONENT_AUTHOR "</author>\n"
            "            <textdomain>" SCIM_IBUS_ENGINE_TEXTDOMAIN "</textdomain>\n"
            "            <icon>"        << xml_escape (engines[i].icon) << "</icon>\n"
            "            <layout>default</layout>\n"
            "            <rank>1</rank>\n"
            "        </engine>\n";
    }

    std::cout <<
        "    </engines>\n"
        "</component>\n";
}

/* ------------------------------------------------------------------ */
/* Engine lifecycle                                                    */
/* ------------------------------------------------------------------ */

IBusEngine *
IBusFrontEnd::create_engine (const gchar *engine_name)
{
    static int s_serial = 0;

    if (!engine_name)
        return 0;

    // Map the requested IBus engine name to a SCIM factory: each factory's
    // UUID is its engine name; the generic "scim" name uses the default.
    String encoding = String ("UTF-8");
    String sfid;
    if (strcmp (engine_name, SCIM_IBUS_ENGINE_NAME) == 0) {
        String language = m_config->read (String (SCIM_CONFIG_FRONTEND_IBUS_LANGUAGE), String (""));
        if (!language.length ())
            language = scim_get_locale_language (scim_get_current_locale ());
        sfid = get_default_factory (language, encoding);
    } else {
        // A specific engine was requested. If it isn't loaded, it may have just
        // been enabled: re-apply the disabled list and re-check before giving
        // up. ibus-daemon owns this process's lifetime, so we do NOT watch the
        // config -- instead we reload lazily, right when an engine is asked for.
        // (When the process wasn't running, its next launch reads fresh config
        // anyway, so the two together cover every case.)
        if (!validate_factory (String (engine_name)))
            reload_disabled_factories ();

        if (validate_factory (String (engine_name))) {
            sfid = String (engine_name);
        } else {
            SCIM_DEBUG_FRONTEND(1) << "IBus -- unknown engine requested: " << engine_name << "\n";
            return 0;
        }
    }

    GDBusConnection *conn = ibus_bus_get_connection (m_bus);
    gchar *path = g_strdup_printf ("/org/freedesktop/IBus/Engine/%d", ++s_serial);
    IBusEngine *engine = ibus_engine_new (engine_name, path, conn);
    g_free (path);
    if (!engine)
        return 0;

    int siid = new_instance (sfid, encoding);
    if (siid < 0) {
        SCIM_DEBUG_FRONTEND(1) << "IBus -- failed to create an IMEngine instance.\n";
        g_object_unref (engine);
        return 0;
    }

    IBusEngineData *d = new IBusEngineData ();
    d->frontend = this;
    d->engine   = engine;
    d->siid     = siid;
    m_engines[siid] = d;

    g_signal_connect (engine, "process-key-event", G_CALLBACK (cb_process_key_event), d);
    g_signal_connect (engine, "focus-in",  G_CALLBACK (cb_focus_in),  d);
    g_signal_connect (engine, "focus-out", G_CALLBACK (cb_focus_out), d);
    g_signal_connect (engine, "reset",     G_CALLBACK (cb_reset),     d);
    g_signal_connect (engine, "enable",    G_CALLBACK (cb_enable),    d);
    g_signal_connect (engine, "disable",   G_CALLBACK (cb_disable),   d);
    g_signal_connect (engine, "page-up",   G_CALLBACK (cb_page_up),   d);
    g_signal_connect (engine, "page-down", G_CALLBACK (cb_page_down), d);
    g_signal_connect (engine, "cursor-up",   G_CALLBACK (cb_cursor_up),   d);
    g_signal_connect (engine, "cursor-down", G_CALLBACK (cb_cursor_down), d);
    g_signal_connect (engine, "candidate-clicked", G_CALLBACK (cb_candidate_clicked), d);
    g_signal_connect (engine, "property-activate", G_CALLBACK (cb_property_activate), d);
    g_object_weak_ref (G_OBJECT (engine), cb_engine_destroy, d);

    return engine;
}

void
IBusFrontEnd::destroy_engine (IBusEngineData *d)
{
    if (!d) return;
    if (m_current == d)
        m_current = 0;
    m_engines.erase (d->siid);
    delete_instance (d->siid);
    delete d;
}

IBusEngineData *
IBusFrontEnd::find_engine (int siid)
{
    scim_map<int, IBusEngineData *>::iterator it = m_engines.find (siid);
    return it == m_engines.end () ? 0 : it->second;
}

/* ------------------------------------------------------------------ */
/* Properties -> ibus                                                  */
/* ------------------------------------------------------------------ */

// Translate one scim Property into an IBusProperty.
//
// scim expresses no checked/unchecked state: a toggle reports its position by
// changing its own label (the table engine's Full/Half Letter property flips
// between the full- and half-width glyphs). So these map to plain menu entries
// whose label is refreshed via update_property (), not to PROP_TYPE_TOGGLE,
// which would need a checked-ness scim does not give us.
static IBusProperty *
scim_property_to_ibus (const Property &p, IBusPropList *sub_props)
{
    IBusText *label = ibus_text_new_from_string (p.get_label ().c_str ());
    IBusText *tip   = p.get_tip ().length ()
                      ? ibus_text_new_from_string (p.get_tip ().c_str ()) : 0;

    return ibus_property_new (p.get_key ().c_str (),
                              sub_props ? PROP_TYPE_MENU : PROP_TYPE_NORMAL,
                              label,
                              p.get_icon ().length () ? p.get_icon ().c_str () : 0,
                              tip,
                              p.active (),      // sensitive: a live property is clickable
                              p.visible (),
                              PROP_STATE_INCONSISTENT,
                              sub_props);
}

// Build an IBusPropList for [begin, end).
//
// scim ships a flat, key-sorted list whose hierarchy is implied by the keys:
// "/IMEngine/Table/Letter" is a child of "/IMEngine/Table" (Property::
// is_a_leaf_of ()). Children immediately follow their parent, so each node owns
// the run of entries that are leaves of it -- the same walk scim-panel-gtk uses
// to build its own menus.
static IBusPropList *
scim_properties_to_ibus (PropertyList::const_iterator begin,
                         PropertyList::const_iterator end)
{
    if (begin >= end) return 0;

    IBusPropList *list = ibus_prop_list_new ();

    PropertyList::const_iterator it = begin;
    while (it < end) {
        PropertyList::const_iterator child = it + 1;
        while (child < end && child->is_a_leaf_of (*it))
            ++ child;

        IBusPropList *sub = scim_properties_to_ibus (it + 1, child);
        ibus_prop_list_append (list, scim_property_to_ibus (*it, sub));

        it = child;
    }

    return list;
}

void
IBusFrontEnd::register_properties (int id, const PropertyList &properties)
{
    IBusEngineData *d = find_engine (id);
    if (!d || !d->engine) return;

    IBusPropList *list = scim_properties_to_ibus (properties.begin (),
                                                  properties.end ());
    if (!list) list = ibus_prop_list_new ();

    // Sinks the floating list.
    ibus_engine_register_properties (d->engine, list);
}

void
IBusFrontEnd::update_property (int id, const Property &property)
{
    IBusEngineData *d = find_engine (id);
    if (!d || !d->engine) return;

    // Sinks the floating property.
    ibus_engine_update_property (d->engine, scim_property_to_ibus (property, 0));
}

void
IBusFrontEnd::engine_property_activate (IBusEngineData *d, const gchar *prop_name,
                                        guint /*prop_state*/)
{
    // The ibus panel was clicked. scim has no per-state activation: triggering
    // the property lets the engine advance it and report the new label back
    // through update_property ().
    if (!d || !prop_name) return;

    trigger_property (d->siid, String (prop_name));
}

/* ------------------------------------------------------------------ */
/* Engine events -> backend                                            */
/* ------------------------------------------------------------------ */

void
IBusFrontEnd::engine_process_key (IBusEngineData *d, guint keyval, guint keycode,
                                  guint state, gboolean *consumed)
{
    // IBus keyvals are X11 keysyms, matching scim's key codes.
    KeyEvent scimkey (static_cast<uint32> (keyval), ibus_state_to_scim_mask (state));

    m_current       = d;
    d->cur_keyval   = keyval;
    d->cur_keycode  = keycode;
    d->cur_state    = state;
    d->cur_pending  = true;

    bool ate = process_key_event (d->siid, scimkey);

    // A key release must always reach the client, whatever the engine says.
    //
    // Under ibus the compositor decides key repeat from whether the client saw
    // the release: it starts repeating on press and stops on release. SCIM
    // engines report releases as handled when they simply discard them (see
    // "discard the key release event" in scim-tables' table engine), which
    // would swallow the release and leave the compositor repeating the key
    // forever -- hold Backspace once and it deletes until focus changes.
    //
    // The other frontends never saw this: under XIM and the GTK/Qt immodules
    // autorepeat comes from the X server or the toolkit and follows physical
    // key state, so the engine's answer does not affect it. Returning FALSE
    // here is also what ibus engines conventionally do for releases; the engine
    // has already run its side effects (commit, preedit) by this point, so only
    // the delivery decision changes.
    if (state & IBUS_RELEASE_MASK)
        ate = false;

    // Unless the engine forwarded it: forward_key_event () has already handed
    // the client this very key, so letting ibus deliver it as well would give
    // the client two -- two characters for a press, two releases for a
    // release. The release rule above is met either way: the client got it.
    if (!d->cur_pending)
        ate = true;

    d->cur_pending = false;
    m_current = 0;
    *consumed = ate ? TRUE : FALSE;
}

void
IBusFrontEnd::engine_focus_in (IBusEngineData *d)
{
    m_current = d;
    focus_in (d->siid);
}

void
IBusFrontEnd::engine_focus_out (IBusEngineData *d)
{
    focus_out (d->siid);

    if (m_current == d)
        m_current = 0;
}

void
IBusFrontEnd::engine_reset (IBusEngineData *d)
{
    reset (d->siid);
}

void
IBusFrontEnd::engine_page_up (IBusEngineData *d)
{
    lookup_table_page_up (d->siid);
}

void
IBusFrontEnd::engine_page_down (IBusEngineData *d)
{
    lookup_table_page_down (d->siid);
}

void
IBusFrontEnd::engine_cursor_up (IBusEngineData * /*d*/)
{
}

void
IBusFrontEnd::engine_cursor_down (IBusEngineData * /*d*/)
{
}

void
IBusFrontEnd::engine_candidate_clicked (IBusEngineData *d, guint index,
                                        guint /*button*/, guint /*state*/)
{
    select_candidate (d->siid, static_cast<int> (index));
}

/* ------------------------------------------------------------------ */
/* Backend -> IBus engine                                              */
/* ------------------------------------------------------------------ */

void
IBusFrontEnd::send_preedit (IBusEngineData *d)
{
    if (!d) return;
    String utf8 = utf8_wcstombs (d->preedit_str);
    IBusText *text = ibus_text_new_from_string (utf8.c_str ());
    ibus_engine_update_preedit_text (d->engine, text,
                                     static_cast<guint> (d->preedit_caret),
                                     d->preedit_visible ? TRUE : FALSE);
}

void
IBusFrontEnd::show_preedit_string (int id)
{
    IBusEngineData *d = find_engine (id);
    if (!d) return;
    d->preedit_visible = true;
    send_preedit (d);
}

void
IBusFrontEnd::hide_preedit_string (int id)
{
    IBusEngineData *d = find_engine (id);
    if (!d) return;
    d->preedit_visible = false;
    ibus_engine_hide_preedit_text (d->engine);
}

void
IBusFrontEnd::update_preedit_caret (int id, int caret)
{
    IBusEngineData *d = find_engine (id);
    if (!d) return;
    d->preedit_caret = caret;
    send_preedit (d);
}

void
IBusFrontEnd::update_preedit_string (int id, const WideString & str,
                                     const AttributeList & /*attrs*/)
{
    IBusEngineData *d = find_engine (id);
    if (!d) return;
    d->preedit_str = str;
    if (d->preedit_caret > (int) str.length ())
        d->preedit_caret = (int) str.length ();
    // TODO: map scim AttributeList -> IBusText attributes (underline etc).
    send_preedit (d);
}

void
IBusFrontEnd::show_aux_string (int id)
{
    IBusEngineData *d = find_engine (id);
    if (!d) return;
    d->aux_visible = true;
    ibus_engine_show_auxiliary_text (d->engine);
}

void
IBusFrontEnd::hide_aux_string (int id)
{
    IBusEngineData *d = find_engine (id);
    if (!d) return;
    d->aux_visible = false;
    ibus_engine_hide_auxiliary_text (d->engine);
}

void
IBusFrontEnd::update_aux_string (int id, const WideString & str,
                                 const AttributeList & /*attrs*/)
{
    IBusEngineData *d = find_engine (id);
    if (!d) return;
    IBusText *text = ibus_text_new_from_string (utf8_wcstombs (str).c_str ());
    ibus_engine_update_auxiliary_text (d->engine, text, d->aux_visible ? TRUE : FALSE);
}

void
IBusFrontEnd::show_lookup_table (int id)
{
    IBusEngineData *d = find_engine (id);
    if (!d) return;
    d->lookup_visible = true;
    ibus_engine_show_lookup_table (d->engine);
}

void
IBusFrontEnd::hide_lookup_table (int id)
{
    IBusEngineData *d = find_engine (id);
    if (!d) return;
    d->lookup_visible = false;
    ibus_engine_hide_lookup_table (d->engine);
}

void
IBusFrontEnd::update_lookup_table (int id, const LookupTable & table)
{
    IBusEngineData *d = find_engine (id);
    if (!d) return;

    int page = table.get_current_page_size ();
    guint cursor = table.is_cursor_visible ()
                 ? static_cast<guint> (table.get_cursor_pos_in_current_page ()) : 0;

    IBusLookupTable *lut = ibus_lookup_table_new (
        page > 0 ? page : 1, cursor, table.is_cursor_visible () ? TRUE : FALSE, TRUE);

    for (int i = 0; i < page; ++i) {
        IBusText *cand = ibus_text_new_from_string (
            utf8_wcstombs (table.get_candidate_in_current_page (i)).c_str ());
        ibus_lookup_table_append_candidate (lut, cand);
        IBusText *label = ibus_text_new_from_string (
            utf8_wcstombs (table.get_candidate_label (i)).c_str ());
        ibus_lookup_table_append_label (lut, label);
    }

    ibus_engine_update_lookup_table (d->engine, lut, d->lookup_visible ? TRUE : FALSE);
}

void
IBusFrontEnd::commit_string (int id, const WideString & str)
{
    IBusEngineData *d = find_engine (id);
    if (!d) return;
    IBusText *text = ibus_text_new_from_string (utf8_wcstombs (str).c_str ());
    ibus_engine_commit_text (d->engine, text);
}

void
IBusFrontEnd::forward_key_event (int id, const KeyEvent & /*key*/)
{
    IBusEngineData *d = find_engine (id);
    if (!d || !d->engine) return;

    // Re-send the physical key being processed, once, and ignore the key the
    // engine names: the contract documented on the deprecated
    // IMEngineInstanceBase::forward_key_event (). It is how an engine that
    // takes a key and then forwards it, rather than declining it, still gets
    // the key to the application. Anything else -- another key, or a forward
    // with no key in hand -- cannot work on GTK4 or Wayland, so honoring it
    // here would only invite engines to rely on it.
    if (m_current == d && d->cur_pending) {
        ibus_engine_forward_key_event (d->engine, d->cur_keyval, d->cur_keycode,
                                       d->cur_state);
        d->cur_pending = false;
    }
}

/* ------------------------------------------------------------------ */
/* Static libibus trampolines                                          */
/* ------------------------------------------------------------------ */

IBusEngine *
IBusFrontEnd::cb_create_engine (IBusFactory * /*factory*/, const gchar *engine_name,
                                gpointer user_data)
{
    return static_cast<IBusFrontEnd *> (user_data)->create_engine (engine_name);
}

gboolean
IBusFrontEnd::cb_process_key_event (IBusEngine * /*engine*/, guint keyval,
                                    guint keycode, guint state, gpointer user_data)
{
    IBusEngineData *d = static_cast<IBusEngineData *> (user_data);
    gboolean consumed = FALSE;
    d->frontend->engine_process_key (d, keyval, keycode, state, &consumed);
    return consumed;
}

void IBusFrontEnd::cb_property_activate (IBusEngine *, const gchar *prop_name,
                                        guint prop_state, gpointer u)
{
    IBusEngineData *d = static_cast<IBusEngineData *> (u);
    d->frontend->engine_property_activate (d, prop_name, prop_state);
}

void IBusFrontEnd::cb_focus_in  (IBusEngine *, gpointer u)
{ IBusEngineData *d = static_cast<IBusEngineData *> (u); d->frontend->engine_focus_in (d); }
void IBusFrontEnd::cb_focus_out (IBusEngine *, gpointer u)
{ IBusEngineData *d = static_cast<IBusEngineData *> (u); d->frontend->engine_focus_out (d); }
void IBusFrontEnd::cb_reset     (IBusEngine *, gpointer u)
{ IBusEngineData *d = static_cast<IBusEngineData *> (u); d->frontend->engine_reset (d); }
void IBusFrontEnd::cb_enable    (IBusEngine *, gpointer u)
{ IBusEngineData *d = static_cast<IBusEngineData *> (u); d->frontend->engine_focus_in (d); }
void IBusFrontEnd::cb_disable   (IBusEngine *, gpointer u)
{ IBusEngineData *d = static_cast<IBusEngineData *> (u); d->frontend->engine_focus_out (d); }
void IBusFrontEnd::cb_page_up   (IBusEngine *, gpointer u)
{ IBusEngineData *d = static_cast<IBusEngineData *> (u); d->frontend->engine_page_up (d); }
void IBusFrontEnd::cb_page_down (IBusEngine *, gpointer u)
{ IBusEngineData *d = static_cast<IBusEngineData *> (u); d->frontend->engine_page_down (d); }
void IBusFrontEnd::cb_cursor_up   (IBusEngine *, gpointer u)
{ IBusEngineData *d = static_cast<IBusEngineData *> (u); d->frontend->engine_cursor_up (d); }
void IBusFrontEnd::cb_cursor_down (IBusEngine *, gpointer u)
{ IBusEngineData *d = static_cast<IBusEngineData *> (u); d->frontend->engine_cursor_down (d); }

void
IBusFrontEnd::cb_candidate_clicked (IBusEngine *, guint index, guint button,
                                    guint state, gpointer u)
{
    IBusEngineData *d = static_cast<IBusEngineData *> (u);
    d->frontend->engine_candidate_clicked (d, index, button, state);
}

void
IBusFrontEnd::cb_engine_destroy (gpointer user_data, GObject * /*where*/)
{
    IBusEngineData *d = static_cast<IBusEngineData *> (user_data);
    // The engine object is being finalized; its pointer is now invalid.
    d->engine = 0;
    d->frontend->destroy_engine (d);
}

void
IBusFrontEnd::cb_disconnected (IBusBus * /*bus*/, gpointer /*user_data*/)
{
    ibus_quit ();
}

gboolean
IBusFrontEnd::cb_signal (gpointer /*user_data*/)
{
    ibus_quit ();
    return G_SOURCE_CONTINUE;
}

/*
vi:ts=4:nowrap:ai:expandtab
*/
