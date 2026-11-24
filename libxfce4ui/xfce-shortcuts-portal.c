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

/**
 * SECTION:xfce-shortcuts-portal
 * @title: XfceShortcutsPortal
 * @short_description: global keyboard shortcuts through the desktop portal
 * @include: libxfce4ui/libxfce4ui.h
 *
 * #XfceShortcutsPortal registers shortcuts through the
 * org.freedesktop.portal.GlobalShortcuts portal and emits
 * #XfceShortcutsPortal::activated when one of them is pressed. This is
 * useful on Wayland, where applications cannot grab keys themselves.
 *
 * Each instance uses its own session bus connection, so several
 * instances in the same process, e.g. panel plugins, can register with
 * different application IDs.
 *
 * Since: 4.21.10
 **/

#include <libxfce4util/libxfce4util.h>

#include "xfce-shortcuts-portal.h"
#include "xfce-shortcuts-portal-dbus.h"
#include "libxfce4ui-visibility.h"

#define PORTAL_BUS_NAME "org.freedesktop.portal.Desktop"
#define PORTAL_PATH "/org/freedesktop/portal/desktop"



static void
xfce_shortcuts_portal_get_property (GObject *object,
                                    guint prop_id,
                                    GValue *value,
                                    GParamSpec *pspec);
static void
xfce_shortcuts_portal_set_property (GObject *object,
                                    guint prop_id,
                                    const GValue *value,
                                    GParamSpec *pspec);
static void
xfce_shortcuts_portal_constructed (GObject *object);
static void
xfce_shortcuts_portal_dispose (GObject *object);
static void
xfce_shortcuts_portal_finalize (GObject *object);



enum
{
  PROP_0,
  PROP_APP_ID,
};

enum
{
  RESPONSE_SUCCESS,
  RESPONSE_CANCELLED,
  RESPONSE_OTHER,
};

enum
{
  ACTIVATED,
  ERROR,
  LAST_SIGNAL,
};

struct _XfceShortcutsPortal
{
  GObject parent;

  gchar *app_id;
  gchar **ids;
  gchar **triggers;
  GCancellable *cancellable;
  GDBusConnection *connection;
  XfceDBusPortalGlobalShortcuts *shortcuts;
  XfceDBusPortalRequest *request;
  gchar *session_handle;
  gboolean registered;
  guint token;
};

static guint portal_signals[LAST_SIGNAL];



G_DEFINE_FINAL_TYPE (XfceShortcutsPortal, xfce_shortcuts_portal, G_TYPE_OBJECT)



static void
xfce_shortcuts_portal_class_init (XfceShortcutsPortalClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->get_property = xfce_shortcuts_portal_get_property;
  object_class->set_property = xfce_shortcuts_portal_set_property;
  object_class->constructed = xfce_shortcuts_portal_constructed;
  object_class->dispose = xfce_shortcuts_portal_dispose;
  object_class->finalize = xfce_shortcuts_portal_finalize;

  /**
   * XfceShortcutsPortal:app-id:
   *
   * The application ID registered with the portal. It should match
   * the name of an installed desktop file, without the ".desktop"
   * suffix.
   *
   * Since: 4.21.10
   **/
  g_object_class_install_property (object_class, PROP_APP_ID,
                                   g_param_spec_string ("app-id", NULL, NULL, NULL,
                                                        G_PARAM_READWRITE
                                                          | G_PARAM_CONSTRUCT_ONLY
                                                          | G_PARAM_STATIC_STRINGS));

  /**
   * XfceShortcutsPortal::activated:
   * @portal: the #XfceShortcutsPortal
   * @id: the ID of the shortcut that was pressed, as given to
   *      xfce_shortcuts_portal_set_shortcuts()
   *
   * Emitted when one of the registered shortcuts is pressed.
   *
   * Since: 4.21.10
   **/
  portal_signals[ACTIVATED] = g_signal_new ("activated",
                                            G_TYPE_FROM_CLASS (klass),
                                            G_SIGNAL_RUN_LAST,
                                            0, NULL, NULL, NULL,
                                            G_TYPE_NONE, 1, G_TYPE_STRING);

  /**
   * XfceShortcutsPortal::error:
   * @portal: the #XfceShortcutsPortal
   * @error: what went wrong
   *
   * Emitted when the shortcuts could not be registered, for example because
   * the portal is not running or refused the session.
   *
   * Since: 4.21.10
   **/
  portal_signals[ERROR] = g_signal_new ("error",
                                        G_TYPE_FROM_CLASS (klass),
                                        G_SIGNAL_RUN_LAST,
                                        0, NULL, NULL, NULL,
                                        G_TYPE_NONE, 1, G_TYPE_ERROR | G_SIGNAL_TYPE_STATIC_SCOPE);
}



static void
xfce_shortcuts_portal_init (XfceShortcutsPortal *portal)
{
  portal->cancellable = g_cancellable_new ();
}



static void
xfce_shortcuts_portal_get_property (GObject *object,
                                    guint prop_id,
                                    GValue *value,
                                    GParamSpec *pspec)
{
  XfceShortcutsPortal *portal = XFCE_SHORTCUTS_PORTAL (object);

  switch (prop_id)
    {
    case PROP_APP_ID:
      g_value_set_string (value, portal->app_id);
      break;

    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
      break;
    }
}



