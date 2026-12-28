/*-
 * vi:set et ai sts=2 sw=2 cindent:
 *
 * Copyright (c) 2026 The Xfce Development Team
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Library General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Library General Public License for more details.
 *
 * You should have received a copy of the GNU Library General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston,
 * MA 02110-1301 USA.
 */

#include <gtk/gtk.h>
#include <stdarg.h>

#include "libxfce4ui/libxfce4ui.h"

static const gchar *DEFAULT_APP_ID = "org.xfce.libxfce4ui.TestShortcuts";

typedef struct
{
  GtkWindow *window;
  XfceShortcutsManager *manager;
  GtkWidget *id_entry;
  GtkWidget *description_entry;
  GtkWidget *trigger_entry;
  GtkWidget *wants_activation_check;
  GtkWidget *log_view;
  GtkTextBuffer *log_buffer;
} App;



static void
log_line (App *app,
          const gchar *format,
          ...)
{
  va_list args;
  gchar *text;
  gchar *line;
  GtkTextIter end;

  va_start (args, format);
  text = g_strdup_vprintf (format, args);
  va_end (args);

  line = g_strconcat (text, "\n", NULL);
  g_free (text);

  g_print ("%s", line);

  gtk_text_buffer_get_end_iter (app->log_buffer, &end);
  gtk_text_buffer_insert (app->log_buffer, &end, line, -1);
  gtk_text_view_scroll_mark_onscreen (GTK_TEXT_VIEW (app->log_view),
                                      gtk_text_buffer_get_insert (app->log_buffer));
  g_free (line);
}



static void
manager_bound (XfceShortcutsManager *manager,
               const gchar *shortcut_id,
               const gchar *trigger_description,
               App *app)
{
  log_line (app, "[bound]       id='%s' trigger description='%s'",
            shortcut_id,
            trigger_description != NULL ? trigger_description : "(none)");
}



static void
manager_activated (XfceShortcutsManager *manager,
                   const gchar *shortcut_id,
                   guint64 timestamp,
                   const gchar *activation_token,
                   App *app)
{
  log_line (app, "[activated]   id='%s' timestamp=%" G_GUINT64_FORMAT " activation token='%s'",
            shortcut_id,
            timestamp,
            activation_token != NULL ? activation_token : "(none)");
}



static void
manager_deactivated (XfceShortcutsManager *manager,
                     const gchar *shortcut_id,
                     guint64 timestamp,
                     const gchar *activation_token,
                     App *app)
{
  log_line (app, "[deactivated] id='%s' timestamp=%" G_GUINT64_FORMAT " activation token='%s'",
            shortcut_id,
            timestamp,
            activation_token != NULL ? activation_token : "(none)");
}



static void
manager_error (XfceShortcutsManager *manager,
               const gchar *shortcut_id,
               const GError *error,
               App *app)
{
  log_line (app, "[error]       id=%s: %s",
            shortcut_id != NULL ? shortcut_id : "(manager)",
            error != NULL ? error->message : "(no message)");
}



static void
add_clicked (GtkButton *button,
             App *app)
{
  const gchar *id = gtk_entry_get_text (GTK_ENTRY (app->id_entry));
  const gchar *description = gtk_entry_get_text (GTK_ENTRY (app->description_entry));
  const gchar *trigger = gtk_entry_get_text (GTK_ENTRY (app->trigger_entry));
  gboolean wants_activation = gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (app->wants_activation_check));
  GError *error = NULL;

  if (id == NULL || *id == '\0'
      || description == NULL || *description == '\0'
      || trigger == NULL || *trigger == '\0')
    {
      log_line (app, "[add]         shortcut ID, description, and trigger must all be non-empty");
    }
  else if (xfce_shortcuts_manager_add_shortcut (app->manager, NULL, id, description, trigger,
                                                wants_activation, &error))
    {
      log_line (app, "[add]         '%s' registered (takes effect at commit)", id);
    }
  else
    {
      log_line (app, "[add]         '%s' rejected: %s", id, error->message);
      g_error_free (error);
    }
}



