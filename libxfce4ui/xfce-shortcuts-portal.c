/*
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
 * MA 02110-1301 USA
 */

#include <gtk/gtk.h>
#include <libxfce4util/libxfce4util.h>
#include <xkbcommon/xkbcommon.h>

#ifdef ENABLE_X11
#include <gdk/gdkx.h>
#endif

#ifdef ENABLE_WAYLAND
#include <gdk/gdkwayland.h>
#endif

#include "xfce-shortcuts-portal-dbus.h"
#include "xfce-shortcuts-portal.h"

#define PORTAL_BUS_NAME "org.freedesktop.portal.Desktop"
#define PORTAL_PATH "/org/freedesktop/portal/desktop"

typedef void (*XfceShortcutsPortalRequestCallback) (guint response,
                                                    GVariant *results,
                                                    GError *error,
                                                    gpointer user_data);

struct _XfceShortcutsPortal
{
  XfceShortcutsManager parent;

  GHashTable *shortcuts;

  GCancellable *cancellable;
  GDBusConnection *connection;
  gchar *session_handle;
  XfceDBusPortalGlobalShortcuts *shortcuts_service;

  gboolean needs_commit;
  GtkWindow *pending_parent;
  gboolean registered;

  guint token;
};

typedef struct
{
  gchar *description;
  gchar *trigger;
  gchar *portal_trigger;
  gboolean wants_activation;
} Shortcut;

typedef struct
{
  XfceShortcutsPortal *portal;
  GHashTable *sent_shortcut_ids;
  GtkWindow *parent;
  GCancellable *cancellable;
  gboolean wayland_unexport_window;
#ifdef ENABLE_WAYLAND
  gulong cancelled_id;
  gulong unrealize_id;
#endif
} BindData;

typedef struct
{
  gchar *shortcut_id;
  gchar *trigger_description;
} BoundShortcut;

typedef struct
{
  gatomicrefcount ref_count;
  XfceDBusPortalRequest *request_proxy;
  GCancellable *cancellable;
  gulong cancelled_id;
  gboolean completed;
  XfceShortcutsPortalRequestCallback callback;
  gpointer user_data;
} PortalRequest;

enum
{
  RESPONSE_SUCCESS,
  RESPONSE_CANCELLED,
  RESPONSE_OTHER,
};



static void
xfce_shortcuts_portal_constructed (GObject *object);
static void
xfce_shortcuts_portal_dispose (GObject *object);
static void
xfce_shortcuts_portal_finalize (GObject *object);

static void
xfce_shortcuts_portal_commit_now (XfceShortcutsPortal *portal);

static gboolean
xfce_shortcuts_portal_add_shortcut (XfceShortcutsManager *manager,
                                    GdkSeat *seat,
                                    const gchar *shortcut_id,
                                    const gchar *description,
                                    const gchar *trigger,
                                    gboolean wants_activation,
                                    GError **error);
static void
xfce_shortcuts_portal_remove_shortcut (XfceShortcutsManager *manager,
                                       const gchar *shortcut_id);
static void
xfce_shortcuts_portal_remove_all_shortcuts (XfceShortcutsManager *manager);
static void
xfce_shortcuts_portal_commit (XfceShortcutsManager *manager,
                              GtkWindow *parent);

static void
shortcut_free (Shortcut *shortcut);
static void
bind_data_free (BindData *bind_data);
static void
bound_shortcut_clear (BoundShortcut *bound);

static PortalRequest *
portal_request_begin (XfceShortcutsPortal *portal,
                      XfceShortcutsPortalRequestCallback callback,
                      gpointer user_data,
                      gchar **token_out);
static void
portal_request_complete (PortalRequest *request,
                         guint response,
                         GVariant *results,
                         GError *error);
static PortalRequest *
portal_request_ref (PortalRequest *request);
static void
portal_request_unref (PortalRequest *request);



G_DEFINE_FINAL_TYPE (XfceShortcutsPortal, xfce_shortcuts_portal, XFCE_TYPE_SHORTCUTS_MANAGER)



static void
xfce_shortcuts_portal_class_init (XfceShortcutsPortalClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->constructed = xfce_shortcuts_portal_constructed;
  object_class->dispose = xfce_shortcuts_portal_dispose;
  object_class->finalize = xfce_shortcuts_portal_finalize;

  XfceShortcutsManagerClass *shortcuts_manager_class = XFCE_SHORTCUTS_MANAGER_CLASS (klass);
  shortcuts_manager_class->add_shortcut = xfce_shortcuts_portal_add_shortcut;
  shortcuts_manager_class->remove_shortcut = xfce_shortcuts_portal_remove_shortcut;
  shortcuts_manager_class->remove_all_shortcuts = xfce_shortcuts_portal_remove_all_shortcuts;
  shortcuts_manager_class->commit = xfce_shortcuts_portal_commit;
}



