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
#include <gtk/gtk.h>
#include <libxfce4util/libxfce4util.h>

#include "protocols/xdg-activation-v1-client.h"
#include "protocols/xx-hotkey-v1-client.h"

#include "xfce-shortcuts-manager-private.h"
#include "xfce-shortcuts-wl-xx-hotkey.h"

typedef struct
{
  GdkSeat *seat;
  gchar *description;
  uint32_t keysym;
  enum xx_hotkey_manager_v1_modifiers modifiers;
} PendingCommit;

typedef enum
{
  PENDING_SIGNAL_ACTIVATED = 0,
  PENDING_SIGNAL_DEACTIVATED,
} PendingSignalType;

typedef struct
{
  PendingSignalType type;
  guint64 time;
  struct xdg_activation_token_v1 *activation;
  gchar *token;
} PendingSignal;

typedef struct
{
  struct xx_hotkey_v1 *hotkey;
  gchar *description;
  uint32_t keysym;
  enum xx_hotkey_manager_v1_modifiers modifiers;
  gboolean wants_activation;
  GdkSeat *seat;

  GdkSeat *pending_seat;
  uint32_t pending_keysym;
  enum xx_hotkey_manager_v1_modifiers pending_modifiers;
  gchar *pending_description;
  gboolean needs_commit;
  GQueue *pending_commits;

  GQueue *pending_signals;
} Shortcut;

typedef struct
{
  XfceShortcutsWlXxHotkey *wmanager;
  const gchar *shortcut_id;
} ProxyUserData;

struct _XfceShortcutsWlXxHotkey
{
  XfceShortcutsManager parent;

  struct xx_hotkey_manager_v1 *hotkey_manager;
  struct xdg_activation_v1 *activation_manager;
  GHashTable *shortcuts; // gchar* (owned) -> Shortcut (owned)
};

static void
xfce_shortcuts_wl_xx_hotkey_finalize (GObject *object);

static gboolean
xfce_shortcuts_wl_xx_hotkey_add_shortcut (XfceShortcutsManager *manager,
                                          GdkSeat *seat,
                                          const gchar *shortcut_id,
                                          const gchar *description,
                                          const gchar *trigger,
                                          gboolean wants_activation,
                                          GError **error);
static void
xfce_shortcuts_wl_xx_hotkey_remove_shortcut (XfceShortcutsManager *manager,
                                             const gchar *shortcut_id);
static void
xfce_shortcuts_wl_xx_hotkey_remove_all_shortcuts (XfceShortcutsManager *manager);
static void
xfce_shortcuts_wl_xx_hotkey_commit (XfceShortcutsManager *manager,
                                    GtkWindow *parent);

static void
hotkey_bound (void *data,
              struct xx_hotkey_v1 *hotkey);
static void
hotkey_denied (void *data,
               struct xx_hotkey_v1 *hotkey,
               enum xx_hotkey_v1_deny_reason reason,
               const char *message);
static void
hotkey_revoked (void *data,
                struct xx_hotkey_v1 *hotkey,
                const char *message);
static void
hotkey_triggered (void *data,
                  struct xx_hotkey_v1 *hotkey,
                  uint32_t serial,
                  uint32_t time);
static void
hotkey_released (void *data,
                 struct xx_hotkey_v1 *hotkey,
                 uint32_t serial,
                 uint32_t time);

static void
activation_done (void *data,
                 struct xdg_activation_token_v1 *activation,
                 const char *token);

static gboolean
parse_shortcut (const gchar *shortcut_id,
                const gchar *accel_trigger,
                uint32_t *key,
                enum xx_hotkey_manager_v1_modifiers *modifiers,
                GError **error);

static gboolean
defer_signal_emission (ProxyUserData *ud,
                       Shortcut *shortcut,
                       PendingSignalType signal_type,
                       uint32_t serial,
                       uint32_t time);

static void
pending_signal_free (PendingSignal *signal);
static void
pending_commit_free (PendingCommit *pending);
static void
shortcut_free (Shortcut *shortcut);



G_DEFINE_FINAL_TYPE (XfceShortcutsWlXxHotkey, xfce_shortcuts_wl_xx_hotkey, XFCE_TYPE_SHORTCUTS_MANAGER)

