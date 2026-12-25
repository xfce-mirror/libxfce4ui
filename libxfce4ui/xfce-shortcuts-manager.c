/*
 * Copyright (c) 2026 Brian Tarricone <brian@terricone.org>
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
 * SECTION:xfce-shortcuts-manager
 * @title: XfceShortcutsManager
 * @short_description: global keyboard shortcuts abstraction
 * @include: libxfce4ui/libxfce4ui.h
 *
 * #XfceShortcutsManager registers shortcuts through the best available
 * environment-specific mechanism.  Currently the only supported backend
 * is the org.freedesktop.portal.GlobalShortcuts portal.
 *
 * It emits #XfceShortcutsManager::activated when one of them is
 * pressed, and #XfceShortcutsManager::deactivated when released. This
 * is useful on Wayland, where applications cannot grab keys themselves.
 *
 * Since: 4.21.12
 **/

#include <libxfce4util/libxfce4util.h>

#ifdef ENABLE_WAYLAND
#include <gdk/gdkwayland.h>

#include "protocols/xdg-activation-v1-client.h"
#include "protocols/xx-hotkey-v1-client.h"

#include "xfce-shortcuts-wayland.h"
#include "xfce-shortcuts-wl-xx-hotkey.h"
#endif

#include "xfce-shortcuts-manager-private.h"
#include "xfce-shortcuts-portal.h"
#include "libxfce4ui-visibility.h"

#define GET_PRIV(obj) ((XfceShortcutsManagerPrivate *) xfce_shortcuts_manager_get_instance_private (XFCE_SHORTCUTS_MANAGER (obj)))

static void
xfce_shortcuts_manager_get_property (GObject *object,
                                     guint prop_id,
                                     GValue *value,
                                     GParamSpec *pspec);
static void
xfce_shortcuts_manager_set_property (GObject *object,
                                     guint prop_id,
                                     const GValue *value,
                                     GParamSpec *pspec);
static void
xfce_shortcuts_manager_finalize (GObject *object);



enum
{
  PROP_0,
  PROP_APP_ID,
};

typedef struct _XfceShortcutsManagerPrivate
{
  gchar *app_id;
} XfceShortcutsManagerPrivate;


G_DEFINE_QUARK ("xfce-shortcuts-manager-error", xfce_shortcuts_manager_error)
G_DEFINE_ABSTRACT_TYPE_WITH_PRIVATE (XfceShortcutsManager, xfce_shortcuts_manager, G_TYPE_OBJECT)