static void
xfce_shortcuts_portal_init (XfceShortcutsPortal *portal)
{
  portal->cancellable = g_cancellable_new ();
  portal->shortcuts = g_hash_table_new_full (g_str_hash,
                                             g_str_equal,
                                             g_free,
                                             (GDestroyNotify) shortcut_free);
}



static const gchar *
activation_token_from_options (GVariant *options)
{
  const gchar *token = NULL;

  if (options != NULL)
    g_variant_lookup (options, "activation_token", "&s", &token);

  return token;
}



static void
xfce_shortcuts_portal_activated (XfceDBusPortalGlobalShortcuts *shortcuts,
                                 const gchar *session_handle,
                                 const gchar *shortcut_id,
                                 guint64 timestamp,
                                 GVariant *options,
                                 XfceShortcutsPortal *portal)
{
  if (g_strcmp0 (session_handle, portal->session_handle) == 0)
    {
      Shortcut *shortcut = g_hash_table_lookup (portal->shortcuts, shortcut_id);
      if (shortcut != NULL)
        {
          const gchar *activation_token = shortcut->wants_activation ? activation_token_from_options (options) : NULL;
          g_signal_emit_by_name (portal, "activated", shortcut_id, timestamp, activation_token);
        }
    }
}



static void
xfce_shortcuts_portal_deactivated (XfceDBusPortalGlobalShortcuts *shortcuts,
                                   const gchar *session_handle,
                                   const gchar *shortcut_id,
                                   guint64 timestamp,
                                   GVariant *options,
                                   XfceShortcutsPortal *portal)
{
  if (g_strcmp0 (session_handle, portal->session_handle) == 0)
    {
      Shortcut *shortcut = g_hash_table_lookup (portal->shortcuts, shortcut_id);
      if (shortcut != NULL)
        {
          const gchar *activation_token = shortcut->wants_activation ? activation_token_from_options (options) : NULL;
          g_signal_emit_by_name (portal, "deactivated", shortcut_id, timestamp, activation_token);
        }
    }
}



static gchar *
parse_shortcut (const gchar *trigger,
                GError **error)
{
  // Mappings from https://specifications.freedesktop.org/shortcuts/latest/
  const struct
  {
    GdkModifierType bit;
    const gchar *name;
  } mod_mapping[] = {
    { GDK_CONTROL_MASK, "CTRL" },
    { GDK_MOD1_MASK, "ALT" },
    { GDK_SHIFT_MASK, "SHIFT" },
    { GDK_SUPER_MASK | GDK_MOD4_MASK, "LOGO" },
    { GDK_MOD2_MASK, "NUM" },
  };

  guint key = 0;
  GdkModifierType modifiers = 0;
  gtk_accelerator_parse (trigger, &key, &modifiers);

  char key_name[64];
  if (key != 0
      && xkb_keysym_get_name ((xkb_keysym_t) key, key_name, sizeof (key_name)) > 0
      && !g_str_has_prefix (key_name, "0x"))
    {
      GString *portal_trigger = g_string_new ("");

      for (gsize i = 0; i < G_N_ELEMENTS (mod_mapping); ++i)
        {
          if ((modifiers & mod_mapping[i].bit) != 0)
            {
              g_string_append (portal_trigger, mod_mapping[i].name);
              g_string_append_c (portal_trigger, '+');

              modifiers &= ~mod_mapping[i].bit;
            }
        }

      if (modifiers != 0)
        {
          g_set_error_literal (error,
                               XFCE_SHORTCUTS_MANAGER_ERROR,
                               XFCE_SHORTCUTS_MANAGER_ERROR_INVALID,
                               _("Shortcut uses unsupported modifier(s); only Alt, Control, Shift, Super, and Num are supported"));
          g_string_free (portal_trigger, TRUE);
          return NULL;
        }
      else
        {
          g_string_append (portal_trigger, key_name);
          return g_string_free_and_steal (portal_trigger);
        }
    }
  else
    {
      g_set_error_literal (error,
                           XFCE_SHORTCUTS_MANAGER_ERROR,
                           XFCE_SHORTCUTS_MANAGER_ERROR_INVALID,
                           _("Invalid or unsupported trigger"));
      return NULL;
    }
}



static void
portal_bind_shortcuts_done (GObject *source,
                            GAsyncResult *result,
                            gpointer data)
{
  PortalRequest *request = data;
  GError *error = NULL;
  gchar *request_handle = NULL;

  if (!xfce_dbus_portal_global_shortcuts_call_bind_shortcuts_finish (XFCE_DBUS_PORTAL_GLOBAL_SHORTCUTS (source),
                                                                     &request_handle,
                                                                     result,
                                                                     &error))
    {
      portal_request_complete (request, 0, NULL, error);
      g_error_free (error);
    }

  g_free (request_handle);
  portal_request_unref (request);
}



