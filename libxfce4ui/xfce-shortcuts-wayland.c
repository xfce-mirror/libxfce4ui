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

#include <gdk/gdkwayland.h>
#include <wayland-client-core.h>
#include <wayland-client-protocol.h>

#include "xfce-shortcuts-wayland.h"

typedef struct
{
  const XfceShortcutsWaylandProtocol *protocols;
  GHashTable *proxies;
} XfceShortcutsWaylandData;

static void
registry_global (void *data,
                 struct wl_registry *registry,
                 uint32_t name,
                 const char *interface,
                 uint32_t version);
static void
registry_global_remove (void *data,
                        struct wl_registry *registry,
                        uint32_t name);



static const struct wl_registry_listener registry_listener = {
  .global = registry_global,
  .global_remove = registry_global_remove,
};



static void
registry_global (void *data,
                 struct wl_registry *registry,
                 uint32_t name,
                 const char *interface,
                 uint32_t version)
{
  XfceShortcutsWaylandData *xswd = data;

  for (gsize i = 0; xswd->protocols[i].interface != NULL; ++i)
    {
      if (g_strcmp0 (xswd->protocols[i].interface->name, interface) == 0 && version >= xswd->protocols[i].version)
        {
          struct wl_proxy *proxy = wl_registry_bind (registry, name, xswd->protocols[i].interface, xswd->protocols[i].version);
          g_hash_table_insert (xswd->proxies, (gpointer) xswd->protocols[i].interface->name, proxy);
          break;
        }
    }
}



static void
registry_global_remove (void *data,
                        struct wl_registry *registry,
                        uint32_t name)
{
}



GHashTable *
_xfce_shortcuts_wayland_probe (GdkDisplay *display,
                               const XfceShortcutsWaylandProtocol *protocols)
{
  struct wl_display *wl_display = gdk_wayland_display_get_wl_display (display);
  struct wl_event_queue *queue = wl_display_create_queue (wl_display);
  struct wl_registry *registry = wl_display_get_registry (wl_display);

  XfceShortcutsWaylandData xswdata = {
    .protocols = protocols,
    .proxies = g_hash_table_new_full (g_str_hash, g_str_equal, NULL, (GDestroyNotify) wl_proxy_destroy),
  };
  wl_proxy_set_queue ((struct wl_proxy *) registry, queue);
  wl_registry_add_listener (registry, &registry_listener, &xswdata);
  wl_display_roundtrip_queue (wl_display, queue);

  GHashTableIter iter;
  g_hash_table_iter_init (&iter, xswdata.proxies);
  struct wl_proxy *proxy;
  while (g_hash_table_iter_next (&iter, NULL, (gpointer) &proxy))
    wl_proxy_set_queue (proxy, NULL);
  wl_proxy_set_queue ((struct wl_proxy *) registry, NULL);

  wl_display_dispatch_queue_pending (wl_display, queue);
  wl_event_queue_destroy (queue);

  wl_registry_destroy (registry);

  return xswdata.proxies;
}
