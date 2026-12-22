/** @file scim_hanconv_filter.h
 * definition of the HanConv filter: conversion between Han script variants
 * (Simplified Chinese, Traditional Chinese and Japanese shinjitai).
 */

/* 
 * Smart Common Input Method
 * 
 * Copyright (c) 2005 James Su <suzhe@tsinghua.org.cn>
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
 * $Id: scim_hanconv_filter.h,v 1.2 2005/05/17 14:56:39 suzhe Exp $
 */

#pragma once

using namespace scim;

// Persisted as an int in the configuration, so values may only ever be
// appended -- renumbering would silently reinterpret a saved mode.
//
// The FORCE_* modes are not user-selectable. create_instance () picks one when
// the client's encoding leaves no choice, and trigger_property () refuses to
// change a mode that was forced.
enum HanConvWorkMode
{
    HANCONV_MODE_OFF = 0,
    HANCONV_MODE_SC_TO_TC,
    HANCONV_MODE_TC_TO_SC,
    HANCONV_MODE_FORCE_OFF,
    HANCONV_MODE_FORCE_SC_TO_TC,
    HANCONV_MODE_FORCE_TC_TO_SC,
    HANCONV_MODE_TC_TO_JP,
    HANCONV_MODE_JP_TO_TC,
    HANCONV_MODE_SC_TO_JP,
    HANCONV_MODE_JP_TO_SC
};

class HanConvFilterFactory : public FilterFactoryBase
{
    bool   m_sc_ok;
    String m_sc_encoding;

    bool   m_tc_ok;
    String m_tc_encoding;

    /**
     * True only when m_sc_encoding / m_tc_encoding came from a codepage the
     * engine actually declared. A UTF-8 engine enables both directions without
     * naming either encoding, and the substitution both create_instance () and
     * set_encoding () do is meaningless -- there is no second codepage to move
     * the engine to -- so they must not run in that case.
     */
    bool   m_encodings_known;

    friend class HanConvFilterInstance;

public:
    HanConvFilterFactory ();

    virtual void attach_imengine_factory (const IMEngineFactoryPointer &orig);
    virtual WideString  get_name () const;
    virtual String      get_uuid () const;
    virtual String      get_icon_file () const;
    virtual WideString  get_authors () const;
    virtual WideString  get_help () const;
    virtual bool        validate_encoding (const String& encoding) const; 
    virtual bool        validate_locale (const String& locale) const;
    virtual IMEngineInstancePointer create_instance (const String& encoding, int id = -1);
};

class HanConvFilterInstance : public FilterInstanceBase
{
    HanConvFilterFactory *m_factory;

    bool               m_props_registered;

    HanConvWorkMode       m_work_mode;

public:
    HanConvFilterInstance (HanConvFilterFactory *factory,
                        const HanConvWorkMode &mode,
                        const String &client_encoding,
                        const IMEngineInstancePointer &orig_inst);

    virtual bool set_encoding (const String &encoding);

public:
    virtual void focus_in ();

    virtual void trigger_property (const String &property);

protected:
    virtual void filter_update_preedit_string (const WideString    &str,
                                               const AttributeList &attrs = AttributeList ());
    virtual void filter_update_aux_string (const WideString    &str,
                                           const AttributeList &attrs = AttributeList ());
    virtual void filter_update_lookup_table (const LookupTable &table);
    virtual void filter_commit_string (const WideString &str);
    virtual void filter_register_properties (const PropertyList &properties);
    virtual void filter_update_property (const Property &property);
};

/*
vi:ts=4:nowrap:ai:expandtab
*/