static void
remove_clicked (GtkButton *button,
                App *app)
{
  const gchar *id = gtk_entry_get_text (GTK_ENTRY (app->id_entry));

  if (id == NULL || *id == '\0')
    log_line (app, "[remove]      enter a shortcut ID above");
  else
    {
      xfce_shortcuts_manager_remove_shortcut (app->manager, id);
      log_line (app, "[remove]      '%s' removal requested (takes effect at commit)", id);
    }
}



static void
remove_all_clicked (GtkButton *button,
                    App *app)
{
  xfce_shortcuts_manager_remove_all_shortcuts (app->manager);
  log_line (app, "[remove-all]  all shortcuts removed (takes effect at commit)");
}



static void
commit_clicked (GtkButton *button,
                App *app)
{
  xfce_shortcuts_manager_commit (app->manager, GTK_WINDOW (app->window));
  log_line (app, "[commit]      requested, with the test window as parent");
}



static void
commit_no_parent_clicked (GtkButton *button,
                          App *app)
{
  xfce_shortcuts_manager_commit (app->manager, NULL);
  log_line (app, "[commit]      requested, without a parent window");
}



static void
attach_form_row (App *app,
                 GtkGrid *grid,
                 gint row,
                 const gchar *label,
                 GtkWidget *entry,
                 const gchar *placeholder)
{
  GtkWidget *lbl = gtk_label_new (label);

  gtk_widget_set_halign (lbl, GTK_ALIGN_END);
  gtk_widget_set_hexpand (entry, TRUE);
  gtk_entry_set_placeholder_text (GTK_ENTRY (entry), placeholder);

  gtk_grid_attach (grid, lbl, 0, row, 1, 1);
  gtk_grid_attach (grid, entry, 1, row, 1, 1);
}



static void
build_ui (App *app)
{
  GtkWidget *vbox;
  GtkWidget *grid;
  GtkWidget *hbox;
  GtkWidget *button;
  GtkWidget *scrolled;

  app->window = GTK_WINDOW (gtk_window_new (GTK_WINDOW_TOPLEVEL));
  gtk_window_set_title (app->window, "XfceShortcutsManager test");
  gtk_window_set_default_size (app->window, 600, 520);
  g_signal_connect (app->window, "destroy", G_CALLBACK (gtk_main_quit), NULL);

  vbox = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  gtk_container_set_border_width (GTK_CONTAINER (vbox), 12);
  gtk_container_add (GTK_CONTAINER (app->window), vbox);

  grid = gtk_grid_new ();
  gtk_grid_set_row_spacing (GTK_GRID (grid), 6);
  gtk_grid_set_column_spacing (GTK_GRID (grid), 6);
  gtk_box_pack_start (GTK_BOX (vbox), grid, FALSE, FALSE, 0);

  app->id_entry = gtk_entry_new ();
  attach_form_row (app, GTK_GRID (grid), 0, "Shortcut ID:", app->id_entry, "my-shortcut");

  app->description_entry = gtk_entry_new ();
  attach_form_row (app, GTK_GRID (grid), 1, "Description:", app->description_entry,
                   "What the shortcut does");

  app->trigger_entry = gtk_entry_new ();
  attach_form_row (app, GTK_GRID (grid), 2, "Trigger:", app->trigger_entry,
                   "<Control><Alt>t");

  app->wants_activation_check = gtk_check_button_new_with_label ("Request activation token");
  gtk_widget_set_halign (app->wants_activation_check, GTK_ALIGN_START);
  gtk_grid_attach (GTK_GRID (grid), app->wants_activation_check, 1, 3, 1, 1);

  hbox = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_box_pack_start (GTK_BOX (vbox), hbox, FALSE, FALSE, 0);

  button = gtk_button_new_with_label ("Add");
  g_signal_connect (button, "clicked", G_CALLBACK (add_clicked), app);
  gtk_box_pack_start (GTK_BOX (hbox), button, FALSE, FALSE, 0);

  button = gtk_button_new_with_label ("Remove");
  g_signal_connect (button, "clicked", G_CALLBACK (remove_clicked), app);
  gtk_box_pack_start (GTK_BOX (hbox), button, FALSE, FALSE, 0);

  button = gtk_button_new_with_label ("Remove All");
  g_signal_connect (button, "clicked", G_CALLBACK (remove_all_clicked), app);
  gtk_box_pack_start (GTK_BOX (hbox), button, FALSE, FALSE, 0);

  hbox = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_box_pack_start (GTK_BOX (vbox), hbox, FALSE, FALSE, 0);

  button = gtk_button_new_with_label ("Commit (with parent window)");
  g_signal_connect (button, "clicked", G_CALLBACK (commit_clicked), app);
  gtk_box_pack_start (GTK_BOX (hbox), button, FALSE, FALSE, 0);

  button = gtk_button_new_with_label ("Commit (no parent window)");
  g_signal_connect (button, "clicked", G_CALLBACK (commit_no_parent_clicked), app);
  gtk_box_pack_start (GTK_BOX (hbox), button, FALSE, FALSE, 0);

  app->log_view = gtk_text_view_new ();
  gtk_text_view_set_editable (GTK_TEXT_VIEW (app->log_view), FALSE);
  gtk_text_view_set_cursor_visible (GTK_TEXT_VIEW (app->log_view), FALSE);
  gtk_text_view_set_wrap_mode (GTK_TEXT_VIEW (app->log_view), GTK_WRAP_WORD_CHAR);
  app->log_buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (app->log_view));

  scrolled = gtk_scrolled_window_new (NULL, NULL);
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scrolled),
                                  GTK_POLICY_AUTOMATIC, GTK_POLICY_ALWAYS);
  gtk_container_add (GTK_CONTAINER (scrolled), app->log_view);
  gtk_box_pack_start (GTK_BOX (vbox), scrolled, TRUE, TRUE, 0);
}



