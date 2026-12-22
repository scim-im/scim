/**
 * @file scim_kimpanel_agent.h
 * @brief KDE kimpanel candidate-UI backend (org.kde.kimpanel.inputmethod).
 *
 * A delegated candidate UI: instead of drawing candidates ourselves, push the
 * preedit / aux / lookup-table state over D-Bus and let a panel widget render
 * the window. Works on both X11 and Wayland (D-Bus is DE-level), so either
 * frontend can select it.
 *
 * kimpanel is a protocol rather than a KDE feature -- Plasma's applet, the
 * GNOME shell extension and KIMToy all implement it -- so nothing here asks
 * which desktop is running. Whether a panel widget is there is answered by
 * looking for its bus name; see panel_present ().
 *
 * Uses libdbus with a private connection whose fd integrates into the
 * frontend's select() loop via connection_number()/process_events().
 */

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

#pragma once

#ifndef Uses_SCIM_ATTRIBUTE
#define Uses_SCIM_ATTRIBUTE
#endif
#ifndef Uses_SCIM_CONFIG_BASE
#define Uses_SCIM_CONFIG_BASE
#endif
#ifndef Uses_SCIM_LOOKUP_TABLE
#define Uses_SCIM_LOOKUP_TABLE
#endif
#include <scim.h>
#include <functional>

#include "scim_candidates_sink.h"

namespace scim {

/**
 * @brief D-Bus client speaking the kimpanel input-method protocol.
 */
class KimpanelAgent : public CandidatesSink
{
    class KimpanelAgentImpl;
    KimpanelAgentImpl *m_impl;

    KimpanelAgent (const KimpanelAgent &);
    const KimpanelAgent & operator = (const KimpanelAgent &);

public:
    KimpanelAgent ();
    ~KimpanelAgent ();

    /** @brief Callback carrying whether a panel widget is now on the bus. */
    typedef std::function<void (bool)> PresenceSlot;

    /**
     * @brief Connect to the session bus, own the IM name and subscribe to
     *        panel signals.
     *
     * Succeeds whether or not a panel widget is listening: the caller asks that
     * separately with panel_present (), and a connection has to exist before the
     * one appearing later can be noticed at all.
     *
     * @return true on success.
     */
    bool connect ();
    void close ();
    bool is_connected () const;

    /**
     * @brief Take the candidate appearance the user configured.
     *
     * Only the orientation is read. Everything else a candidate theme carries
     * describes drawing, and kimpanel draws nothing -- the panel styles itself.
     *
     * Layered /Candidates/Kimpanel/Orientation -> /Candidates/Default/
     * Orientation, matching scim_candidates_theme_from_config (), and takes the
     * same "vertical" or "horizontal". Leaving both unset is not the same as
     * choosing one: it tells the panel to keep whatever orientation it was
     * configured with, which for Plasma is a setting of its own.
     *
     * Call it again after a configuration reload; nothing is cached from the
     * previous call.
     */
    void load_config (const ConfigPointer &config);

    /**
     * @brief Whether a panel widget is on the bus right now.
     *
     * kimpanel draws nothing itself, so an agent with no panel behind it is
     * useless: everything pushed at it is discarded, leaving a preedit and no
     * candidates. A host that has its own candidate UI should use that instead
     * while this is false.
     */
    bool panel_present () const;

    /**
     * @brief Called when a panel widget appears or goes away.
     *
     * The point at which a host switches between kimpanel and a UI of its own.
     * Delivered from process_events (), so the connection has to be pumped even
     * while kimpanel is not the one in use.
     */
    void signal_connect_panel_presence_changed (PresenceSlot slot);

    /** @brief D-Bus connection fd for the caller's select loop (-1 if closed). */
    int  connection_number () const;
    /** @brief Same, as the sink calls it. */
    int  event_fd () const override { return connection_number (); }
    /** @brief Non-blocking read + dispatch of pending D-Bus messages. */
    void process_events () override;

    /**
     * @brief Whether messages are queued that process_events () would deliver.
     *
     * libdbus reads ahead: the flush after every update, and the one blocking
     * call made when a panel appears, can pull incoming messages off the
     * socket into its queue. The fd then reads as idle, so a select () loop
     * has to ask this before it sleeps.
     */
    bool has_pending () const;

    /**
     * @name State push (frontend -> panel)
     *
     * The attribute lists are dropped: the kimpanel protocol carries plain
     * strings, and the panel styles them itself.
     * @{
     */
    void enable               (bool enabled) override;
    void update_preedit_string (const WideString &str,
                                const AttributeList &attrs) override;
    void update_preedit_caret (int caret) override;
    void show_preedit_string  (bool visible) override;
    void update_aux_string    (const WideString &str,
                               const AttributeList &attrs) override;
    void show_aux_string      (bool visible) override;
    void update_lookup_table  (const LookupTable &table) override;
    void show_lookup_table    (bool visible) override;
    void update_spot_location (int x, int y) override;

    /**
     * @brief Advertise the engine indicator property to the panel.
     *
     * kimpanel renders a property's label as text in the panel's own colors,
     * which is why the engine symbol is passed here rather than an icon: an
     * icon is fixed pixels and cannot follow a light or dark theme.
     *
     * @param symbol a few characters identifying the engine, drawn by the panel.
     * @param name   the full engine name, used as the tooltip.
     */
    void update_engine_property (const String &symbol,
                                 const String &name) override;

    /** @brief Withdraw the engine indicator property. */
    void remove_engine_property () override;
    /** @} */

    /** @name Panel -> frontend callbacks @{ */
    void signal_connect_select_candidate   (IntSlot slot) override;
    void signal_connect_page_up            (VoidSlot slot) override;
    void signal_connect_page_down          (VoidSlot slot) override;
    void signal_connect_move_preedit_caret (IntSlot slot) override;
    void signal_connect_exit               (VoidSlot slot);
    /** @brief The user clicked the engine indicator in the panel. */
    void signal_connect_trigger_engine     (VoidSlot slot);
    /** @} */
};

} // namespace scim

/*
vi:ts=4:nowrap:ai:expandtab
*/
