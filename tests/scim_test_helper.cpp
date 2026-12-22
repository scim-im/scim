/** @file scim_test_helper.cpp
 * implementation of Test Helper module.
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
 * $Id: scim_test_helper.cpp,v 1.3 2005/01/15 11:34:03 suzhe Exp $
 */

#define Uses_SCIM_CONFIG_BASE
#define Uses_SCIM_CONFIG_PATH
#define Uses_SCIM_MODULE
#define Uses_SCIM_IMENGINE_MODULE
#define Uses_SCIM_HELPER
#define Uses_STL_MAP
#include "scim_private.h"
#include "scim.h"

#include <gtk/gtk.h>

#define scim_module_init test_helper_LTX_scim_module_init
#define scim_module_exit test_helper_LTX_scim_module_exit
#define scim_helper_module_number_of_helpers test_helper_LTX_scim_helper_module_number_of_helpers
#define scim_helper_module_get_helper_info test_helper_LTX_scim_helper_module_get_helper_info
#define scim_helper_module_run_helper test_helper_LTX_scim_helper_module_run_helper

using namespace scim;

static HelperInfo __helper_info (String ("5d82379b-ba6e-4adc-9d81-ca49d1791b55"),
                                 String (_("Test")),
                                 String (""),
                                 String (_("A test helper.")),
                                 SCIM_HELPER_AUTO_RESTART|SCIM_HELPER_NEED_SCREEN_INFO|SCIM_HELPER_NEED_SPOT_LOCATION_INFO);

static void run (const String &display);

//Module Interface
extern "C" {
    void scim_module_init (void)
    {
    }

    void scim_module_exit (void)
    {
    }

    unsigned int scim_helper_module_number_of_helpers (void)
    {
        return 1;
    }

    bool scim_helper_module_get_helper_info (unsigned int idx, HelperInfo &info)
    {
        if (idx == 0) {
            info = __helper_info; 
            return true;
        }
        return false;
    }

    void scim_helper_module_run_helper (const String &uuid, const ConfigPointer &config, const String &display)
    {
        SCIM_DEBUG_MAIN(1) << "test_LTX_scim_helper_module_run_helper ()\n";

        if (uuid == "5d82379b-ba6e-4adc-9d81-ca49d1791b55") {
            run (display);
        }

        SCIM_DEBUG_MAIN(1) << "exit test_LTX_scim_helper_module_run_helper ()\n";
    }
}

static GtkWidget *main_window;
static GtkWidget *keystring;
static GtkWidget *surrounding;

// GTK4 has no gtk_main ()/gtk_main_quit (); the helper drives its own loop.
static GMainLoop *main_loop;

static int        cur_ic = -1;
static String     cur_uuid;

static void quit_main_loop (void)
{
    if (main_loop)
        g_main_loop_quit (main_loop);
}

static void slot_exit (const HelperAgent *, int ic, const String &uuid)
{
	std::cout << "slot_exit (" << ic << ", " << uuid << ")\n";
	quit_main_loop ();
}

static void slot_attach_input_context (const HelperAgent *agent, int ic, const String &uuid)
{
	std::cout << "slot_attach_input_context (" << ic << ", " << uuid << ")\n";

    // Inform the focused IMEngineInstance (which starts this helper) that this helper
    // is started successfully.
    Transaction trans;
    trans.put_command (SCIM_TRANS_CMD_REQUEST);
    trans.put_command (SCIM_TRANS_CMD_START_HELPER);
    agent->send_imengine_event (ic, uuid, trans);
}

static void slot_detach_input_context (const HelperAgent *agent, int ic, const String &uuid)
{
	std::cout << "slot_detach_input_context (" << ic << ", " << uuid << ")\n";
}

static void slot_update_screen (const HelperAgent *, int ic, const String &uuid, int screen)
{
	std::cout << "slot_update_screen (" << ic << ", " << uuid << ", " << screen << ")\n";

    // GTK4 removed GdkScreen along with gtk_window_set_screen (), and a window
    // can no longer be moved between X screens, so the event can only be
    // reported here -- which is what this helper exists to do.
}

static void slot_update_spot_location (const HelperAgent *, int ic, const String &uuid, int x, int y)
{
	std::cout << "slot_update_spot_location (" << ic << ", " << uuid << ", " << x << ", " << y << ")\n";

    // GTK4 removed gtk_window_move (): a client cannot place its own toplevel.
    // scim-panel-gtk works around that with XMoveWindow on X11 and layer-shell
    // on Wayland; a protocol test does not need either, so the spot is only
    // reported.
}