static void
xfce_shortcuts_portal_shortcuts_bound (guint response,
                                       GVariant *results,
                                       GError *error,
                                       gpointer data)
{
  BindData *bind_data = data;

  if (error != NULL)
    {
      if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        {
          XfceShortcutsPortal *portal = XFCE_SHORTCUTS_PORTAL (bind_data->portal);
          portal->needs_commit = TRUE;
          g_signal_emit_by_name (portal, "error", NULL, error);
        }
    }
  else
    {
      XfceShortcutsPortal *portal = XFCE_SHORTCUTS_PORTAL (bind_data->portal);
      GVariant *assigned_shortcuts = g_variant_lookup_value (results, "shortcuts", G_VARIANT_TYPE ("a(sa{sv})"));
      GArray *bound_shortcuts = g_array_new (FALSE, TRUE, sizeof (BoundShortcut));

      g_array_set_clear_func (bound_shortcuts, (GDestroyNotify) bound_shortcut_clear);

      if (assigned_shortcuts != NULL)
        {
          GVariantIter iter;
          const gchar *assigned_id;
          GVariant *properties;

          g_variant_iter_init (&iter, assigned_shortcuts);
          while (g_variant_iter_next (&iter, "(&s@a{sv})", &assigned_id, &properties))
            {
              g_hash_table_remove (bind_data->sent_shortcut_ids, assigned_id);

              if (g_hash_table_contains (portal->shortcuts, assigned_id))
                {
                  const gchar *trigger_description = NULL;
                  g_variant_lookup (properties, "trigger_description", "&s", &trigger_description);

                  BoundShortcut bound = {
                    .shortcut_id = g_strdup (assigned_id),
                    .trigger_description = g_strdup (trigger_description),
                  };
                  g_array_append_val (bound_shortcuts, bound);
                }

              g_variant_unref (properties);
            }

          g_variant_unref (assigned_shortcuts);
        }

      GHashTableIter iter;
      gchar *shortcut_id;
      g_hash_table_iter_init (&iter, bind_data->sent_shortcut_ids);
      while (g_hash_table_iter_next (&iter, (gpointer *) &shortcut_id, NULL))
        {
          if (!g_hash_table_remove (portal->shortcuts, shortcut_id))
            g_hash_table_iter_remove (&iter);
        }

      for (gsize i = 0; i < bound_shortcuts->len; ++i)
        {
          BoundShortcut *bound = &g_array_index (bound_shortcuts, BoundShortcut, i);
          g_signal_emit_by_name (portal, "bound", bound->shortcut_id, bound->trigger_description);
        }

      if (g_hash_table_size (bind_data->sent_shortcut_ids) > 0)
        {
          GError *error1 = g_error_new_literal (XFCE_SHORTCUTS_MANAGER_ERROR,
                                                XFCE_SHORTCUTS_MANAGER_ERROR_BIND_FAILED,
                                                _("Portal refused shortcut binding"));

          g_hash_table_iter_init (&iter, bind_data->sent_shortcut_ids);
          while (g_hash_table_iter_next (&iter, (gpointer *) &shortcut_id, NULL))
            g_signal_emit_by_name (portal, "error", shortcut_id, error1);

          g_error_free (error1);
        }

      g_array_free (bound_shortcuts, TRUE);
      g_variant_unref (results);
    }

  bind_data_free (bind_data);
}



static void
xfce_shortcuts_portal_bind_shortcuts (BindData *bind_data,
                                      const gchar *parent_window_id)
{
  XfceShortcutsPortal *portal = XFCE_SHORTCUTS_PORTAL (bind_data->portal);
  GVariantBuilder shortcutsv;
  GVariantBuilder options;
  GHashTableIter iter;
  gpointer key;
  gpointer value;
  gchar *token = NULL;

  PortalRequest *request = portal_request_begin (portal,
                                                 xfce_shortcuts_portal_shortcuts_bound,
                                                 bind_data,
                                                 &token);
  if (request != NULL)
    {
      g_variant_builder_init (&shortcutsv, G_VARIANT_TYPE ("a(sa{sv})"));
      g_hash_table_iter_init (&iter, portal->shortcuts);

      while (g_hash_table_iter_next (&iter, &key, &value))
        {
          const gchar *shortcut_id = key;
          const Shortcut *shortcut = value;
          GVariantBuilder properties;

          g_variant_builder_init (&properties, G_VARIANT_TYPE_VARDICT);
          g_variant_builder_add (&properties, "{sv}", "description", g_variant_new_string (shortcut->description));
          g_variant_builder_add (&properties, "{sv}", "preferred_trigger", g_variant_new_string (shortcut->portal_trigger));
          g_variant_builder_add (&shortcutsv, "(sa{sv})", shortcut_id, &properties);

          g_hash_table_add (bind_data->sent_shortcut_ids, g_strdup (shortcut_id));
        }

      g_variant_builder_init (&options, G_VARIANT_TYPE_VARDICT);
      g_variant_builder_add (&options, "{sv}", "handle_token", g_variant_new_string (token));

      xfce_dbus_portal_global_shortcuts_call_bind_shortcuts (portal->shortcuts_service,
                                                             portal->session_handle,
                                                             g_variant_builder_end (&shortcutsv),
                                                             parent_window_id != NULL ? parent_window_id : "",
                                                             g_variant_builder_end (&options),
                                                             portal->cancellable,
                                                             portal_bind_shortcuts_done,
                                                             portal_request_ref (request));
      g_free (token);
    }
}



