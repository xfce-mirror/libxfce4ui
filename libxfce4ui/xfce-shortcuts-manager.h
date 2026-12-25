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

#if !defined(_LIBXFCE4UI_INSIDE_LIBXFCE4UI_H) && !defined(LIBXFCE4UI_COMPILATION)
#error "Only <libxfce4ui/libxfce4ui.h> can be included directly, this file is not part of the public API."
#endif

#ifndef __XFCE_SHORTCUTS_MANAGER_H__
#define __XFCE_SHORTCUTS_MANAGER_H__

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define XFCE_TYPE_SHORTCUTS_MANAGER (xfce_shortcuts_manager_get_type ())
G_DECLARE_DERIVABLE_TYPE (XfceShortcutsManager, xfce_shortcuts_manager, XFCE, SHORTCUTS_MANAGER, GObject)

/**
 * XFCE_SHORTCUTS_MANAGER_ERROR:
 *
 * Error domain for #XfceShortcutsManagerErrors.
 **/
#define XFCE_SHORTCUTS_MANAGER_ERROR (xfce_shortcuts_manager_error_quark ())

/**
 * XfceShortcutsManagerError:
 * @XFCE_SHORTCUTS_MANAGER_ERROR_UNAVAILABLE: Global shortcuts are not available in this environment
 * @XFCE_SHORTCUTS_MANAGER_ERROR_INVALID: Provided shortcut data is invalid or the trigger is unsupported
 * @XFCE_SHORTCUTS_MANAGER_ERROR_BIND_FAILED: A bind of a particular shortcut failed
 * @XFCE_SHORTCUTS_MANAGER_ERROR_BIND_REVOKED: The environment revoked a previously-bound shortcut
 * @XFCE_SHORTCUTS_MANAGER_ERROR_UNKNOWN: An unknown error occurred.
 *
 * Errors codes for the error domain #XFCE_SHORTCUTS_MANAGER_ERROR.
 **/
typedef enum _XfceShortcutsManagerError
{
  XFCE_SHORTCUTS_MANAGER_ERROR_UNAVAILABLE,
  XFCE_SHORTCUTS_MANAGER_ERROR_INVALID,
  XFCE_SHORTCUTS_MANAGER_ERROR_BIND_FAILED,
  XFCE_SHORTCUTS_MANAGER_ERROR_BIND_REVOKED,
  XFCE_SHORTCUTS_MANAGER_ERROR_UNKNOWN,
} XfceShortcutsManagerError;

GQuark
xfce_shortcuts_manager_error_quark (void);

XfceShortcutsManager *
xfce_shortcuts_manager_new (const gchar *app_id,
                            GError **error);

gboolean
xfce_shortcuts_manager_add_shortcut (XfceShortcutsManager *manager,
                                     GdkSeat *seat,
                                     const gchar *shortcut_id,
                                     const gchar *description,
                                     const gchar *trigger,
                                     gboolean wants_activation,
                                     GError **error);

void
xfce_shortcuts_manager_remove_shortcut (XfceShortcutsManager *manager,
                                        const gchar *shortcut_id);
void
xfce_shortcuts_manager_remove_all_shortcuts (XfceShortcutsManager *manager);

void
xfce_shortcuts_manager_commit (XfceShortcutsManager *manager,
                               GtkWindow *parent);

G_END_DECLS

#endif