static const struct xx_hotkey_v1_listener hotkey_listener = {
  .bound = hotkey_bound,
  .denied = hotkey_denied,
  .revoked = hotkey_revoked,
  .triggered = hotkey_triggered,
  .released = hotkey_released,
};

static const struct xdg_activation_token_v1_listener activation_listener = {
  .done = activation_done,
};



static void
xfce_shortcuts_wl_xx_hotkey_class_init (XfceShortcutsWlXxHotkeyClass *klass)
{
  GObjectClass *gobject_class = G_OBJECT_CLASS (klass);
  gobject_class->finalize = xfce_shortcuts_wl_xx_hotkey_finalize;

  XfceShortcutsManagerClass *shortcuts_manager_class = XFCE_SHORTCUTS_MANAGER_CLASS (klass);
  shortcuts_manager_class->add_shortcut = xfce_shortcuts_wl_xx_hotkey_add_shortcut;
  shortcuts_manager_class->remove_shortcut = xfce_shortcuts_wl_xx_hotkey_remove_shortcut;
  shortcuts_manager_class->remove_all_shortcuts = xfce_shortcuts_wl_xx_hotkey_remove_all_shortcuts;
  shortcuts_manager_class->commit = xfce_shortcuts_wl_xx_hotkey_commit;
}



static void
xfce_shortcuts_wl_xx_hotkey_init (XfceShortcutsWlXxHotkey *manager)
{
  manager->shortcuts = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, (GDestroyNotify) shortcut_free);
}



static void
xfce_shortcuts_wl_xx_hotkey_finalize (GObject *object)
{
  XfceShortcutsWlXxHotkey *manager = XFCE_SHORTCUTS_WL_XX_HOTKEY (object);

  g_hash_table_destroy (manager->shortcuts);
  if (manager->activation_manager != NULL)
    xdg_activation_v1_destroy (manager->activation_manager);
  xx_hotkey_manager_v1_destroy (manager->hotkey_manager);

  G_OBJECT_CLASS (xfce_shortcuts_wl_xx_hotkey_parent_class)->finalize (object);
}



static gboolean
xfce_shortcuts_wl_xx_hotkey_add_shortcut (XfceShortcutsManager *manager,
                                          GdkSeat *seat,
                                          const gchar *shortcut_id,
                                          const gchar *description,
                                          const gchar *trigger,
                                          gboolean wants_activation,
                                          GError **error)
{
  uint32_t keysym = 0;
  enum xx_hotkey_manager_v1_modifiers modifiers = 0;
  if (!parse_shortcut (shortcut_id, trigger, &keysym, &modifiers, error))
    return FALSE;
  else
    {
      XfceShortcutsWlXxHotkey *wmanager = XFCE_SHORTCUTS_WL_XX_HOTKEY (manager);
      Shortcut *shortcut = g_hash_table_lookup (wmanager->shortcuts, shortcut_id);
      if (shortcut == NULL)
        {
          gchar *shortcut_id_copy = g_strdup (shortcut_id);

          shortcut = g_new0 (Shortcut, 1);
          shortcut->hotkey = xx_hotkey_manager_v1_create_hotkey (wmanager->hotkey_manager);
          shortcut->pending_commits = g_queue_new ();
          shortcut->pending_signals = g_queue_new ();
          g_hash_table_insert (wmanager->shortcuts, shortcut_id_copy, shortcut);

          ProxyUserData *data = g_new0 (ProxyUserData, 1);
          data->wmanager = wmanager;
          data->shortcut_id = shortcut_id_copy;
          xx_hotkey_v1_add_listener (shortcut->hotkey, &hotkey_listener, data);
        }

      if (g_set_str (&shortcut->pending_description, description))
        {
          xx_hotkey_v1_set_description (shortcut->hotkey, description);
          shortcut->needs_commit = TRUE;
        }
      else if (g_strcmp0 (shortcut->description, description) != 0)
        shortcut->needs_commit = TRUE;

      if (shortcut->pending_keysym != keysym || shortcut->pending_modifiers != modifiers)
        {
          xx_hotkey_v1_set_key_trigger (shortcut->hotkey, keysym, modifiers);
          shortcut->pending_keysym = keysym;
          shortcut->pending_modifiers = modifiers;
          shortcut->needs_commit = TRUE;
        }
      else if (shortcut->keysym != keysym || shortcut->modifiers != modifiers)
        shortcut->needs_commit = TRUE;

      if (shortcut->pending_seat != seat)
        {
          struct wl_seat *wl_seat = seat != NULL ? gdk_wayland_seat_get_wl_seat (seat) : NULL;
          xx_hotkey_v1_set_seat (shortcut->hotkey, wl_seat);

          g_clear_object (&shortcut->pending_seat);
          if (seat != NULL)
            shortcut->pending_seat = g_object_ref (seat);

          shortcut->needs_commit = TRUE;
        }
      else if (shortcut->seat != seat)
        shortcut->needs_commit = TRUE;

      shortcut->wants_activation = wants_activation;

      return TRUE;
    }
}