#ifdef ENABLE_WAYLAND
static void
wayland_parent_disconnect_unrealize (BindData *bind_data)
{
  if (bind_data->unrealize_id != 0 && bind_data->parent != NULL)
    {
      g_clear_signal_handler (&bind_data->unrealize_id, bind_data->parent);
    }
}



static void
wayland_parent_disconnect_signals (BindData *bind_data)
{
  wayland_parent_disconnect_unrealize (bind_data);

  if (bind_data->cancelled_id != 0 && bind_data->cancellable != NULL)
    {
      gulong cancelled_id = bind_data->cancelled_id;
      bind_data->cancelled_id = 0;
      g_cancellable_disconnect (bind_data->cancellable, cancelled_id);
    }
}



static void
wayland_parent_unrealized (GtkWidget *widget,
                           gpointer data)
{
  BindData *bind_data = data;

  wayland_parent_disconnect_signals (bind_data);

  GdkWindow *window = gtk_widget_get_window (widget);
  if (window != NULL)
    gdk_wayland_window_unexport_handle (window);

  g_clear_object (&bind_data->parent);
  xfce_shortcuts_portal_bind_shortcuts (bind_data, NULL);
}



static void
wayland_parent_export_cancelled (GCancellable *cancellable,
                                 gpointer data)
{
  BindData *bind_data = data;

  bind_data->cancelled_id = 0;
  wayland_parent_disconnect_unrealize (bind_data);

  if (bind_data->parent != NULL)
    {
      GdkWindow *window = gtk_widget_get_window (GTK_WIDGET (bind_data->parent));
      if (window != NULL)
        gdk_wayland_window_unexport_handle (window);
    }

  bind_data_free (bind_data);
}



static void
xfce_shortcuts_portal_wayland_parent_exported (GdkWindow *window,
                                               const gchar *exported_id,
                                               gpointer data)
{
  BindData *bind_data = data;
  bind_data->wayland_unexport_window = TRUE;

  wayland_parent_disconnect_signals (bind_data);

  gchar *parent_id = exported_id != NULL ? g_strconcat ("wayland:", exported_id, NULL) : NULL;
  xfce_shortcuts_portal_bind_shortcuts (bind_data, parent_id);
  g_free (parent_id);
}
#endif



static gboolean
handle_parent_window_for_bind (BindData *bind_data)
{
  if (bind_data->parent != NULL)
    {
#if defined(ENABLE_X11) || defined(ENABLE_WAYLAND)
      GdkDisplay *display = gtk_widget_get_display (GTK_WIDGET (bind_data->parent));
      GdkWindow *window = gtk_widget_get_window (GTK_WIDGET (bind_data->parent));
#endif

#ifdef ENABLE_X11
      if (window != NULL && GDK_IS_X11_DISPLAY (display))
        {
          Window xid = gdk_x11_window_get_xid (window);
          gchar *parent_id = xid != None ? g_strdup_printf ("x11:%lx", xid) : NULL;
          xfce_shortcuts_portal_bind_shortcuts (bind_data, parent_id);
          g_free (parent_id);
          return TRUE;
        }
#endif

#ifdef ENABLE_WAYLAND
      if (window != NULL && GDK_IS_WAYLAND_DISPLAY (display))
        {
          bind_data->cancellable = g_object_ref (bind_data->portal->cancellable);
          if (gdk_wayland_window_export_handle (window,
                                                xfce_shortcuts_portal_wayland_parent_exported,
                                                bind_data,
                                                NULL))
            {
              bind_data->unrealize_id = g_signal_connect (bind_data->parent,
                                                          "unrealize",
                                                          G_CALLBACK (wayland_parent_unrealized),
                                                          bind_data);
              gulong cancelled_id = g_cancellable_connect (bind_data->cancellable,
                                                           G_CALLBACK (wayland_parent_export_cancelled),
                                                           bind_data,
                                                           NULL);
              if (cancelled_id != 0)
                bind_data->cancelled_id = cancelled_id;

              return TRUE;
            }
          else
            g_clear_object (&bind_data->cancellable);
        }
#endif
    }

  return FALSE;
}