static void
seed_shortcut (App *app,
               const gchar *id,
               const gchar *description,
               const gchar *trigger,
               gboolean wants_activation)
{
  GError *error = NULL;

  if (xfce_shortcuts_manager_add_shortcut (app->manager, NULL, id, description, trigger,
                                           wants_activation, &error))
    log_line (app, "[add]         seeded '%s' (trigger '%s')", id, trigger);
  else
    {
      log_line (app, "[add]         seeded '%s' rejected: %s", id, error->message);
      g_error_free (error);
    }
}



int
main (int argc,
      char **argv)
{
  App app = {
    0,
  };
  const gchar *app_id = argc > 1 ? argv[1] : DEFAULT_APP_ID;
  GError *error = NULL;

  gtk_init (&argc, &argv);

  app.manager = xfce_shortcuts_manager_new (app_id, &error);
  if (app.manager == NULL)
    {
      g_printerr ("Failed to create XfceShortcutsManager: %s\n",
                  error != NULL ? error->message : "invalid arguments");
      g_clear_error (&error);
      return 1;
    }

  g_signal_connect (app.manager, "bound", G_CALLBACK (manager_bound), &app);
  g_signal_connect (app.manager, "activated", G_CALLBACK (manager_activated), &app);
  g_signal_connect (app.manager, "deactivated", G_CALLBACK (manager_deactivated), &app);
  g_signal_connect (app.manager, "error", G_CALLBACK (manager_error), &app);

  build_ui (&app);

  log_line (&app, "manager created for app ID '%s'", app_id);

  seed_shortcut (&app, "test-shortcut-1", "Test shortcut 1", "<Control><Alt>t", TRUE);
  seed_shortcut (&app, "test-shortcut-2", "Test shortcut 2", "<Super>p", FALSE);
  seed_shortcut (&app, "test-shortcut-bad", "Shortcut with unsupported modifier",
                 "<Hyper>a", TRUE);

  xfce_shortcuts_manager_commit (app.manager, app.window);
  log_line (&app, "[commit]      initial commit requested, with the test window as parent");

  gtk_widget_show_all (GTK_WIDGET (app.window));

  gtk_main ();

  g_object_unref (app.manager);

  return 0;
}
