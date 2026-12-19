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

#include <glib-object.h>

G_BEGIN_DECLS

#define XFCE_TYPE_SHORTCUTS_MANAGER (xfce_shortcuts_manager_get_type ())
G_DECLARE_DERIVABLE_TYPE (XfceShortcutsManager, xfce_shortcuts_manager, XFCE, SHORTCUTS_MANAGER, GObject)
#define XFCE_TYPE_GLOBAL_SHORTCUT (xfce_global_shortcut_get_type ())


/**
 * XfceGlobalShortcut:
 * @id: (not nullable): An ID name used to refer to the shortcut
 * @description: (nullable): A user-readable description of what the shortcut does
 * @trigger: (not nullable): A preferred shortcut trigger, formatted as a GTK accelerator
 *
 * Represents a global shortcut the application wants to bind.
 *
 * Since: 4.21.12
 **/
struct _XfceGlobalShortcut
{
  gchar *id;
  gchar *description;
  gchar *trigger;
};
typedef struct _XfceGlobalShortcut XfceGlobalShortcut;

GType
xfce_global_shortcut_get_type (void);

XfceShortcutsManager *
xfce_shortcuts_manager_new (const gchar *app_id);

void
xfce_shortcuts_manager_set_shortcuts (XfceShortcutsManager *manager,
                                      XfceGlobalShortcut **shortcuts);

XfceGlobalShortcut *
xfce_global_shortcut_copy (XfceGlobalShortcut *shortcut);
void
xfce_global_shortcut_free (XfceGlobalShortcut *shortcut);

void
xfce_global_shortcuts_free (XfceGlobalShortcut **shortcuts);

G_END_DECLS

#endif