static void
xfce_shortcuts_portal_session_ready (guint response,
                                     GVariant *results,
                                     GError *error,
                                     gpointer data)
{
  BindData *bind_data = data;

  if (error != NULL)
    {
      if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        {
          XfceShortcutsPortal *portal = XFCE_SHORTCUTS_PORTAL (bind_data->portal);
          portal->needs_commit = TRUE;
          g_signal_emit_by_name (portal, "error", NULL, error);
        }
      bind_data_free (bind_data);
    }
  else
    {
      XfceShortcutsPortal *portal = XFCE_SHORTCUTS_PORTAL (bind_data->portal);
      const gchar *session_handle = NULL;

      if (g_variant_lookup (results, "session_handle", "&s", &session_handle))
        {
          portal->session_handle = g_strdup (session_handle);
          if (!handle_parent_window_for_bind (bind_data))
            xfce_shortcuts_portal_bind_shortcuts (bind_data, NULL);
        }
      else
        {
          GError *error1 = g_error_new_literal (XFCE_SHORTCUTS_MANAGER_ERROR,
                                                XFCE_SHORTCUTS_MANAGER_ERROR_UNKNOWN,
                                                _("The portal did not return a session handle"));
          portal->needs_commit = TRUE;
          g_signal_emit_by_name (portal, "error", NULL, error1);
          g_error_free (error1);
          bind_data_free (bind_data);
        }

      g_variant_unref (results);
    }
}



static void
portal_create_session_done (GObject *source,
                            GAsyncResult *result,
                            gpointer data)
{
  PortalRequest *request = data;
  GError *error = NULL;
  gchar *request_handle = NULL;

  if (!xfce_dbus_portal_global_shortcuts_call_create_session_finish (XFCE_DBUS_PORTAL_GLOBAL_SHORTCUTS (source),
                                                                     &request_handle,
                                                                     result,
                                                                     &error))
    {
      portal_request_complete (request, 0, NULL, error);
      g_error_free (error);
    }

  g_free (request_handle);
  portal_request_unref (request);
}



static void
xfce_shortcuts_portal_create_session (BindData *bind_data)
{
  XfceShortcutsPortal *portal = XFCE_SHORTCUTS_PORTAL (bind_data->portal);
  GVariantBuilder options;
  gchar *token = NULL;

  PortalRequest *request = portal_request_begin (portal,
                                                 xfce_shortcuts_portal_session_ready,
                                                 bind_data,
                                                 &token);
  if (request != NULL)
    {
      g_variant_builder_init (&options, G_VARIANT_TYPE_VARDICT);
      g_variant_builder_add (&options, "{sv}", "handle_token", g_variant_new_string (token));
      g_variant_builder_add (&options, "{sv}", "session_handle_token", g_variant_new_string (token));

      xfce_dbus_portal_global_shortcuts_call_create_session (portal->shortcuts_service,
                                                             g_variant_builder_end (&options),
                                                             portal->cancellable,
                                                             portal_create_session_done,
                                                             portal_request_ref (request));
      g_free (token);
    }
}



static void
xfce_shortcuts_portal_start_session (XfceShortcutsPortal *portal,
                                     GtkWindow *parent)
{
  if (g_hash_table_size (portal->shortcuts) > 0)
    {
      BindData *bind_data = g_new0 (BindData, 1);
      bind_data->portal = portal;
      bind_data->sent_shortcut_ids = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
      bind_data->parent = GTK_IS_WINDOW (parent) ? g_object_ref (parent) : NULL;
      xfce_shortcuts_portal_create_session (bind_data);
    }
}



static void
xfce_shortcuts_portal_close_session (XfceShortcutsPortal *portal)
{
  g_cancellable_cancel (portal->cancellable);
  g_object_unref (portal->cancellable);
  portal->cancellable = g_cancellable_new ();

  if (portal->session_handle != NULL)
    {
      gchar *owner = g_dbus_proxy_get_name_owner (G_DBUS_PROXY (portal->shortcuts_service));
      XfceDBusPortalSession *session = NULL;

      if (owner != NULL)
        session = xfce_dbus_portal_session_proxy_new_sync (portal->connection,
                                                           G_DBUS_PROXY_FLAGS_DO_NOT_LOAD_PROPERTIES
                                                             | G_DBUS_PROXY_FLAGS_DO_NOT_CONNECT_SIGNALS,
                                                           owner,
                                                           portal->session_handle,
                                                           NULL,
                                                           NULL);
      if (session != NULL)
        {
          xfce_dbus_portal_session_call_close (session, NULL, NULL, NULL);
          g_object_unref (session);
        }
      g_free (owner);
      g_clear_pointer (&portal->session_handle, g_free);
    }
}



static void
xfce_shortcuts_portal_registered (GObject *source,
                                  GAsyncResult *result,
                                  gpointer data)
{
  XfceShortcutsPortal *portal = data;
  GError *error = NULL;

  /* Portals older than 1.19.4 have no Registry: go on without an app ID */
  if (xfce_dbus_host_portal_registry_call_register_finish (XFCE_DBUS_HOST_PORTAL_REGISTRY (source), result, &error)
      || g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD)
      || g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_INTERFACE))
    {
      portal->registered = TRUE;
      if (portal->needs_commit)
        xfce_shortcuts_portal_commit_now (portal);
    }
  else if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    g_signal_emit_by_name (portal, "error", NULL, error);

  if (error != NULL)
    g_error_free (error);
}