static void
xfce_shortcuts_wl_xx_hotkey_remove_shortcut (XfceShortcutsManager *manager,
                                             const gchar *shortcut_id)
{
  XfceShortcutsWlXxHotkey *wmanager = XFCE_SHORTCUTS_WL_XX_HOTKEY (manager);
  Shortcut *shortcut = g_hash_table_lookup (wmanager->shortcuts, shortcut_id);
  if (shortcut != NULL)
    {
      shortcut->pending_keysym = 0;
      shortcut->pending_modifiers = 0;
      shortcut->needs_commit = TRUE;
    }
}



static void
xfce_shortcuts_wl_xx_hotkey_remove_all_shortcuts (XfceShortcutsManager *manager)
{
  XfceShortcutsWlXxHotkey *wmanager = XFCE_SHORTCUTS_WL_XX_HOTKEY (manager);
  GHashTableIter iter;
  g_hash_table_iter_init (&iter, wmanager->shortcuts);

  Shortcut *shortcut;
  while (g_hash_table_iter_next (&iter, NULL, (gpointer) &shortcut))
    {
      shortcut->pending_keysym = 0;
      shortcut->pending_modifiers = 0;
      shortcut->needs_commit = TRUE;
    }
}



static void
xfce_shortcuts_wl_xx_hotkey_commit (XfceShortcutsManager *manager,
                                    GtkWindow *parent)
{
  XfceShortcutsWlXxHotkey *wmanager = XFCE_SHORTCUTS_WL_XX_HOTKEY (manager);
  GHashTableIter iter;
  g_hash_table_iter_init (&iter, wmanager->shortcuts);

  Shortcut *shortcut;
  while (g_hash_table_iter_next (&iter, NULL, (gpointer) &shortcut))
    {
      if (shortcut->needs_commit)
        {
          shortcut->needs_commit = FALSE;

          if (shortcut->pending_keysym == 0 && shortcut->pending_modifiers == 0)
            g_hash_table_iter_remove (&iter);
          else
            {
              PendingCommit *pending = g_new0 (PendingCommit, 1);
              pending->seat = shortcut->pending_seat != NULL ? g_object_ref (shortcut->pending_seat) : NULL;
              pending->description = g_strdup (shortcut->pending_description);
              pending->keysym = shortcut->pending_keysym;
              pending->modifiers = shortcut->pending_modifiers;
              g_queue_push_tail (shortcut->pending_commits, pending);
              xx_hotkey_v1_commit (shortcut->hotkey);
            }
        }
    }
}



static void
hotkey_bound (void *data,
              struct xx_hotkey_v1 *hotkey)
{
  ProxyUserData *ud = data;
  Shortcut *shortcut = g_hash_table_lookup (ud->wmanager->shortcuts, ud->shortcut_id);

  if (shortcut != NULL)
    {
      PendingCommit *pending = g_queue_pop_head (shortcut->pending_commits);
      if (pending != NULL)
        {
          g_clear_object (&shortcut->seat);
          shortcut->seat = g_steal_pointer (&pending->seat);
          shortcut->keysym = pending->keysym;
          shortcut->modifiers = pending->modifiers;
          g_free (shortcut->description);
          shortcut->description = g_steal_pointer (&pending->description);
          pending_commit_free (pending);

          g_signal_emit_by_name (ud->wmanager, "bound", ud->shortcut_id, shortcut->description);
        }
    }
}