static void
xfce_shortcuts_portal_set_property (GObject *object,
                                    guint prop_id,
                                    const GValue *value,
                                    GParamSpec *pspec)
{
  XfceShortcutsPortal *portal = XFCE_SHORTCUTS_PORTAL (object);

  switch (prop_id)
    {
    case PROP_APP_ID:
      portal->app_id = g_value_dup_string (value);
      break;

    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
      break;
    }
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
    g_signal_emit (portal, portal_signals[ACTIVATED], 0, shortcut_id);
}



static void
xfce_shortcuts_portal_report (XfceShortcutsPortal *portal,
                              GError *error)
{
  if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    g_signal_emit (portal, portal_signals[ERROR], 0, error);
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



static void
xfce_shortcuts_portal_response (XfceDBusPortalRequest *request,
                                guint response,
                                GVariant *results,
                                XfceShortcutsPortal *portal);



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



static void
xfce_shortcuts_portal_bind_shortcuts (XfceShortcutsPortal *portal)
{
  GVariantBuilder shortcuts;
  GVariantBuilder options;
  gchar *token = xfce_shortcuts_portal_watch_request (portal);

  g_variant_builder_init (&shortcuts, G_VARIANT_TYPE ("a(sa{sv})"));
  for (guint i = 0; portal->ids[i] != NULL; i++)
    {
      GVariantBuilder properties;

      g_variant_builder_init (&properties, G_VARIANT_TYPE_VARDICT);
      g_variant_builder_add (&properties, "{sv}", "description", g_variant_new_string (portal->ids[i]));
      g_variant_builder_add (&properties, "{sv}", "preferred_trigger", g_variant_new_string (portal->triggers[i]));
      g_variant_builder_add (&shortcuts, "(sa{sv})", portal->ids[i], &properties);
    }
  g_variant_builder_init (&options, G_VARIANT_TYPE_VARDICT);
  if (token != NULL)
    g_variant_builder_add (&options, "{sv}", "handle_token", g_variant_new_string (token));
  xfce_dbus_portal_global_shortcuts_call_bind_shortcuts (portal->shortcuts, portal->session_handle,
                                                         g_variant_builder_end (&shortcuts), "",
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

  if (portal->ids != NULL && portal->ids[0] != NULL)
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

  if (!xfce_dbus_host_portal_registry_call_register_finish (XFCE_DBUS_HOST_PORTAL_REGISTRY (source), result, &error))
    {
      /* Portals older than 1.19.4 have no Registry: go on without an app ID */
      if (!g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD)
          && !g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_INTERFACE))
        {
          xfce_shortcuts_portal_report (portal, error);
          return;
        }
      g_error_free (error);
    }

  portal->registered = TRUE;
  xfce_shortcuts_portal_start_session (portal);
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
          xfce_dbus_host_portal_registry_call_register (registry, portal->app_id != NULL ? portal->app_id : "",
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
  g_strfreev (portal->ids);
  g_strfreev (portal->triggers);
  g_free (portal->app_id);

  G_OBJECT_CLASS (xfce_shortcuts_portal_parent_class)->finalize (object);
}



/**
 * xfce_shortcuts_portal_new:
 * @app_id: (nullable): the application ID to register with the portal
 *
 * Creates a new #XfceShortcutsPortal. No shortcut is registered until
 * xfce_shortcuts_portal_set_shortcuts() is called.
 *
 * Return value: (transfer full): a new #XfceShortcutsPortal.
 *
 * Since: 4.21.10
 **/
XfceShortcutsPortal *
xfce_shortcuts_portal_new (const gchar *app_id)
{
  return g_object_new (XFCE_TYPE_SHORTCUTS_PORTAL, "app-id", app_id, NULL);
}



/**
 * xfce_shortcuts_portal_set_shortcuts:
 * @portal: an #XfceShortcutsPortal
 * @ids: (nullable) (array zero-terminated=1): the IDs of the shortcuts
 *       to register, or %NULL to register none
 * @triggers: (nullable) (array zero-terminated=1): the preferred trigger
 *            of each shortcut in @ids, e.g. "XF86AudioRaiseVolume"
 *
 * Replaces the registered shortcuts. @ids and @triggers must have the
 * same length.
 *
 * Since: 4.21.10
 **/
void
xfce_shortcuts_portal_set_shortcuts (XfceShortcutsPortal *portal,
                                     const gchar *const *ids,
                                     const gchar *const *triggers)
{
  g_return_if_fail (XFCE_IS_SHORTCUTS_PORTAL (portal));
  g_return_if_fail ((ids == NULL ? 0 : g_strv_length ((gchar **) ids)) == (triggers == NULL ? 0 : g_strv_length ((gchar **) triggers)));

  g_strfreev (portal->ids);
  g_strfreev (portal->triggers);
  portal->ids = g_strdupv ((gchar **) ids);
  portal->triggers = g_strdupv ((gchar **) triggers);
  if (portal->registered)
    {
      xfce_shortcuts_portal_close_session (portal);
      xfce_shortcuts_portal_start_session (portal);
    }
}

#define __XFCE_SHORTCUTS_PORTAL_C__
#include "libxfce4ui-visibility.c"