static void
xfce_shortcuts_portal_shortcuts_ready (GObject *source,
                                       GAsyncResult *result,
                                       gpointer data)
{
  GError *error = NULL;
  XfceDBusPortalGlobalShortcuts *shortcuts = xfce_dbus_portal_global_shortcuts_proxy_new_finish (result, &error);

  if (shortcuts != NULL)
    {
      XfceShortcutsPortal *portal = data;
      gchar *owner = g_dbus_proxy_get_name_owner (G_DBUS_PROXY (shortcuts));
      XfceDBusHostPortalRegistry *registry = NULL;

      portal->shortcuts_service = shortcuts;
      g_signal_connect (shortcuts, "activated", G_CALLBACK (xfce_shortcuts_portal_activated), portal);
      g_signal_connect (shortcuts, "deactivated", G_CALLBACK (xfce_shortcuts_portal_deactivated), portal);
      if (owner != NULL)
        {
          registry = xfce_dbus_host_portal_registry_proxy_new_sync (portal->connection,
                                                                    G_DBUS_PROXY_FLAGS_DO_NOT_LOAD_PROPERTIES
                                                                      | G_DBUS_PROXY_FLAGS_DO_NOT_CONNECT_SIGNALS,
                                                                    owner, PORTAL_PATH, NULL, NULL);

          if (registry != NULL)
            {
              const gchar *app_id = _xfce_shortcuts_manager_get_app_id (XFCE_SHORTCUTS_MANAGER (portal));
              xfce_dbus_host_portal_registry_call_register (registry,
                                                            app_id,
                                                            g_variant_new_array (G_VARIANT_TYPE ("{sv}"), NULL, 0),
                                                            portal->cancellable, xfce_shortcuts_portal_registered, portal);
              g_object_unref (registry);
            }

          g_free (owner);
        }
      else if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        {
          error = g_error_new_literal (G_DBUS_ERROR,
                                       G_DBUS_ERROR_NAME_HAS_NO_OWNER,
                                       _("The desktop portal is not running"));
          g_signal_emit_by_name (portal, "error", NULL, error);
          g_error_free (error);
        }
    }
  else
    {
      if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        g_signal_emit_by_name (data, "error", NULL, error);
      g_error_free (error);
    }
}



static void
xfce_shortcuts_portal_connected (GObject *source,
                                 GAsyncResult *result,
                                 gpointer data)
{
  GError *error = NULL;
  GDBusConnection *connection = g_dbus_connection_new_for_address_finish (result, &error);

  if (connection != NULL)
    {
      XfceShortcutsPortal *portal = data;

      portal->connection = connection;
      xfce_dbus_portal_global_shortcuts_proxy_new (connection, G_DBUS_PROXY_FLAGS_DO_NOT_LOAD_PROPERTIES,
                                                   PORTAL_BUS_NAME, PORTAL_PATH, portal->cancellable,
                                                   xfce_shortcuts_portal_shortcuts_ready, portal);
    }
  else
    {
      if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        g_signal_emit_by_name (data, "error", NULL, error);
      g_error_free (error);
    }
}



static void
xfce_shortcuts_portal_constructed (GObject *object)
{
  XfceShortcutsPortal *portal = XFCE_SHORTCUTS_PORTAL (object);
  gchar *address;

  G_OBJECT_CLASS (xfce_shortcuts_portal_parent_class)->constructed (object);

  address = g_dbus_address_get_for_bus_sync (G_BUS_TYPE_SESSION, NULL, NULL);
  if (address != NULL)
    g_dbus_connection_new_for_address (address,
                                       G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT
                                         | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
                                       NULL, portal->cancellable,
                                       xfce_shortcuts_portal_connected, portal);
  g_free (address);
}



static void
xfce_shortcuts_portal_dispose (GObject *object)
{
  XfceShortcutsPortal *portal = XFCE_SHORTCUTS_PORTAL (object);

  g_cancellable_cancel (portal->cancellable);
  xfce_shortcuts_portal_close_session (portal);
  if (portal->shortcuts_service != NULL)
    {
      g_signal_handlers_disconnect_by_data (portal->shortcuts_service, portal);
      g_clear_object (&portal->shortcuts_service);
    }
  g_clear_object (&portal->pending_parent);
  if (portal->connection != NULL)
    {
      g_dbus_connection_flush_sync (portal->connection, NULL, NULL);
      g_clear_object (&portal->connection);
    }

  G_OBJECT_CLASS (xfce_shortcuts_portal_parent_class)->dispose (object);
}



static void
xfce_shortcuts_portal_finalize (GObject *object)
{
  XfceShortcutsPortal *portal = XFCE_SHORTCUTS_PORTAL (object);

  g_hash_table_destroy (portal->shortcuts);
  g_clear_object (&portal->pending_parent);
  g_object_unref (portal->cancellable);

  G_OBJECT_CLASS (xfce_shortcuts_portal_parent_class)->finalize (object);
}



static void
xfce_shortcuts_portal_commit_now (XfceShortcutsPortal *portal)
{
  GtkWindow *parent;

  if (portal->needs_commit)
    {
      portal->needs_commit = FALSE;
      parent = g_steal_pointer (&portal->pending_parent);

      xfce_shortcuts_portal_close_session (portal);
      if (g_hash_table_size (portal->shortcuts) > 0)
        xfce_shortcuts_portal_start_session (portal, parent);

      if (parent != NULL)
        g_object_unref (parent);
    }
}