static void
hotkey_denied (void *data,
               struct xx_hotkey_v1 *hotkey,
               enum xx_hotkey_v1_deny_reason reason,
               const char *message)
{
  ProxyUserData *ud = data;
  XfceShortcutsWlXxHotkey *wmanager = ud->wmanager;
  Shortcut *shortcut = g_hash_table_lookup (wmanager->shortcuts, ud->shortcut_id);

  if (shortcut != NULL)
    {
      PendingCommit *pending = g_queue_pop_head (shortcut->pending_commits);
      if (pending != NULL)
        {
          gboolean still_bound = shortcut->keysym != 0 || shortcut->modifiers != 0;
          gchar *shortcut_id = g_strdup (ud->shortcut_id);

          if (!still_bound && g_queue_is_empty (shortcut->pending_commits))
            g_hash_table_remove (wmanager->shortcuts, shortcut_id);

          g_object_ref (wmanager);

          GError *error = g_error_new_literal (XFCE_SHORTCUTS_MANAGER_ERROR,
                                               XFCE_SHORTCUTS_MANAGER_ERROR_BIND_FAILED,
                                               message);
          g_signal_emit_by_name (wmanager, "error", shortcut_id, error);
          g_error_free (error);

          // Check to ensure the shortcut hasn't been removed (and/or re-added)
          // in the signal handler.
          if (still_bound && g_hash_table_lookup (wmanager->shortcuts, shortcut_id) == shortcut)
            {
              // If the compositor denies binding the latest commit, whatever was set
              // during the previous commit remains active.
              g_signal_emit_by_name (wmanager, "bound", shortcut_id, shortcut->description);
            }

          g_object_unref (wmanager);
          g_free (shortcut_id);
          pending_commit_free (pending);
        }
    }
}



static void
hotkey_revoked (void *data,
                struct xx_hotkey_v1 *hotkey,
                const char *message)
{
  ProxyUserData *ud = data;
  XfceShortcutsWlXxHotkey *wmanager = ud->wmanager;
  Shortcut *shortcut = g_hash_table_lookup (wmanager->shortcuts, ud->shortcut_id);

  if (shortcut != NULL)
    {
      gchar *shortcut_id = g_strdup (ud->shortcut_id);
      g_hash_table_remove (wmanager->shortcuts, shortcut_id);

      GError *error = g_error_new_literal (XFCE_SHORTCUTS_MANAGER_ERROR,
                                           XFCE_SHORTCUTS_MANAGER_ERROR_BIND_REVOKED,
                                           message);
      g_signal_emit_by_name (wmanager, "error", shortcut_id, error);
      g_error_free (error);
      g_free (shortcut_id);
    }
}



static void
hotkey_triggered (void *data,
                  struct xx_hotkey_v1 *hotkey,
                  uint32_t serial,
                  uint32_t time)
{
  ProxyUserData *ud = data;
  XfceShortcutsWlXxHotkey *wmanager = ud->wmanager;
  Shortcut *shortcut = g_hash_table_lookup (wmanager->shortcuts, ud->shortcut_id);

  if (shortcut != NULL)
    {
      gboolean is_deferred = shortcut->wants_activation && wmanager->activation_manager != NULL
                               ? defer_signal_emission (ud, shortcut, PENDING_SIGNAL_ACTIVATED, serial, time)
                               : FALSE;

      if (!is_deferred)
        g_signal_emit_by_name (wmanager, "activated", ud->shortcut_id, (guint64) time, NULL);
    }
}



static void
hotkey_released (void *data,
                 struct xx_hotkey_v1 *hotkey,
                 uint32_t serial,
                 uint32_t time)
{
  ProxyUserData *ud = data;
  XfceShortcutsWlXxHotkey *wmanager = ud->wmanager;
  Shortcut *shortcut = g_hash_table_lookup (wmanager->shortcuts, ud->shortcut_id);

  if (shortcut != NULL)
    {
      gboolean is_deferred = shortcut->wants_activation && wmanager->activation_manager != NULL
                               ? defer_signal_emission (ud, shortcut, PENDING_SIGNAL_DEACTIVATED, serial, time)
                               : FALSE;

      if (!is_deferred)
        g_signal_emit_by_name (wmanager, "deactivated", ud->shortcut_id, (guint64) time, NULL);
    }
}



