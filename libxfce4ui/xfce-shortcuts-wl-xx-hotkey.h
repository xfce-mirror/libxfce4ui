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

#ifndef __XFCE_SHORTCUTS_WL_XX_HOTKEY_H__
#define __XFCE_SHORTCUTS_WL_XX_HOTKEY_H__

#include "protocols/xdg-activation-v1-client.h"
#include "protocols/xx-hotkey-v1-client.h"

#include "xfce-shortcuts-manager-private.h"

#define XFCE_TYPE_SHORTCUTS_WL_XX_HOTKEY (xfce_shortcuts_wl_xx_hotkey_get_type ())
G_DECLARE_FINAL_TYPE (XfceShortcutsWlXxHotkey, xfce_shortcuts_wl_xx_hotkey, XFCE, SHORTCUTS_WL_XX_HOTKEY, XfceShortcutsManager)

XfceShortcutsManager *
_xfce_shortcuts_wl_xx_hotkey_new (const gchar *app_id,
                                  struct xx_hotkey_manager_v1 *hotkey_manager,
                                  struct xdg_activation_v1 *activation_manager);

#endif
