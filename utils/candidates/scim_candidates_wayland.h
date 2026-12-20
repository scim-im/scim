/**
 * @file scim_candidates_wayland.h
 * @brief Wayland surface shim for the Cairo input-panel renderer.
 *
 * Owns a wl_surface given an input-method surface role plus an shm buffer that
 * CandidatesUI draws into. The compositor positions the surface; we only supply
 * content and route wl_pointer input back through CandidatesUI::hit_test(). This is
 * the Wayland counterpart of CandidatesUIX11.
 *
 * Two roles are supported, one per input-method protocol generation:
 * zwp_input_popup_surface_v2 (init(), positioned at the text cursor) and
 * zwp_input_panel_surface_v1 as an overlay panel (init_input_panel(), placed by
 * the compositor). Everything downstream of the role -- buffers, drawing,
 * pointer routing -- is shared.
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

#include <functional>
#include "scim_candidates.h"
#include "scim_candidates_sink.h"

struct wl_display;
struct wl_compositor;
struct wl_shm;
struct wl_seat;
struct zwp_input_method_v2;
struct zwp_input_panel_v1;

namespace scim {

class CandidatesWaylandImpl;   // defined in scim_candidates_wayland.cpp

/**
 * @brief input-popup-surface-v2 backend driving a CandidatesUI renderer.
 *
 * A CandidatesSink that draws: state goes into the renderer and the surface is
 * updated behind it. Placement is not ours -- the compositor positions the popup
 * against the text cursor -- so update_spot_location () has nothing to do, and
 * set_active () stays off the interface because activation is a protocol state
 * no other candidate UI has.
 */
class CandidatesWayland : public CandidatesSink
{
    CandidatesWaylandImpl *m_impl;

    CandidatesWayland (const CandidatesWayland &);
    const CandidatesWayland & operator = (const CandidatesWayland &);

public:
    /** @brief Callback when a candidate is clicked (page-relative index). */
    typedef std::function<void (int)> CandidateSlot;
    /** @brief Callback for a page-flip request (scroll wheel). */
    typedef std::function<void ()>    PageSlot;

    CandidatesWayland ();
    ~CandidatesWayland ();

    /**
     * @brief Create the popup surface from the frontend's Wayland objects.
     * @param display     the shared wl_display (for flushing).
     * @param compositor  wl_compositor global.
     * @param shm         wl_shm global.
     * @param input_method the zwp_input_method_v2 this popup belongs to.
     * @param seat        wl_seat, for pointer input (may be null); no pointer is
     *                    taken until set_seat_capabilities() reports one.
     * @return true if the popup surface was created.
     */
    bool init (struct wl_display *display,
               struct wl_compositor *compositor,
               struct wl_shm *shm,
               struct zwp_input_method_v2 *input_method,
               struct wl_seat *seat);

    /**
     * @brief Create the surface as a zwp_input_panel_surface_v1 overlay panel.
     *
     * The input-method-v1 counterpart of init(). v1 has no per-text-cursor
     * popup role: the surface is registered with the compositor's input panel
     * as an overlay and the compositor decides where to put it.
     *
     * @param display     the frontend's wl_display (for flushing).
     * @param compositor  wl_compositor global.
     * @param shm         wl_shm global.
     * @param panel       zwp_input_panel_v1 global.
     * @param seat        wl_seat, for pointer input (may be null); no pointer is
     *                    taken until set_seat_capabilities() reports one.
     * @return true if the panel surface was created.
     */
    bool init_input_panel (struct wl_display *display,
                           struct wl_compositor *compositor,
                           struct wl_shm *shm,
                           struct zwp_input_panel_v1 *panel,
                           struct wl_seat *seat);

    /** @brief Tear down the popup surface and buffers. */
    void finish ();
    /** @brief Whether the popup surface exists. */
    bool is_ready () const;

    /** @brief Access the renderer to push aux/lookup state. */
    CandidatesUI & ui ();

    /**
     * @brief Re-measure, redraw and commit; or blank the surface when the
     *        renderer has nothing visible. Call after any state change.
     */
    void update ();
    /** @brief Draw current state (same as update()). */
    void show ();
    /** @brief Blank the surface (attach a null buffer). */
    void hide ();

    /**
     * @brief Whether the compositor has activated the input method.
     *
     * Nothing is committed to the popup surface while inactive, and it starts
     * inactive: an input popup is placed relative to the focused text input's
     * surface, so with no text input focused there is nothing for the compositor
     * to place it against. sway reads that surface's scene node while processing
     * the commit and segfaults when none is current (input_popup_update () ->
     * wlr_scene_node_coords ()), so this is not merely tidy.
     *
     * Call it from the frontend's focus transitions -- activate/deactivate for
     * input-method-v2, and the v1 context's activate/deactivate.
     */
    void set_active (bool active);

    /**
     * @brief Pass on the seat's wl_seat.capabilities.
     *
     * The frontend owns the seat and its listener -- libwayland allows a proxy
     * only one -- and must attach it as soon as it binds the seat: the
     * compositor sends the capabilities once, at bind, and again only when they
     * change, so a listener added later never hears about a pointer the seat
     * always had. Call it after init() or init_input_panel() with the last
     * capabilities seen, and again whenever they change. The wl_pointer is
     * created or released to match; candidates are clickable and scrollable
     * only while there is one.
     */
    void set_seat_capabilities (uint32_t caps);

    /** @name Pointer callbacks @{ */
    void signal_connect_select_candidate   (CandidateSlot slot) override;
    void signal_connect_page_up            (PageSlot slot) override;
    void signal_connect_page_down          (PageSlot slot) override;

    /**
     * @name CandidatesSink state
     *
     * Each pushes into ui() and then updates the surface. enable(false) clears
     * and unmaps; enable(true) does nothing, because whether the popup may map
     * is the compositor's call, made through set_active().
     * @{
     */
    void enable                (bool enabled) override;
    void update_preedit_string (const WideString &str,
                                const AttributeList &attrs) override;
    void update_preedit_caret  (int caret) override;
    void show_preedit_string   (bool visible) override;
    void update_aux_string     (const WideString &str,
                                const AttributeList &attrs) override;
    void show_aux_string       (bool visible) override;
    void update_lookup_table   (const LookupTable &table) override;
    void show_lookup_table     (bool visible) override;
    /** @brief Nothing to do: the compositor places the popup. */
    void update_spot_location  (int x, int y) override;
    /** @} */
    /** @} */
};

} // namespace scim

/*
vi:ts=4:nowrap:ai:expandtab
*/
