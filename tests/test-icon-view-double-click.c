/*
 * Regression test for double-clicking an XfceIconView item that the first
 * click scrolls out from under the pointer.
 *
 * Clicking a partially visible item calls xfce_icon_view_scroll_to_item(),
 * which moves the item's cells under a pointer that does not move.  The
 * second click of a double-click is reported at that unchanged screen
 * position, where the original item is no longer (or where a different item
 * is).  The view must still activate the item the gesture started on, must
 * never activate an item that happened to move under the pointer instead,
 * and must keep tracking the right row when the model changes between the
 * two clicks.
 *
 * The test drives a real XfceIconView in a GtkScrolledWindow.  Events are
 * injected at bin-window coordinates, with the x/y root coordinates a real
 * event at the same screen position would carry.  Both event sequences GDK
 * can produce for the second click are covered:
 *
 *   - GDK_BUTTON_PRESS followed by GDK_2BUTTON_PRESS, and
 *   - only GDK_BUTTON_PRESS, which is what GDK sends when the scroll moved
 *     the bin window far enough that it no longer considers the presses a
 *     double click (GDK compares them in window coordinates).
 *
 * A double click must be recognized through the configured double-click
 * time and distance in both cases; a click outside them is not a double
 * click.
 */

#include <gtk/gtk.h>
#include <libxfce4ui/libxfce4ui.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define N_ITEMS 16
#define VIEW_W 170
#define VIEW_H 140
#define ICON_W 32
#define ITEM_W 110

enum
{
  COL_PIXBUF,
  COL_TEXT,
  COL_LABEL,
  N_COLUMNS
};

typedef struct
{
  XfceIconView *view;
  GtkTreeModel *model;
  GtkAdjustment *vadjustment;
  GdkWindow *bin_window;

  /* a position (view coordinates) at which the first click hits an item and
   * the scroll it causes moves that item away from the pointer */
  gint repro_x;
  gint repro_y;
  gint repro_scroll;
  gint repro_path;
  gchar *repro_label;

  gint n_activated;
  gint activated_path;
  gchar *activated_label;

  gint n_failures;
} Fixture;

static void
pump (gint ms)
{
  GTimer *timer = g_timer_new ();

  do
    {
      gtk_main_iteration_do (FALSE);
      g_usleep (1000);
    }
  while (g_timer_elapsed (timer, NULL) * 1000.0 < ms);

  g_timer_destroy (timer);
}

static gint
scroll_value (Fixture *f)
{
  return (gint) gtk_adjustment_get_value (f->vadjustment);
}

static void
set_scroll (Fixture *f,
            gint value)
{
  gtk_adjustment_set_value (f->vadjustment, value);
  pump (20);
}

/* the label of the item under a position in view coordinates, or NULL */
static gchar *
label_at (Fixture *f,
          gint x,
          gint y_view)
{
  GtkTreePath *path = NULL;
  GtkTreeIter iter;
  gchar *label = NULL;

  if (xfce_icon_view_get_item_at_pos (f->view, x, y_view + scroll_value (f), &path, NULL))
    {
      if (gtk_tree_model_get_iter (f->model, &iter, path))
        gtk_tree_model_get (f->model, &iter, COL_LABEL, &label, -1);
    }

  gtk_tree_path_free (path);

  return label;
}

/* the index of the row under a position in view coordinates, or -1 */
static gint
path_at (Fixture *f,
         gint x,
         gint y_view)
{
  GtkTreePath *path;
  gint index = -1;

  if (xfce_icon_view_get_item_at_pos (f->view, x, y_view + scroll_value (f), &path, NULL))
    {
      if (gtk_tree_path_get_depth (path) > 0)
        index = gtk_tree_path_get_indices (path)[0];
    }

  gtk_tree_path_free (path);

  return index;
}

/* Inject one event at a position in view coordinates.  The view scrolls the
 * bin window under the pointer, so the same view position always maps to the
 * same root (screen) position, which is what the view compares between the
 * presses. */
