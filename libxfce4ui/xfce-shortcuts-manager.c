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
  XfceGlobalShortcut **shortcuts;
} XfceShortcutsManagerPrivate;


G_DEFINE_BOXED_TYPE (XfceGlobalShortcut, xfce_global_shortcut, xfce_global_shortcut_copy, xfce_global_shortcut_free)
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
   * XfceShortcutsManager::activated:
   * @manager: the #XfceShortcutsManager
   * @id: the ID of the shortcut that was pressed, as given to
   *      xfce_shortcuts_manager_set_shortcuts()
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
                1,
                G_TYPE_STRING);

  /**
   * XfceShortcutsManager::deactivated:
   * @manager: the #XfceShortcutsManager
   * @id: the ID of the shortcut that was released, as given to
   *      xfce_shortcuts_manager_set_shortcuts()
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
                1,
                G_TYPE_STRING);

  /**
   * XfceShortcutsManager::error:
   * @manager: the #XfceShortcutsManager
   * @error: what went wrong
   *
   * Emitted when the shortcuts could not be registered, for example because
   * the manager is not running or refused the session.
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
                1,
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

  xfce_global_shortcuts_free (priv->shortcuts);
  g_free (priv->app_id);

  G_OBJECT_CLASS (xfce_shortcuts_manager_parent_class)->finalize (object);
}



static gboolean
validate_shortcut (const XfceGlobalShortcut *shortcut)
{
  g_return_val_if_fail (!xfce_str_is_empty (shortcut->id), FALSE);
  g_return_val_if_fail (!xfce_str_is_empty (shortcut->trigger), FALSE);

  return TRUE;
}



/**
 * xfce_shortcuts_manager_new:
 * @app_id: (not nullable): the application's ID
 *
 * Creates a new #XfceShortcutsManager. No shortcut is registered until
 * xfce_shortcuts_manager_set_shortcuts() is called.
 *
 * @app_id may not be %NULL or empty.
 *
 * Return value: (transfer full): a new #XfceShortcutsManager.
 *
 * Since: 4.21.12
 **/
XfceShortcutsManager *
xfce_shortcuts_manager_new (const gchar *app_id)
{
  g_return_val_if_fail (!xfce_str_is_empty (app_id), NULL);

  return _xfce_shortcuts_portal_new (app_id);
}



/**
 * xfce_shortcuts_manager_set_shortcuts:
 * @manager: an #XfceShortcutsManager
 * @shortcuts: (nullable) (transfer full) (array zero-terminated=1): a %NULL-terminated array of #XfceGlobalShortcut
 *
 * Replaces the registered shortcuts.  Pass %NULL or an empty array to
 * unregister all shortcuts.
 *
 * This function takes ownership of @shortcuts.
 *
 * Since: 4.21.12
 **/
void
xfce_shortcuts_manager_set_shortcuts (XfceShortcutsManager *manager,
                                      XfceGlobalShortcut **shortcuts)
{
  g_return_if_fail (XFCE_IS_SHORTCUTS_MANAGER (manager));

  gboolean shortcuts_ok = TRUE;

  if (shortcuts != NULL)
    {
      for (gsize i = 0; shortcuts[i] != NULL; ++i)
        {
          if (!validate_shortcut (shortcuts[i]))
            shortcuts_ok = FALSE;
          else if (xfce_str_is_empty (shortcuts[i]->description))
            g_clear_pointer (&shortcuts[i]->description, g_free);
        }
    }

  if (shortcuts_ok)
    {
      XfceShortcutsManagerPrivate *priv = GET_PRIV (manager);
      xfce_global_shortcuts_free (priv->shortcuts);
      priv->shortcuts = shortcuts != NULL ? shortcuts : g_new0 (XfceGlobalShortcut *, 1);

      XFCE_SHORTCUTS_MANAGER_GET_CLASS (manager)->sync_shortcuts (manager);
    }
  else
    xfce_global_shortcuts_free (shortcuts);
}



/**
 * xfce_global_shortcut_copy:
 * @shortcut: (not nullable): A #XfceGlobalShortcut
 *
 * Makes a deep copy of a #XfceGlobalShortcut instance.
 *
 * Return value: (transfer full): A newly-allocated #XfceGlobalShortcut.
 *
 * Since: 4.21.12
 **/
XfceGlobalShortcut *
xfce_global_shortcut_copy (XfceGlobalShortcut *shortcut)
{
  g_return_val_if_fail (shortcut != NULL, NULL);

  XfceGlobalShortcut *new_shortcut = g_new0 (XfceGlobalShortcut, 1);
  new_shortcut->id = g_strdup (shortcut->id);
  new_shortcut->description = g_strdup (shortcut->description);
  new_shortcut->trigger = g_strdup (shortcut->trigger);

  return new_shortcut;
}



/**
 * xfce_global_shortcut_free:
 * @shortcut: (nullable): A #XfceGlobalShortcut
 *
 * Frees a #XfceGlobalShortcut instance.
 *
 * Since: 4.21.12
 **/
void
xfce_global_shortcut_free (XfceGlobalShortcut *shortcut)
{
  if (shortcut != NULL)
    {
      g_free (shortcut->id);
      g_free (shortcut->description);
      g_free (shortcut->trigger);
      g_free (shortcut);
    }
}



/**
 * xfce_global_shortcuts_free:
 * @shortcuts: (nullable) (array zero-terminated=1): A %NULL-terminated array of #XfceGlobalShortcut
 *
 * Frees a list of #XfceGlobalShortcut instances.
 *
 * Since: 4.21.12
 **/
void
xfce_global_shortcuts_free (XfceGlobalShortcut **shortcuts)
{
  if (shortcuts != NULL)
    {
      for (gsize i = 0; shortcuts[i] != NULL; ++i)
        xfce_global_shortcut_free (shortcuts[i]);
      g_free (shortcuts);
    }
}



const gchar *
_xfce_shortcuts_manager_get_app_id (XfceShortcutsManager *manager)
{
  return GET_PRIV (manager)->app_id;
}



const XfceGlobalShortcut *const *
_xfce_shortcuts_manager_get_shortcuts (XfceShortcutsManager *manager)
{
  XfceShortcutsManagerPrivate *priv = GET_PRIV (manager);
  return (const XfceGlobalShortcut **) priv->shortcuts;
}


#define __XFCE_SHORTCUTS_MANAGER_C__
#include "libxfce4ui-visibility.c"