static void
xfce_shortcuts_manager_class_init (XfceShortcutsManagerClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->get_property = xfce_shortcuts_manager_get_property;
  object_class->set_property = xfce_shortcuts_manager_set_property;
  object_class->finalize = xfce_shortcuts_manager_finalize;

  /**
   * XfceShortcutsManager:app-id:
   *
   * The application ID registered with the manager. It should match
   * the name of an installed desktop file, without the ".desktop"
   * suffix.
   *
   * Since: 4.21.12
   **/
  g_object_class_install_property (object_class, PROP_APP_ID,
                                   g_param_spec_string ("app-id",
                                                        "app-id",
                                                        "app-id",
                                                        NULL,
                                                        G_PARAM_READWRITE | G_PARAM_CONSTRUCT_ONLY | G_PARAM_STATIC_STRINGS));

  /**
   * XfceShortcutsManager::bound:
   * @manager: the #XfceShortcutsManager
   * @shortcut_id: (not nullable): the ID of the shortcut that was successfully bound
   * @trigger_description: (nullable): a human-readable string describing how to trigger the shortcut
   *
   * Emitted when one of the registered shortcuts is successfully bound.
   *
   * Since on Wayland you cannot be certain that the requested shortcut trigger
   * is the one that was bound, @trigger_description can be used to inform the
   * user how to activate the shortcut.
   *
   * Note that on some backends you may get repeated emissions of this signal
   * for shortcuts that have already been bound.
   *
   * Since: 4.21.12
   **/
  g_signal_new ("bound",
                G_TYPE_FROM_CLASS (klass),
                G_SIGNAL_RUN_LAST,
                0,
                NULL,
                NULL,
                NULL,
                G_TYPE_NONE,
                2,
                G_TYPE_STRING,
                G_TYPE_STRING);

  /**
   * XfceShortcutsManager::activated:
   * @manager: the #XfceShortcutsManager
   * @shortcut_id: (not nullable): the ID of the shortcut that was pressed
   * @timestamp: event time in milliseconds
   * @activation_token: (nullable): a token that can be used to reliably activate/focus a window
   *
   * Emitted when one of the registered shortcuts is pressed.
   *
   * Since: 4.21.12
   **/
  g_signal_new ("activated",
                G_TYPE_FROM_CLASS (klass),
                G_SIGNAL_RUN_LAST,
                0,
                NULL,
                NULL,
                NULL,
                G_TYPE_NONE,
                3,
                G_TYPE_STRING,
                G_TYPE_UINT64,
                G_TYPE_STRING);

  /**
   * XfceShortcutsManager::deactivated:
   * @manager: the #XfceShortcutsManager
   * @shortcut_id: (not nullable): the ID of the shortcut that was released
   * @timestamp: event time in milliseconds
   * @activation_token: (nullable): a token that can be used to reliably activate/focus a window
   *
   * Emitted when one of the registered shortcuts is released.
   *
   * Since: 4.21.12
   **/
  g_signal_new ("deactivated",
                G_TYPE_FROM_CLASS (klass),
                G_SIGNAL_RUN_LAST,
                0,
                NULL,
                NULL,
                NULL,
                G_TYPE_NONE,
                3,
                G_TYPE_STRING,
                G_TYPE_UINT64,
                G_TYPE_STRING);

  /**
   * XfceShortcutsManager::error:
   * @manager: the #XfceShortcutsManager
   * @shortcut_id: (nullable): the ID of the shortcut binding that failed, or %NULL
   * @error: what went wrong
   *
   * Emitted when the shortcut identified by @shortcut_id could not be
   * registered.  The shortcut will be removed from @manager entirely, except
   * when this error is a result of changing an existing binding, if the
   * backend automatically reverts to the previous state on failure, or if
   * there are other commits pending that may succeed.
   *
   * In the case that the backend can revert to a previous state on failure,
   * this signal emission will be followed shortly by
   * #XfceShortcutsManager::bound to re-notify of the previous state.
   *
   * If @shortcut_id is %NULL, the error applies to every shortcut added to
   * @manager, or is an error about a failure of @manager as a whole.
   *
   * Since: 4.21.12
   **/
  g_signal_new ("error",
                G_TYPE_FROM_CLASS (klass),
                G_SIGNAL_RUN_LAST,
                0,
                NULL,
                NULL,
                NULL,
                G_TYPE_NONE,
                2,
                G_TYPE_STRING,
                G_TYPE_ERROR | G_SIGNAL_TYPE_STATIC_SCOPE);
}



static void
xfce_shortcuts_manager_init (XfceShortcutsManager *manager)
{
}



static void
xfce_shortcuts_manager_get_property (GObject *object,
                                     guint prop_id,
                                     GValue *value,
                                     GParamSpec *pspec)
{
  XfceShortcutsManagerPrivate *priv = GET_PRIV (object);

  switch (prop_id)
    {
    case PROP_APP_ID:
      g_value_set_string (value, priv->app_id);
      break;

    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
      break;
    }
}



static void
xfce_shortcuts_manager_set_property (GObject *object,
                                     guint prop_id,
                                     const GValue *value,
                                     GParamSpec *pspec)
{
  XfceShortcutsManagerPrivate *priv = GET_PRIV (object);

  switch (prop_id)
    {
    case PROP_APP_ID:
      priv->app_id = g_value_dup_string (value);
      break;

    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
      break;
    }
}