static gboolean
xfce_shortcuts_portal_add_shortcut (XfceShortcutsManager *manager,
                                    GdkSeat *seat,
                                    const gchar *shortcut_id,
                                    const gchar *description,
                                    const gchar *trigger,
                                    gboolean wants_activation,
                                    GError **error)
{
  XfceShortcutsPortal *portal = XFCE_SHORTCUTS_PORTAL (manager);
  gchar *portal_trigger = parse_shortcut (trigger, error);

  if (portal_trigger == NULL)
    return FALSE;
  else
    {
      Shortcut *existing = g_hash_table_lookup (portal->shortcuts, shortcut_id);

      if (existing == NULL
          || g_strcmp0 (existing->description, description) != 0
          || g_strcmp0 (existing->trigger, trigger) != 0
          || g_strcmp0 (existing->portal_trigger, portal_trigger) != 0)
        {
          Shortcut *shortcut = g_new0 (Shortcut, 1);
          shortcut->description = g_strdup (description);
          shortcut->trigger = g_strdup (trigger);
          shortcut->portal_trigger = portal_trigger;
          shortcut->wants_activation = wants_activation;
          g_hash_table_replace (portal->shortcuts, g_strdup (shortcut_id), shortcut);
          portal->needs_commit = TRUE;
        }
      else
        {
          if (existing->wants_activation != wants_activation)
            {
              existing->wants_activation = wants_activation;
              portal->needs_commit = TRUE;
            }
          g_free (portal_trigger);
        }

      return TRUE;
    }
}



static void
xfce_shortcuts_portal_remove_shortcut (XfceShortcutsManager *manager,
                                       const gchar *shortcut_id)
{
  XfceShortcutsPortal *portal = XFCE_SHORTCUTS_PORTAL (manager);

  if (g_hash_table_remove (portal->shortcuts, shortcut_id))
    portal->needs_commit = TRUE;
}



static void
xfce_shortcuts_portal_remove_all_shortcuts (XfceShortcutsManager *manager)
{
  XfceShortcutsPortal *portal = XFCE_SHORTCUTS_PORTAL (manager);

  if (g_hash_table_size (portal->shortcuts) > 0)
    {
      g_hash_table_remove_all (portal->shortcuts);
      portal->needs_commit = TRUE;
    }
}



static void
xfce_shortcuts_portal_commit (XfceShortcutsManager *manager,
                              GtkWindow *parent)
{
  XfceShortcutsPortal *portal = XFCE_SHORTCUTS_PORTAL (manager);

  if (portal->needs_commit)
    {
      g_clear_object (&portal->pending_parent);
      portal->pending_parent = parent != NULL ? g_object_ref (parent) : NULL;

      if (portal->registered)
        xfce_shortcuts_portal_commit_now (portal);
    }
}



static void
wayland_unexport_window (gpointer data)
{
  GtkWidget *parent = GTK_WIDGET (data);
#ifdef ENABLE_WAYLAND
  GdkWindow *window = gtk_widget_get_window (parent);
  if (window != NULL)
    gdk_wayland_window_unexport_handle (window);
#endif
  g_object_unref (parent);
}



static void
bind_data_free (BindData *bind_data)
{
  g_clear_object (&bind_data->cancellable);

  if (bind_data->wayland_unexport_window && bind_data->parent != NULL)
    {
      // We might be called from inside GDK's export callback, and calling
      // `gdk_wayland_window_unexport_handle()` from there is not safe.
      g_idle_add_once (wayland_unexport_window, bind_data->parent);
    }
  else
    g_clear_object (&bind_data->parent);

  g_hash_table_destroy (bind_data->sent_shortcut_ids);
  g_free (bind_data);
}



static void
bound_shortcut_clear (BoundShortcut *bound)
{
  g_clear_pointer (&bound->shortcut_id, g_free);
  g_clear_pointer (&bound->trigger_description, g_free);
}



static void
shortcut_free (Shortcut *shortcut)
{
  if (shortcut != NULL)
    {
      g_free (shortcut->description);
      g_free (shortcut->trigger);
      g_free (shortcut->portal_trigger);
      g_free (shortcut);
    }
}



static void
portal_request_complete (PortalRequest *request,
                         guint response,
                         GVariant *results,
                         GError *error)
{
  if (request->completed)
    {
      if (results != NULL)
        g_variant_unref (results);
    }
  else
    {
      request->completed = TRUE;

      if (request->request_proxy != NULL)
        {
          g_signal_handlers_disconnect_by_data (request->request_proxy, request);
          g_clear_object (&request->request_proxy);
        }

      if (request->cancelled_id != 0 && request->cancellable != NULL)
        {
          gulong cancelled_id = request->cancelled_id;
          request->cancelled_id = 0;
          g_cancellable_disconnect (request->cancellable, cancelled_id);
        }

      g_clear_object (&request->cancellable);

      request->callback (response, results, error, request->user_data);
      portal_request_unref (request);
    }
}



