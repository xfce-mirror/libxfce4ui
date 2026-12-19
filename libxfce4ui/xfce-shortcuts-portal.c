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

#include "xfce-shortcuts-portal.h"
#include "xfce-shortcuts-portal-dbus.h"

#define PORTAL_BUS_NAME "org.freedesktop.portal.Desktop"
#define PORTAL_PATH "/org/freedesktop/portal/desktop"



static void
xfce_shortcuts_portal_constructed (GObject *object);
static void
xfce_shortcuts_portal_dispose (GObject *object);
static void
xfce_shortcuts_portal_finalize (GObject *object);

static void
xfce_shortcuts_portal_response (XfceDBusPortalRequest *request,
                                guint response,
                                GVariant *results,
                                XfceShortcutsPortal *portal);

static void
xfce_shortcuts_portal_sync_shortcuts (XfceShortcutsManager *manager);


enum
{
  RESPONSE_SUCCESS,
  RESPONSE_CANCELLED,
  RESPONSE_OTHER,
};

struct _XfceShortcutsPortal
{
  XfceShortcutsManager parent;

  GCancellable *cancellable;
  GDBusConnection *connection;
  XfceDBusPortalGlobalShortcuts *shortcuts;
  XfceDBusPortalRequest *request;
  gchar *session_handle;
  gboolean registered;
  guint token;
};



G_DEFINE_FINAL_TYPE (XfceShortcutsPortal, xfce_shortcuts_portal, XFCE_TYPE_SHORTCUTS_MANAGER)



static void
xfce_shortcuts_portal_class_init (XfceShortcutsPortalClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->constructed = xfce_shortcuts_portal_constructed;
  object_class->dispose = xfce_shortcuts_portal_dispose;
  object_class->finalize = xfce_shortcuts_portal_finalize;

  XfceShortcutsManagerClass *shortcuts_manager_class = XFCE_SHORTCUTS_MANAGER_CLASS (klass);
  shortcuts_manager_class->sync_shortcuts = xfce_shortcuts_portal_sync_shortcuts;
}



static void
xfce_shortcuts_portal_init (XfceShortcutsPortal *portal)
{
  portal->cancellable = g_cancellable_new ();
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
    g_signal_emit_by_name (portal, "activated", shortcut_id);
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
    g_signal_emit_by_name (portal, "deactivated", shortcut_id);
}



static void
xfce_shortcuts_portal_report (XfceShortcutsPortal *portal,
                              GError *error)
{
  if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    g_signal_emit_by_name (portal, "error", error);
  g_error_free (error);
}



static void
xfce_shortcuts_portal_call_done (GObject *source,
                                 GAsyncResult *result,
                                 gpointer data)
{
  GError *error = NULL;
  GVariant *ret = g_dbus_proxy_call_finish (G_DBUS_PROXY (source), result, &error);

  if (ret != NULL)
    g_variant_unref (ret);
  else
    xfce_shortcuts_portal_report (data, error);
}



static gchar *
xfce_shortcuts_portal_watch_request (XfceShortcutsPortal *portal)
{
  gchar *owner = g_dbus_proxy_get_name_owner (G_DBUS_PROXY (portal->shortcuts));
  gchar *sender = g_strdup (g_dbus_connection_get_unique_name (portal->connection) + 1);
  gchar *token = g_strdup_printf ("xfce%u", ++portal->token);
  gchar *path;

  g_strdelimit (sender, ".", '_');
  path = g_strdup_printf (PORTAL_PATH "/request/%s/%s", sender, token);
  if (owner != NULL)
    portal->request = xfce_dbus_portal_request_proxy_new_sync (portal->connection,
                                                               G_DBUS_PROXY_FLAGS_DO_NOT_LOAD_PROPERTIES,
                                                               owner, path, NULL, NULL);
  if (portal->request != NULL)
    g_signal_connect (portal->request, "response", G_CALLBACK (xfce_shortcuts_portal_response), portal);
  else
    g_clear_pointer (&token, g_free);
  g_free (path);
  g_free (sender);
  g_free (owner);

  return token;
}