static void
put_event (Fixture *f,
           GdkEventType type,
           gint x,
           gint y_view,
           guint32 time)
{
  GdkEvent *event;
  GdkDevice *device;
  gint y, x_root, y_root;

  y = y_view + scroll_value (f);
  device = gdk_seat_get_pointer (gdk_display_get_default_seat (gdk_display_get_default ()));
  gdk_window_get_root_coords (f->bin_window, x, y, &x_root, &y_root);

  event = gdk_event_new (type);
  event->button.window = g_object_ref (f->bin_window);
  event->button.send_event = TRUE;
  event->button.time = time;
  event->button.x = x;
  event->button.y = y;
  event->button.x_root = x_root;
  event->button.y_root = y_root;
  event->button.axes = NULL;
  event->button.state = 0;
  event->button.button = 1;
  event->button.device = device;

  gdk_event_put (event);
  gdk_event_free (event);

  pump (10);
}

static void
press_release (Fixture *f,
               gint x,
               gint y_view,
               guint32 time)
{
  put_event (f, GDK_BUTTON_PRESS, x, y_view, time);
  put_event (f, GDK_BUTTON_RELEASE, x, y_view, time + 10);
}

/* The second click as GDK delivers it when it still recognizes a double
 * click: GDK_BUTTON_PRESS followed by GDK_2BUTTON_PRESS with the same time. */
static void
double_click_with_2button (Fixture *f,
                           gint x,
                           gint y_view,
                           guint32 time)
{
  press_release (f, x, y_view, time);
  put_event (f, GDK_BUTTON_PRESS, x, y_view, time + 80);
  put_event (f, GDK_2BUTTON_PRESS, x, y_view, time + 80);
  put_event (f, GDK_BUTTON_RELEASE, x, y_view, time + 90);
  pump (50);
}

/* The second click as GDK delivers it when the first click scrolled the bin
 * window: only a plain GDK_BUTTON_PRESS, no GDK_2BUTTON_PRESS. */
static void
double_click_press_only (Fixture *f,
                         gint x,
                         gint y_view,
                         guint32 time)
{
  press_release (f, x, y_view, time);
  press_release (f, x, y_view, time + 80);
  pump (50);
}

static void
on_item_activated (XfceIconView *view,
                   GtkTreePath *path,
                   gpointer data)
{
  Fixture *f = data;
  GtkTreeIter iter;
  gchar *label = NULL;

  if (gtk_tree_model_get_iter (f->model, &iter, path))
    gtk_tree_model_get (f->model, &iter, COL_LABEL, &label, -1);

  f->n_activated++;
  f->activated_path = (gtk_tree_path_get_depth (path) > 0) ? gtk_tree_path_get_indices (path)[0] : -1;
  g_free (f->activated_label);
  f->activated_label = label;
}

static void
reset_activation (Fixture *f)
{
  f->n_activated = 0;
  f->activated_path = -1;
  g_free (f->activated_label);
  f->activated_label = NULL;
}

static GtkTreeModel *
new_model (const gchar *prefix)
{
  GtkListStore *store;
  GdkPixbuf *pixbuf;
  GtkTreeIter iter;
  gchar *label;
  gint i;

  store = gtk_list_store_new (N_COLUMNS, GDK_TYPE_PIXBUF, G_TYPE_STRING, G_TYPE_STRING);
  pixbuf = gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, ICON_W, ICON_W);
  gdk_pixbuf_fill (pixbuf, 0x336699ff);

  for (i = 0; i < N_ITEMS; i++)
    {
      label = g_strdup_printf ("%s %02d", prefix, i);
      gtk_list_store_append (store, &iter);
      gtk_list_store_set (store, &iter,
                          COL_PIXBUF, pixbuf,
                          COL_TEXT, label,
                          COL_LABEL, label,
                          -1);
      g_free (label);
    }

  g_object_unref (pixbuf);

  return GTK_TREE_MODEL (store);
}

static void
use_model (Fixture *f,
           GtkTreeModel *model)
{
  GtkTreeModel *old = f->model;

  xfce_icon_view_set_model (f->view, model);
  f->model = model;
  if (old != NULL)
    g_object_unref (old);
  pump (300);
}

/* Find a position at which the first click hits an item and the scroll it
 * causes moves that item out from under the pointer. */