static void
portal_request_response (XfceDBusPortalRequest *request_proxy,
                         guint response,
                         GVariant *results,
                         gpointer data)
{
  PortalRequest *request = data;

  if (response == RESPONSE_SUCCESS)
    portal_request_complete (request, response, g_variant_ref (results), NULL);
  else
    {
      GError *error;

      if (response == RESPONSE_CANCELLED)
        {
          error = g_error_new_literal (G_IO_ERROR,
                                       G_IO_ERROR_CANCELLED,
                                       _("The portal request was cancelled"));
        }
      else
        {
          error = g_error_new (G_IO_ERROR,
                               G_IO_ERROR_FAILED,
                               _("The portal refused the request (response %u)"),
                               response);
        }

      portal_request_complete (request, response, NULL, error);
      g_error_free (error);
    }
}



static PortalRequest *
portal_request_ref (PortalRequest *request)
{
  g_atomic_ref_count_inc (&request->ref_count);
  return request;
}



static void
portal_request_free (PortalRequest *request)
{
  if (request->request_proxy != NULL)
    {
      g_signal_handlers_disconnect_by_data (request->request_proxy, request);
      g_clear_object (&request->request_proxy);
    }

  if (request->cancelled_id != 0 && request->cancellable != NULL)
    {
      gulong cancelled_id = request->cancelled_id;
      request->cancelled_id = 0;
      g_cancellable_disconnect (request->cancellable, cancelled_id);
    }

  g_clear_object (&request->cancellable);
  g_free (request);
}



static void
portal_request_unref (PortalRequest *request)
{
  if (g_atomic_ref_count_dec (&request->ref_count))
    portal_request_free (request);
}



static void
portal_request_cancelled (GCancellable *cancellable,
                          gpointer data)
{
  PortalRequest *request = data;

  request->cancelled_id = 0;

  GError *error = NULL;
  if (g_cancellable_set_error_if_cancelled (cancellable, &error))
    {
      portal_request_complete (request, 0, NULL, error);
      g_error_free (error);
    }
}



static PortalRequest *
portal_request_begin (XfceShortcutsPortal *portal,
                      XfceShortcutsPortalRequestCallback callback,
                      gpointer user_data,
                      gchar **token_out)
{
  GError *error = NULL;

  if (g_cancellable_set_error_if_cancelled (portal->cancellable, &error))
    goto out_err;

  gchar *owner = g_dbus_proxy_get_name_owner (G_DBUS_PROXY (portal->shortcuts_service));
  if (owner == NULL)
    {
      error = g_error_new_literal (G_DBUS_ERROR,
                                   G_DBUS_ERROR_NAME_HAS_NO_OWNER,
                                   _("The desktop portal is not running"));
      goto out_err;
    }

  gchar *sender = g_strdup (g_dbus_connection_get_unique_name (portal->connection) + 1);
  gchar *token = g_strdup_printf ("xfce%u", ++portal->token);
  gchar *path;

  g_strdelimit (sender, ".", '_');
  path = g_strdup_printf (PORTAL_PATH "/request/%s/%s", sender, token);
  g_free (sender);

  XfceDBusPortalRequest *request_proxy = xfce_dbus_portal_request_proxy_new_sync (portal->connection,
                                                                                  G_DBUS_PROXY_FLAGS_DO_NOT_LOAD_PROPERTIES,
                                                                                  owner,
                                                                                  path,
                                                                                  NULL,
                                                                                  NULL);
  g_free (path);
  g_free (owner);

  if (request_proxy == NULL)
    {
      g_free (token);
      error = g_error_new_literal (G_IO_ERROR, G_IO_ERROR_FAILED, _("Failed to create portal request"));
      goto out_err;
    }

  PortalRequest *request = g_new0 (PortalRequest, 1);
  g_atomic_ref_count_init (&request->ref_count);
  request->request_proxy = request_proxy;
  request->cancellable = g_object_ref (portal->cancellable);
  request->callback = callback;
  request->user_data = user_data;

  g_signal_connect (request_proxy, "response", G_CALLBACK (portal_request_response), request);

  gulong cancelled_id = g_cancellable_connect (request->cancellable,
                                               G_CALLBACK (portal_request_cancelled),
                                               portal_request_ref (request),
                                               (GDestroyNotify) portal_request_unref);
  if (cancelled_id == 0)
    {
      g_free (token);
      request = NULL;
    }
  else
    {
      request->cancelled_id = cancelled_id;
      *token_out = token;
    }

  return request;

out_err:
  callback (0, NULL, error, user_data);
  g_error_free (error);
  return NULL;
}



XfceShortcutsManager *
_xfce_shortcuts_portal_new (const gchar *app_id,
                            GError **error)
{
  return g_object_new (XFCE_TYPE_SHORTCUTS_PORTAL,
                       "app-id", app_id,
                       NULL);
}