static gchar *
parse_shortcut (const XfceGlobalShortcut *shortcut)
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
  gtk_accelerator_parse (shortcut->trigger, &key, &modifiers);

  char key_name[64];
  if (key != 0
      && xkb_keysym_get_name ((xkb_keysym_t) key, key_name, sizeof (key_name)) > 0
      && !g_str_has_prefix (key_name, "0x"))
    {
      GString *trigger = g_string_new ("");

      for (gsize i = 0; i < G_N_ELEMENTS (mod_mapping); ++i)
        {
          if ((modifiers & mod_mapping[i].bit) != 0)
            {
              g_string_append (trigger, mod_mapping[i].name);
              g_string_append_c (trigger, '+');

              modifiers &= ~mod_mapping[i].bit;
            }
        }

      if (modifiers != 0)
        {
          g_message ("Shortcut \"%s\" uses unsupported modifier(s) 0x%08x; skipping", shortcut->id, modifiers);
          return g_string_free (trigger, TRUE);
        }
      else
        {
          g_string_append (trigger, key_name);
          return g_string_free_and_steal (trigger);
        }
    }
  else
    {
      g_message ("Unable to parse shortcut trigger \"%s\" for ID \"%s\"", shortcut->trigger, shortcut->id);
      return NULL;
    }
}



static void
xfce_shortcuts_portal_bind_shortcuts (XfceShortcutsPortal *portal)
{
  GVariantBuilder shortcutsv;
  GVariantBuilder options;
  gchar *token = xfce_shortcuts_portal_watch_request (portal);

  const XfceGlobalShortcut *const *shortcuts = _xfce_shortcuts_manager_get_shortcuts (XFCE_SHORTCUTS_MANAGER (portal));

  g_variant_builder_init (&shortcutsv, G_VARIANT_TYPE ("a(sa{sv})"));
  for (gsize i = 0; shortcuts[i] != NULL; ++i)
    {
      const XfceGlobalShortcut *shortcut = shortcuts[i];
      gchar *trigger = parse_shortcut (shortcut);

      if (trigger != NULL)
        {
          GVariantBuilder properties;

          g_variant_builder_init (&properties, G_VARIANT_TYPE_VARDICT);
          g_variant_builder_add (&properties, "{sv}", "description", g_variant_new_string (!xfce_str_is_empty (shortcut->description) ? shortcut->description : shortcut->trigger));
          g_variant_builder_add (&properties, "{sv}", "preferred_trigger", g_variant_new_take_string (trigger));
          g_variant_builder_add (&shortcutsv, "(sa{sv})", shortcut->id, &properties);
        }
    }
  g_variant_builder_init (&options, G_VARIANT_TYPE_VARDICT);
  if (token != NULL)
    g_variant_builder_add (&options, "{sv}", "handle_token", g_variant_new_string (token));
  xfce_dbus_portal_global_shortcuts_call_bind_shortcuts (portal->shortcuts, portal->session_handle,
                                                         g_variant_builder_end (&shortcutsv), "",
                                                         g_variant_builder_end (&options),
                                                         portal->cancellable, xfce_shortcuts_portal_call_done, portal);
  g_free (token);
}



static void
xfce_shortcuts_portal_response (XfceDBusPortalRequest *request,
                                guint response,
                                GVariant *results,
                                XfceShortcutsPortal *portal)
{
  const gchar *session_handle;

  g_signal_handlers_disconnect_by_data (portal->request, portal);
  g_clear_object (&portal->request);

  if (response != RESPONSE_SUCCESS)
    xfce_shortcuts_portal_report (portal, g_error_new (G_IO_ERROR, response == RESPONSE_CANCELLED ? G_IO_ERROR_PERMISSION_DENIED : G_IO_ERROR_FAILED,
                                                       _("The portal refused the request (response %u)"), response));
  else if (portal->session_handle == NULL && g_variant_lookup (results, "session_handle", "&s", &session_handle))
    {
      portal->session_handle = g_strdup (session_handle);
      xfce_shortcuts_portal_bind_shortcuts (portal);
    }
}