static void
activation_done (void *data,
                 struct xdg_activation_token_v1 *activation,
                 const char *token)
{
  ProxyUserData *ud = data;
  XfceShortcutsWlXxHotkey *wmanager = ud->wmanager;
  Shortcut *shortcut = g_hash_table_lookup (wmanager->shortcuts, ud->shortcut_id);

  if (shortcut != NULL)
    {
      // While compositors will most likely respond to activation token requests in
      // the order they're received, there's nothing that says they have to, so
      // make sure we only send signals if all the prior activation requests have
      // completed too.
      gboolean can_send_signal = TRUE;
      // Since a signal handler could re-enter into `XfceShortcutsManager`
      // functions, we need to gather everything up front and then avoid
      // mutating or holding references to things inside the shortcut or
      // manager while emitting.
      GList *signals_to_send = NULL;

      GList *lp = g_queue_peek_head_link (shortcut->pending_signals);
      while (lp != NULL)
        {
          GList *cur = lp;
          lp = lp->next;

          PendingSignal *pending = cur->data;
          if (pending->activation == activation)
            {
              pending->token = g_strdup (token);
              g_clear_pointer (&pending->activation, xdg_activation_token_v1_destroy);
            }

          if (pending->token == NULL)
            can_send_signal = FALSE;

          if (can_send_signal)
            {
              g_queue_delete_link (shortcut->pending_signals, cur);
              signals_to_send = g_list_append (signals_to_send, pending);
            }
        }

      // Ensure the manager and shortcut_id stay alive while we're possibly
      // emitting several signals.  The app could do things like remove this
      // shortcut or even destroy the manager.
      g_object_ref (wmanager);
      gchar *shortcut_id = g_strdup (ud->shortcut_id);

      for (lp = signals_to_send; lp != NULL; lp = lp->next)
        {
          PendingSignal *pending = lp->data;

          const gchar *signal_name;
          switch (pending->type)
            {
            case PENDING_SIGNAL_ACTIVATED:
              signal_name = "activated";
              break;
            case PENDING_SIGNAL_DEACTIVATED:
              signal_name = "deactivated";
              break;
            default:
              signal_name = NULL;
              g_assert_not_reached ();
            }

          g_signal_emit_by_name (wmanager, signal_name, shortcut_id, pending->time, pending->token);
          pending_signal_free (pending);
        }

      g_free (shortcut_id);
      g_list_free (signals_to_send);
      g_object_unref (wmanager);
    }
}



static gboolean
parse_shortcut (const gchar *shortcut_id,
                const gchar *accel_trigger,
                uint32_t *key,
                enum xx_hotkey_manager_v1_modifiers *modifiers,
                GError **error)
{
  static const struct
  {
    GdkModifierType bit;
    enum xx_hotkey_manager_v1_modifiers modifier;
  } mod_mapping[] = {
    { GDK_CONTROL_MASK, XX_HOTKEY_MANAGER_V1_MODIFIERS_CTRL },
    { GDK_MOD1_MASK, XX_HOTKEY_MANAGER_V1_MODIFIERS_ALT },
    { GDK_SHIFT_MASK, XX_HOTKEY_MANAGER_V1_MODIFIERS_SHIFT },
    { GDK_SUPER_MASK | GDK_MOD4_MASK, XX_HOTKEY_MANAGER_V1_MODIFIERS_SUPER },
  };

  GdkModifierType gmodifiers = 0;
  gtk_accelerator_parse (accel_trigger, key, &gmodifiers);

  if (*key != 0)
    {
      *modifiers = 0;
      for (gsize i = 0; i < G_N_ELEMENTS (mod_mapping); ++i)
        {
          if ((gmodifiers & mod_mapping[i].bit) != 0)
            {
              *modifiers |= mod_mapping[i].modifier;
              gmodifiers &= ~mod_mapping[i].bit;
            }
        }

      if (gmodifiers != 0)
        {
          g_set_error (error,
                       XFCE_SHORTCUTS_MANAGER_ERROR,
                       XFCE_SHORTCUTS_MANAGER_ERROR_INVALID,
                       _("Shortcut trigger \"%s\" for ID \"%s\" uses unsupported modifier(s) 0x%08x; skipping"),
                       accel_trigger,
                       shortcut_id,
                       gmodifiers);
          return FALSE;
        }
      else
        return TRUE;
    }
  else
    {
      g_set_error (error,
                   XFCE_SHORTCUTS_MANAGER_ERROR,
                   XFCE_SHORTCUTS_MANAGER_ERROR_INVALID,
                   _("Unable to parse shortcut trigger \"%s\" for ID \"%s\""),
                   accel_trigger, shortcut_id);
      return FALSE;
    }
}