static void
xfce_shortcuts_manager_finalize (GObject *object)
{
  XfceShortcutsManagerPrivate *priv = GET_PRIV (object);

  g_free (priv->app_id);

  G_OBJECT_CLASS (xfce_shortcuts_manager_parent_class)->finalize (object);
}



/**
 * xfce_shortcuts_manager_new:
 * @app_id: (not nullable): the application's ID
 * @error: (nullable): return location for an error
 *
 * Creates a new #XfceShortcutsManager.
 *
 * @app_id may not be %NULL or empty.
 *
 * Return value: (nullable) (transfer full): a new #XfceShortcutsManager, or
 * %NULL on error, in which case @error will be set
 *
 * Since: 4.21.12
 **/
XfceShortcutsManager *
xfce_shortcuts_manager_new (const gchar *app_id,
                            GError **error)
{
  g_return_val_if_fail (!xfce_str_is_empty (app_id), NULL);
  g_return_val_if_fail (error == NULL || *error == NULL, NULL);

  XfceShortcutsManager *manager = NULL;

  if (g_getenv ("XFCE_SHORTCUTS_MANAGER_USE_PORTAL") == NULL)
    {
#ifdef ENABLE_WAYLAND
      GdkDisplay *display = gdk_display_get_default ();
      if (GDK_IS_WAYLAND_DISPLAY (display))
        {
          const XfceShortcutsWaylandProtocol protocols[] = {
            { &xx_hotkey_manager_v1_interface, 1 },
            { &xdg_activation_v1_interface, 1 },
            { NULL, 0 },
          };

          GHashTable *supported = _xfce_shortcuts_wayland_probe (display, protocols);

          struct xx_hotkey_manager_v1 *hotkey_manager = NULL;
          struct xdg_activation_v1 *activation_manager = NULL;
          if (g_hash_table_steal_extended (supported, xx_hotkey_manager_v1_interface.name, NULL, (gpointer) &hotkey_manager))
            {
              g_hash_table_steal_extended (supported, xdg_activation_v1_interface.name, NULL, (gpointer) &activation_manager);
              manager = _xfce_shortcuts_wl_xx_hotkey_new (app_id, hotkey_manager, activation_manager);
            }

          g_hash_table_destroy (supported);
        }
#endif
    }

  if (manager != NULL)
    return manager;
  else
    return _xfce_shortcuts_portal_new (app_id, error);
}



/**
 * xfce_shortcuts_manager_add_shortcut:
 * @manager: an #XfceShortcutsManager
 * @seat: (nullable): a #GdkSeat
 * @shortcut_id: (not nullable): a reference ID for the shortcut
 * @description: (not nullable): a human-readable description of what the shortcut does
 * @trigger: (not nullable): a GTK accelerator string describing the shortcut trigger
 * @wants_activation: whether or not to provide an activation token during signal emission
 * @error: a #GError return location
 *
 * Registers a single shortcut.  This is additive; any previously-registered
 * shortcuts remain registered.  If @shortcut_id matches the ID of a registered
 * shortcut, the existing one is replaced.
 *
 * Changes will not take effect until you call xfce_shortcuts_manager_commit().
 *
 * If @wants_activation is %TRUE, the backend will attempt to populate the
 * activation token field of the #XfceShortcutsManager::activated signal
 * emission, which can be used on Wayland to reliably activate/focus a window
 * in response to a shortcut trigger.
 *
 * @seat is used if the backend supports scoping a shortcut to a particular
 * seat.  It is also used on Wayland backends when requesting activation
 * tokens; if %NULL is provided, the default seat on the default #GdkDisplay is
 * used for the activation token request.
 *
 * Return value: %TRUE if the passed shortcut validates properly.  On error
 * %FALSE is returned, and @error is set to describe the error.  Note that a
 * %TRUE return does not mean the shortcut was bound, as that happens
 * asynchronously.
 *
 * Since: 4.21.12
 **/