static gboolean
find_repro (Fixture *f)
{
  static const gint scrolls[] = { 0, 20, 41 };
  GtkAllocation allocation;
  gint x_hit = -1;
  gint si, y, x;

  gtk_widget_get_allocation (GTK_WIDGET (f->view), &allocation);

  for (x = 4; x < allocation.width - 4 && x_hit < 0; x += 2)
    {
      gchar *label = label_at (f, x, 20);
      if (label != NULL)
        {
          x_hit = x;
          g_free (label);
        }
    }

  if (x_hit < 0)
    return FALSE;

  for (si = 0; si < (gint) G_N_ELEMENTS (scrolls); si++)
    {
      for (y = allocation.height - 1; y >= 0; y--)
        {
          gchar *before, *after;
          gint scroll, scroll_after;

          set_scroll (f, scrolls[si]);
          scroll = scroll_value (f);
          before = label_at (f, x_hit, y);
          if (before == NULL)
            continue;

          f->repro_path = path_at (f, x_hit, y);
          press_release (f, x_hit, y, 3000);

          scroll_after = scroll_value (f);
          if (scroll_after == scroll)
            {
              g_free (before);
              continue;
            }

          after = label_at (f, x_hit, y);
          if (after != NULL && strcmp (after, before) == 0)
            {
              /* the scroll did not move the item away from the pointer */
              g_free (before);
              g_free (after);
              continue;
            }

          f->repro_x = x_hit;
          f->repro_y = y;
          f->repro_scroll = scroll;
          f->repro_label = before;

          g_free (after);
          return TRUE;
        }
    }

  return FALSE;
}

/* Prepare the repro position with a fresh model and return the label of the
 * item under the pointer before the first click. */
static gchar *
prepare_repro (Fixture *f)
{
  gchar *label;

  use_model (f, new_model ("item"));
  set_scroll (f, f->repro_scroll);
  label = label_at (f, f->repro_x, f->repro_y);
  reset_activation (f);

  return label;
}

static gchar *
prepare_visible (Fixture *f)
{
  gchar *label;

  use_model (f, new_model ("item"));
  set_scroll (f, 0);
  label = label_at (f, f->repro_x, 20);
  reset_activation (f);

  return label;
}

static void
check (Fixture *f,
       const gchar *name,
       gboolean ok,
       const gchar *detail)
{
  printf ("  %-58s %s%s%s\n", name, ok ? "PASS" : "FAIL",
          detail != NULL ? "  " : "", detail != NULL ? detail : "");

  if (!ok)
    f->n_failures++;
}

static gboolean
check_activation (Fixture *f,
                  const gchar *expected_label,
                  gint expected_count)
{
  if (f->n_activated != expected_count)
    return FALSE;

  if (expected_count == 0)
    return f->activated_label == NULL;

  return f->activated_label != NULL && expected_label != NULL
         && strcmp (f->activated_label, expected_label) == 0;
}

static void
report_activation (Fixture *f,
                   const gchar *expected,
                   gchar *detail,
                   gsize detail_size)
{
  g_snprintf (detail, detail_size, "activated %d '%s' (expected '%s')",
              f->n_activated,
              f->activated_label != NULL ? f->activated_label : "",
              expected != NULL ? expected : "");
}