static void
xfce_shortcuts_portal_start_session (XfceShortcutsPortal *portal)
{
  gchar *token = NULL;

  const XfceGlobalShortcut *const *shortcuts = _xfce_shortcuts_manager_get_shortcuts (XFCE_SHORTCUTS_MANAGER (portal));

  if (shortcuts != NULL && shortcuts[0] != NULL)
    token = xfce_shortcuts_portal_watch_request (portal);
  if (token != NULL)
    {
      GVariantBuilder options;

      g_variant_builder_init (&options, G_VARIANT_TYPE_VARDICT);
      g_variant_builder_add (&options, "{sv}", "handle_token", g_variant_new_string (token));
      g_variant_builder_add (&options, "{sv}", "session_handle_token", g_variant_new_string (token));
      xfce_dbus_portal_global_shortcuts_call_create_session (portal->shortcuts, g_variant_builder_end (&options),
                                                             portal->cancellable, xfce_shortcuts_portal_call_done, portal);
    }
  g_free (token);
}



static void
xfce_shortcuts_portal_close_session (XfceShortcutsPortal *portal)
{
  if (portal->request != NULL)
    {
      g_signal_handlers_disconnect_by_data (portal->request, portal);
      g_clear_object (&portal->request);
    }

  if (portal->session_handle != NULL)
    {
      gchar *owner = g_dbus_proxy_get_name_owner (G_DBUS_PROXY (portal->shortcuts));
      XfceDBusPortalSession *session = NULL;

      if (owner != NULL)
        session = xfce_dbus_portal_session_proxy_new_sync (portal->connection,
                                                           G_DBUS_PROXY_FLAGS_DO_NOT_LOAD_PROPERTIES
                                                             | G_DBUS_PROXY_FLAGS_DO_NOT_CONNECT_SIGNALS,
                                                           owner, portal->session_handle, NULL, NULL);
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
      g_clear_error (&error);
      portal->registered = TRUE;
      xfce_shortcuts_portal_start_session (portal);
    }
  else
    xfce_shortcuts_portal_report (portal, error);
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

      portal->shortcuts = shortcuts;
      g_signal_connect (shortcuts, "activated", G_CALLBACK (xfce_shortcuts_portal_activated), portal);
      g_signal_connect (shortcuts, "deactivated", G_CALLBACK (xfce_shortcuts_portal_deactivated), portal);
      if (owner != NULL)
        registry = xfce_dbus_host_portal_registry_proxy_new_sync (portal->connection,
                                                                  G_DBUS_PROXY_FLAGS_DO_NOT_LOAD_PROPERTIES
                                                                    | G_DBUS_PROXY_FLAGS_DO_NOT_CONNECT_SIGNALS,
                                                                  owner, PORTAL_PATH, NULL, NULL);
      else
        xfce_shortcuts_portal_report (portal, g_error_new_literal (G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER,
                                                                   _("The desktop portal is not running")));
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
  else
    xfce_shortcuts_portal_report (data, error);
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
    xfce_shortcuts_portal_report (data, error);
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
  if (portal->shortcuts != NULL)
    {
      xfce_shortcuts_portal_close_session (portal);
      g_signal_handlers_disconnect_by_data (portal->shortcuts, portal);
      g_clear_object (&portal->shortcuts);
    }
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

  g_object_unref (portal->cancellable);

  G_OBJECT_CLASS (xfce_shortcuts_portal_parent_class)->finalize (object);
}



static void
xfce_shortcuts_portal_sync_shortcuts (XfceShortcutsManager *manager)
{
  XfceShortcutsPortal *portal = XFCE_SHORTCUTS_PORTAL (manager);

  if (portal->registered)
    {
      xfce_shortcuts_portal_close_session (portal);
      xfce_shortcuts_portal_start_session (portal);
    }
}



XfceShortcutsManager *
_xfce_shortcuts_portal_new (const gchar *app_id)
{
  return g_object_new (XFCE_TYPE_SHORTCUTS_PORTAL,
                       "app-id", app_id,
                       NULL);
}