gboolean
xfce_shortcuts_manager_add_shortcut (XfceShortcutsManager *manager,
                                     GdkSeat *seat,
                                     const gchar *shortcut_id,
                                     const gchar *description,
                                     const gchar *trigger,
                                     gboolean wants_activation,
                                     GError **error)
{
  g_return_val_if_fail (XFCE_IS_SHORTCUTS_MANAGER (manager), FALSE);
  g_return_val_if_fail (seat == NULL || GDK_IS_SEAT (seat), FALSE);
  g_return_val_if_fail (!xfce_str_is_empty (shortcut_id), FALSE);
  g_return_val_if_fail (!xfce_str_is_empty (description), FALSE);
  g_return_val_if_fail (!xfce_str_is_empty (trigger), FALSE);
  g_return_val_if_fail (error == NULL || *error == NULL, FALSE);

  return XFCE_SHORTCUTS_MANAGER_GET_CLASS (manager)->add_shortcut (manager, seat, shortcut_id, description, trigger, wants_activation, error);
}



/**
 * xfce_shortcuts_manager_remove_shortcut:
 * @manager: an #XfceShortcutsManager
 * @shortcut_id: (not nullable): a reference ID for the shortcut
 *
 * Unregisters a single shortcut.
 *
 * Changes will not take effect until you call xfce_shortcuts_manager_commit().
 *
 * Since: 4.21.12
 **/
void
xfce_shortcuts_manager_remove_shortcut (XfceShortcutsManager *manager,
                                        const gchar *shortcut_id)
{
  g_return_if_fail (XFCE_IS_SHORTCUTS_MANAGER (manager));
  g_return_if_fail (!xfce_str_is_empty (shortcut_id));
  XFCE_SHORTCUTS_MANAGER_GET_CLASS (manager)->remove_shortcut (manager, shortcut_id);
}



/**
 * xfce_shortcuts_manager_remove_all_shortcuts:
 * @manager: an #XfceShortcutsManager
 *
 * Unregisters all shortcuts registered by @manager.
 *
 * Changes will not take effect until you call xfce_shortcuts_manager_commit().
 *
 * Since: 4.21.12
 **/
void
xfce_shortcuts_manager_remove_all_shortcuts (XfceShortcutsManager *manager)
{
  g_return_if_fail (XFCE_IS_SHORTCUTS_MANAGER (manager));
  XFCE_SHORTCUTS_MANAGER_GET_CLASS (manager)->remove_all_shortcuts (manager);
}



/**
 * xfce_shortcuts_manager_commit:
 * @manager: an #XfceShortcutsManager
 * @parent: (nullable): a #GtkWindow
 *
 * Commits all outstanding calls to add or remove shortcuts.
 *
 * Must be called after you are finished adding or removing batches of
 * shortcuts using xfce_shortcuts_manager_add_shortcut(),
 * xfce_shortcuts_manager_remove_shortcut(), or
 * xfce_shortcuts_manager_remove_all_shortcuts().
 *
 * If @parent is non-%NULL, and the backend needs to show a dialog (to ask for
 * permissions or other configuration), it will create its dialog as a child of
 * @parent if possible.
 *
 * Since: 4.21.12
 **/
void
xfce_shortcuts_manager_commit (XfceShortcutsManager *manager,
                               GtkWindow *parent)
{
  g_return_if_fail (XFCE_IS_SHORTCUTS_MANAGER (manager));
  g_return_if_fail (parent == NULL || GTK_IS_WINDOW (parent));
  XFCE_SHORTCUTS_MANAGER_GET_CLASS (manager)->commit (manager, parent);
}



const gchar *
_xfce_shortcuts_manager_get_app_id (XfceShortcutsManager *manager)
{
  return GET_PRIV (manager)->app_id;
}


#define __XFCE_SHORTCUTS_MANAGER_C__
#include "libxfce4ui-visibility.c"