// If the client wants an activation token, we have to fetch one, which means
// an asynchronous round-trip to the server, so we have to defer emitting the
// activated or deactivated signal until after that's done.
static gboolean
defer_signal_emission (ProxyUserData *ud,
                       Shortcut *shortcut,
                       PendingSignalType signal_type,
                       uint32_t serial,
                       uint32_t time)
{
  GdkSeat *seat = shortcut->seat != NULL ? shortcut->seat : gdk_display_get_default_seat (gdk_display_get_default ());
  struct wl_seat *wl_seat = seat != NULL ? gdk_wayland_seat_get_wl_seat (seat) : NULL;

  if (wl_seat != NULL)
    {
      PendingSignal *pending = g_new0 (PendingSignal, 1);
      pending->type = signal_type;
      pending->time = time;
      pending->activation = xdg_activation_v1_get_activation_token (ud->wmanager->activation_manager);

      xdg_activation_token_v1_set_app_id (pending->activation,
                                          _xfce_shortcuts_manager_get_app_id (XFCE_SHORTCUTS_MANAGER (ud->wmanager)));
      xdg_activation_token_v1_set_serial (pending->activation, serial, wl_seat);
      xdg_activation_token_v1_commit (pending->activation);
      xdg_activation_token_v1_add_listener (pending->activation, &activation_listener, ud);

      g_queue_push_tail (shortcut->pending_signals, pending);

      return TRUE;
    }
  else
    return FALSE;
}



static void
pending_signal_free (PendingSignal *pending)
{
  if (pending->activation != NULL)
    xdg_activation_token_v1_destroy (pending->activation);
  g_free (pending->token);
  g_free (pending);
}



static void
pending_commit_free (PendingCommit *pending)
{
  g_free (pending->description);
  if (pending->seat != NULL)
    g_object_unref (pending->seat);
  g_free (pending);
}



static void
shortcut_free (Shortcut *shortcut)
{
  g_queue_free_full (shortcut->pending_signals, (GDestroyNotify) pending_signal_free);
  g_queue_free_full (shortcut->pending_commits, (GDestroyNotify) pending_commit_free);
  g_free (shortcut->pending_description);
  if (shortcut->pending_seat != NULL)
    g_object_unref (shortcut->pending_seat);
  ProxyUserData *data = xx_hotkey_v1_get_user_data (shortcut->hotkey);
  g_free (data);
  xx_hotkey_v1_destroy (shortcut->hotkey);
  g_free (shortcut->description);
  if (shortcut->seat != NULL)
    g_object_unref (shortcut->seat);
  g_free (shortcut);
}



XfceShortcutsManager *
_xfce_shortcuts_wl_xx_hotkey_new (const gchar *app_id,
                                  struct xx_hotkey_manager_v1 *hotkey_manager,
                                  struct xdg_activation_v1 *activation_manager)
{
  g_return_val_if_fail (hotkey_manager != NULL, NULL);

  XfceShortcutsWlXxHotkey *manager = g_object_new (XFCE_TYPE_SHORTCUTS_WL_XX_HOTKEY,
                                                   "app-id", app_id,
                                                   NULL);
  xx_hotkey_manager_v1_set_app_id (hotkey_manager, app_id);
  manager->hotkey_manager = hotkey_manager;
  manager->activation_manager = activation_manager;

  return XFCE_SHORTCUTS_MANAGER (manager);
}
