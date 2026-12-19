#pragma once
#include <gio/gio.h>

/* The display path imports the visible rectangle at the origin of a single
 * packed plane. The plane byte offset is independent of the crop origin. */
typedef struct {
  guint width, height, pitch, format, offset;
  guint64 modifier;
  gint handle;
  gboolean top;
} Scanout;

static gboolean parse_scanout(GVariant *args, gboolean v2, Scanout *s) {
  *s = (Scanout){0};
  if (v2) {
    if (!g_variant_is_of_type(args, G_VARIANT_TYPE("(ahuuuuauauuuuutb)")))
      return FALSE;
    g_autoptr(GVariant) handles = NULL;
    g_autoptr(GVariant) offsets = NULL;
    g_autoptr(GVariant) strides = NULL;
    guint x, y, planes, bw, bh;
    g_variant_get(args, "(@ahuuuu@au@auuuuutb)", &handles, &x, &y, &s->width, &s->height,
                  &offsets, &strides, &planes, &s->format, &bw, &bh, &s->modifier, &s->top);
    if (planes != 1 || g_variant_n_children(handles) != 1 ||
        g_variant_n_children(offsets) != 1 || g_variant_n_children(strides) != 1 ||
        x || y || s->width > bw || s->height > bh)
      return FALSE;
    g_variant_get_child(handles, 0, "h", &s->handle);
    g_variant_get_child(offsets, 0, "u", &s->offset);
    g_variant_get_child(strides, 0, "u", &s->pitch);
  } else {
    if (!g_variant_is_of_type(args, G_VARIANT_TYPE("(huuuutb)")))
      return FALSE;
    g_variant_get(args, "(huuuutb)", &s->handle, &s->width, &s->height, &s->pitch,
                  &s->format, &s->modifier, &s->top);
  }
  return s->handle >= 0 && s->width && s->width <= 8192 && s->height && s->height <= 8192 &&
         s->pitch && s->pitch <= 65536 && s->offset <= G_MAXINT;
}