static void slot_process_imengine_event (const HelperAgent *, int ic, const String &uuid, const Transaction &trans)
{
	std::cout << "slot_process_imengine_event (" << ic << ", " << uuid << ")\n";

    if (uuid == "29904635-8afa-4e21-9138-0edb556150e7") {
        TransactionReader reader (trans);
        int cmd;
        KeyEvent key;
        WideString wstr;

        if (reader.get_command (cmd) && cmd == SCIM_TRANS_CMD_REQUEST) {
            while (reader.get_command (cmd)) {
                switch (cmd) {
                    case SCIM_TRANS_CMD_PROCESS_KEY_EVENT:
                    {
                        if (reader.get_data (key))
                            gtk_label_set_text (GTK_LABEL (keystring), key.get_key_string ().c_str ());
                        break;
                    }
                    case SCIM_TRANS_CMD_FOCUS_IN:
                    {
                        cur_ic = ic;
                        cur_uuid = uuid;
                        gtk_widget_set_visible (main_window, TRUE);
                        break;
                    }
                    case SCIM_TRANS_CMD_FOCUS_OUT:
                    {
                        cur_ic = -1;
                        cur_uuid = String ("");
                        gtk_widget_set_visible (main_window, FALSE);
                        break;
                    }
                    case SCIM_TRANS_CMD_GET_SURROUNDING_TEXT:
                    {
                        if (reader.get_data (wstr))
                            gtk_label_set_text (GTK_LABEL(surrounding), utf8_wcstombs (wstr).c_str ());
                        break;
                    }
                }
            }
        }
    }
}

static void
delete_button_clicked_callback (GtkButton *button, gpointer user_data)
{
    HelperAgent *agent = static_cast<HelperAgent *> (user_data);

    if (agent && cur_ic >= 0) {
        Transaction trans;
        trans.put_command (SCIM_TRANS_CMD_REQUEST);
        trans.put_command (SCIM_TRANS_CMD_DELETE_SURROUNDING_TEXT);
        agent->send_imengine_event (cur_ic, cur_uuid, trans);
    }
}

static gboolean
agent_input_handler (GIOChannel *source, GIOCondition condition, gpointer user_data)
{
    if (condition == G_IO_IN) {
        std::cerr << "agent_input_handler G_IO_IN\n";
        HelperAgent *agent = static_cast<HelperAgent *> (user_data);
        if (agent && agent->has_pending_event ())
            agent->filter_event ();
    } else if (condition == G_IO_ERR || condition == G_IO_HUP) {
        std::cerr << "agent_input_handler G_IO_ERR|G_IO_HUP\n";
        quit_main_loop ();
    }
    return TRUE;
}

static void run (const String &display)
{
	HelperAgent  agent;
    GtkWidget *vbox;
    GtkWidget *button;

    setenv ("DISPLAY", display.c_str (), 1);

    gtk_init ();

    // GTK4 dropped GTK_WINDOW_POPUP; an undecorated toplevel is the nearest
    // equivalent left to a client.
    main_window = gtk_window_new ();
    gtk_window_set_decorated (GTK_WINDOW (main_window), FALSE);
    gtk_window_set_resizable (GTK_WINDOW (main_window), FALSE);
    gtk_widget_set_visible (main_window, FALSE);

    vbox = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
    gtk_window_set_child (GTK_WINDOW (main_window), vbox);

    keystring = gtk_label_new (0);
    gtk_box_append (GTK_BOX (vbox), keystring);

    surrounding = gtk_label_new (0);
    gtk_box_append (GTK_BOX (vbox), surrounding);

    button = gtk_button_new_with_label ("Delete Surrounding");
    gtk_box_append (GTK_BOX (vbox), button);

    g_signal_connect (G_OBJECT(button), "clicked",
                      G_CALLBACK (delete_button_clicked_callback),
                      (gpointer) &agent);

	agent.signal_connect_exit (slot (slot_exit));
	agent.signal_connect_attach_input_context (slot (slot_attach_input_context));
	agent.signal_connect_detach_input_context (slot (slot_detach_input_context));
	agent.signal_connect_update_screen (slot (slot_update_screen));
	agent.signal_connect_update_spot_location (slot (slot_update_spot_location));
	agent.signal_connect_process_imengine_event (slot (slot_process_imengine_event));

    int fd = agent.open_connection (__helper_info);
    GIOChannel *ch = g_io_channel_unix_new (fd);

    if (fd < 0 || !ch) {
		std::cerr << "Unable to open the connection to Panel.\n";
		exit (-1);
    }

    g_io_add_watch (ch, G_IO_IN, agent_input_handler, (gpointer) &agent);
    g_io_add_watch (ch, G_IO_ERR, agent_input_handler, (gpointer) &agent);
    g_io_add_watch (ch, G_IO_HUP, agent_input_handler, (gpointer) &agent);

    main_loop = g_main_loop_new (NULL, FALSE);
    g_main_loop_run (main_loop);
    g_main_loop_unref (main_loop);
    main_loop = 0;
}

/*
vi:ts=4:nowrap:ai:expandtab
*/