int
main (int argc,
      char **argv)
{
  Fixture f;
  GtkWidget *window, *scrolled;
  GtkAllocation allocation;
  GtkSettings *settings;
  gchar detail[256];
  gchar *label;
  gint double_click_time = 400;
  gint double_click_distance = 5;
  gint i;
  GList *children;

  if (!gtk_init_check (&argc, &argv))
    {
      g_printerr ("SKIP: no display\n");
      return 77;
    }

  memset (&f, 0, sizeof (f));
  f.activated_path = -1;

  window = gtk_window_new (GTK_WINDOW_TOPLEVEL);
  gtk_window_set_default_size (GTK_WINDOW (window), VIEW_W, VIEW_H);
  gtk_window_move (GTK_WINDOW (window), 50, 50);

  f.view = XFCE_ICON_VIEW (xfce_icon_view_new ());
  xfce_icon_view_set_selection_mode (f.view, GTK_SELECTION_SINGLE);
  xfce_icon_view_set_columns (f.view, 1);
  xfce_icon_view_set_item_width (f.view, ITEM_W);

  scrolled = gtk_scrolled_window_new (NULL, NULL);
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scrolled),
                                  GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_container_add (GTK_CONTAINER (scrolled), GTK_WIDGET (f.view));
  gtk_container_add (GTK_CONTAINER (window), scrolled);

  f.model = new_model ("item");
  g_object_set (f.view, "pixbuf-column", COL_PIXBUF, NULL);
  xfce_icon_view_set_model (f.view, f.model);

  g_signal_connect (f.view, "item-activated", G_CALLBACK (on_item_activated), &f);

  gtk_widget_show_all (window);
  pump (400);

  gtk_widget_get_allocation (GTK_WIDGET (f.view), &allocation);
  g_object_get (f.view, "vadjustment", &f.vadjustment, NULL);

  children = gdk_window_get_children (gtk_widget_get_window (GTK_WIDGET (f.view)));
  if (children != NULL)
    {
      f.bin_window = GDK_WINDOW (children->data);
      g_list_free (children);
    }

  if (f.bin_window == NULL)
    {
      g_printerr ("SKIP: could not find the icon view's bin window\n");
      return 77;
    }

  if (gtk_adjustment_get_upper (f.vadjustment) <= gtk_adjustment_get_page_size (f.vadjustment))
    {
      g_printerr ("SKIP: the content fits into the viewport, nothing to scroll\n");
      return 77;
    }

  settings = gtk_widget_get_settings (GTK_WIDGET (f.view));
  g_object_get (settings, "gtk-double-click-time", &double_click_time, NULL);
  g_object_get (settings, "gtk-double-click-distance", &double_click_distance, NULL);

  printf ("libxfce4ui icon view double-click test (%dx%d view, %dpx items,\n"
          "  double-click time %d ms, distance %d px)\n",
          allocation.width, allocation.height, ITEM_W,
          double_click_time, double_click_distance);

  if (!find_repro (&f))
    {
      g_printerr ("SKIP: no position found where a click scrolls the item away\n");
      return 77;
    }

  printf ("  repro position: view (%d,%d), scroll %d, item '%s' at path %d\n",
          f.repro_x, f.repro_y, f.repro_scroll, f.repro_label, f.repro_path);

  /* 1. an ordinary double click on a fully visible item still activates it
   *    exactly once, and a second double click does so again */
  label = prepare_visible (&f);
  double_click_with_2button (&f, f.repro_x, 20, 1000);
  report_activation (&f, label, detail, sizeof (detail));
  check (&f, "ordinary double click activates the item once",
         check_activation (&f, label, 1), detail);

  reset_activation (&f);
  double_click_with_2button (&f, f.repro_x, 20, 2000);
  report_activation (&f, label, detail, sizeof (detail));
  check (&f, "a second double click activates it again",
         check_activation (&f, label, 1), detail);
  g_free (label);

  /* 2. the scroll bug with the full GDK event sequence (2BUTTON_PRESS) */
  label = prepare_repro (&f);
  double_click_with_2button (&f, f.repro_x, f.repro_y, 3000);
  report_activation (&f, label, detail, sizeof (detail));
  check (&f, "scrolled double click with GDK_2BUTTON_PRESS activates once",
         check_activation (&f, label, 1), detail);
  g_free (label);

  /* 3. the scroll bug as GDK really reports it after a scroll: only a second
   *    GDK_BUTTON_PRESS, no GDK_2BUTTON_PRESS */
  label = prepare_repro (&f);
  double_click_press_only (&f, f.repro_x, f.repro_y, 4000);
  report_activation (&f, label, detail, sizeof (detail));
  check (&f, "scrolled double click without GDK_2BUTTON_PRESS activates once",
         check_activation (&f, label, 1), detail);
  g_free (label);

  /* 4. scrolling between the clicks moves a different item under the
   *    pointer: the item the gesture started on is activated, never the one
   *    under the pointer */
  label = prepare_repro (&f);
  {
    gint first_scroll, scroll2 = -1;
    static const gint deltas[] = { 20, 40, 60, 80, 100, -20, -40, -60 };
    gchar *other = NULL;

    press_release (&f, f.repro_x, f.repro_y, 5000);
    first_scroll = scroll_value (&f);

    for (i = 0; i < (gint) G_N_ELEMENTS (deltas) && scroll2 < 0; i++)
      {
        gint value = first_scroll + deltas[i];
        gchar *candidate;

        if (value < 0
            || value > gtk_adjustment_get_upper (f.vadjustment)
                         - gtk_adjustment_get_page_size (f.vadjustment))
          continue;

        set_scroll (&f, value);
        candidate = label_at (&f, f.repro_x, f.repro_y);
        if (candidate != NULL && strcmp (candidate, label) != 0)
          {
            other = candidate;
            scroll2 = value;
          }
        else
          {
            g_free (candidate);
          }
      }

    if (scroll2 < 0)
      {
        printf ("  %-58s SKIP (no scroll puts another item under the pointer)\n",
                "second click over another item activates the original");
      }
    else
      {
        put_event (&f, GDK_BUTTON_PRESS, f.repro_x, f.repro_y, 5080);
        put_event (&f, GDK_2BUTTON_PRESS, f.repro_x, f.repro_y, 5080);
        put_event (&f, GDK_BUTTON_RELEASE, f.repro_x, f.repro_y, 5090);
        pump (50);

        g_snprintf (detail, sizeof (detail), "activated %d '%s' (expected '%s', pointer over '%s')",
                    f.n_activated,
                    f.activated_label != NULL ? f.activated_label : "",
                    label, other);
        check (&f, "second click over another item activates the original",
               check_activation (&f, label, 1), detail);
        g_free (other);
      }

    set_scroll (&f, first_scroll);
  }
  g_free (label);

  /* 5. a second click beyond the double-click interval is not a double click */
  label = prepare_repro (&f);
  press_release (&f, f.repro_x, f.repro_y, 6000);
  press_release (&f, f.repro_x, f.repro_y, 6000 + double_click_time + 100);
  pump (50);
  report_activation (&f, NULL, detail, sizeof (detail));
  check (&f, "second click beyond the double-click time activates nothing",
         check_activation (&f, NULL, 0), detail);

  /* ... and a second click beyond the double-click distance is no double
   * click either */
  reset_activation (&f);
  set_scroll (&f, 0);
  press_release (&f, f.repro_x, 20, 7000);
  press_release (&f, f.repro_x, 20 + 2 * double_click_distance + 10, 7080);
  pump (50);
  report_activation (&f, NULL, detail, sizeof (detail));
  check (&f, "second click beyond the double-click distance activates nothing",
         check_activation (&f, NULL, 0), detail);
  g_free (label);

  /* 6. an empty-space double click activates nothing */
  label = prepare_visible (&f);
  g_free (label);
  {
    gint x_empty = -1, y_empty = -1;

    for (i = 2; i < allocation.height - 2 && y_empty < 0; i += 2)
      {
        gint x;

        for (x = 2; x < allocation.width - 2; x += 2)
          {
            gchar *hit = label_at (&f, x, i);
            if (hit == NULL)
              {
                x_empty = x;
                y_empty = i;
                break;
              }
            g_free (hit);
          }
      }

    if (x_empty < 0)
      {
        printf ("  %-58s SKIP (no empty position found)\n",
                "double click on empty space activates nothing");
      }
    else
      {
        reset_activation (&f);
        double_click_with_2button (&f, x_empty, y_empty, 8000);
        report_activation (&f, NULL, detail, sizeof (detail));
        check (&f, "double click on empty space activates nothing",
               check_activation (&f, NULL, 0), detail);
      }
  }

  /* 7. a row inserted before the clicked row between the clicks */
  label = prepare_repro (&f);
  {
    GtkTreeIter iter;
    gint path = f.repro_path;

    press_release (&f, f.repro_x, f.repro_y, 9000);
    gtk_list_store_insert (GTK_LIST_STORE (f.model), &iter, path);
    gtk_list_store_set (GTK_LIST_STORE (f.model), &iter,
                        COL_PIXBUF, NULL, COL_TEXT, "inserted", COL_LABEL, "inserted", -1);
    pump (50);

    press_release (&f, f.repro_x, f.repro_y, 9080);
    pump (50);

    g_snprintf (detail, sizeof (detail), "activated %d '%s' at path %d (expected '%s')",
                f.n_activated,
                f.activated_label != NULL ? f.activated_label : "",
                f.activated_path, label);
    check (&f, "row inserted before the clicked row: original item activated",
           check_activation (&f, label, 1), detail);
  }
  g_free (label);

  /* 8. the clicked row deleted between the clicks: nothing is activated, in
   *    particular not the row that moved into its place */
  label = prepare_repro (&f);
  {
    GtkTreeIter iter;
    gint path = f.repro_path;
    gchar *replacement;

    press_release (&f, f.repro_x, f.repro_y, 10000);
    if (gtk_tree_model_iter_nth_child (f.model, &iter, NULL, path))
      gtk_list_store_remove (GTK_LIST_STORE (f.model), &iter);
    pump (50);

    replacement = label_at (&f, f.repro_x, f.repro_y);
    put_event (&f, GDK_BUTTON_PRESS, f.repro_x, f.repro_y, 10080);
    put_event (&f, GDK_2BUTTON_PRESS, f.repro_x, f.repro_y, 10080);
    put_event (&f, GDK_BUTTON_RELEASE, f.repro_x, f.repro_y, 10090);
    pump (50);

    g_snprintf (detail, sizeof (detail), "activated %d '%s' (pointer now over '%s')",
                f.n_activated,
                f.activated_label != NULL ? f.activated_label : "",
                replacement != NULL ? replacement : "nothing");
    check (&f, "deleted clicked row: nothing activated",
           check_activation (&f, NULL, 0), detail);
    g_free (replacement);
  }
  g_free (label);

  /* 9. rows reordered between the clicks: the original row is still activated */
  label = prepare_repro (&f);
  {
    GtkTreeIter a, b;
    gint path = f.repro_path;

    press_release (&f, f.repro_x, f.repro_y, 11000);
    if (gtk_tree_model_iter_nth_child (f.model, &a, NULL, path))
      {
        b = a;
        for (i = 0; i < 5; i++)
          {
            if (!gtk_tree_model_iter_next (f.model, &b))
              {
                b = a;
                break;
              }
          }
        gtk_list_store_swap (GTK_LIST_STORE (f.model), &a, &b);
      }
    pump (50);

    press_release (&f, f.repro_x, f.repro_y, 11080);
    pump (50);

    g_snprintf (detail, sizeof (detail), "activated %d '%s' at path %d (expected '%s')",
                f.n_activated,
                f.activated_label != NULL ? f.activated_label : "",
                f.activated_path, label);
    check (&f, "rows reordered: original item activated",
           check_activation (&f, label, 1), detail);
  }
  g_free (label);

  /* 10. the model is replaced between the clicks: the remembered row must
   *     not be activated from the old model */
  label = prepare_repro (&f);
  {
    GtkTreeModel *old = f.model;
    GtkTreeModel *replacement = new_model ("new");

    press_release (&f, f.repro_x, f.repro_y, 12000);
    /* do not drop the old model: a stale row reference would still resolve */
    xfce_icon_view_set_model (f.view, replacement);
    f.model = replacement;
    pump (300);

    put_event (&f, GDK_BUTTON_PRESS, f.repro_x, f.repro_y, 12080);
    put_event (&f, GDK_2BUTTON_PRESS, f.repro_x, f.repro_y, 12080);
    put_event (&f, GDK_BUTTON_RELEASE, f.repro_x, f.repro_y, 12090);
    pump (50);

    report_activation (&f, NULL, detail, sizeof (detail));
    check (&f, "model replaced: nothing activated from the old model",
           check_activation (&f, NULL, 0), detail);

    g_object_unref (old);
  }
  g_free (label);

  /* 11. single-click mode keeps activating on release and ignores
   *     double-click events */
  label = prepare_visible (&f);
  xfce_icon_view_set_single_click (f.view, TRUE);
  press_release (&f, f.repro_x, 20, 13000);
  pump (50);
  g_snprintf (detail, sizeof (detail), "activated %d '%s' on release",
              f.n_activated, f.activated_label != NULL ? f.activated_label : "");
  check (&f, "single-click mode activates the item on release",
         check_activation (&f, label, 1), detail);

  reset_activation (&f);
  put_event (&f, GDK_2BUTTON_PRESS, f.repro_x, 20, 13080);
  pump (50);
  report_activation (&f, NULL, detail, sizeof (detail));
  check (&f, "single-click mode ignores double-click events",
         check_activation (&f, NULL, 0), detail);
  xfce_icon_view_set_single_click (f.view, FALSE);
  g_free (label);

  printf ("RESULT: %s\n", f.n_failures == 0 ? "PASS" : "FAIL");

  gtk_widget_destroy (window);
  while (gtk_events_pending ())
    gtk_main_iteration ();

  g_object_unref (f.model);

  return f.n_failures == 0 ? 0 : 1;
}
