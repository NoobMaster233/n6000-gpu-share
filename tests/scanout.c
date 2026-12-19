#include "../display/scanout.h"

static GVariant *frame(guint planes, guint x, guint offset) {
  gint handle = 3;
  guint pitch = 5120;
  return g_variant_ref_sink(g_variant_new("(@ahuuuu@au@auuuuutb)",
      g_variant_new_fixed_array(G_VARIANT_TYPE_HANDLE, &handle, 1, sizeof handle),
      x, 0u, 1280u, 720u,
      g_variant_new_fixed_array(G_VARIANT_TYPE_UINT32, &offset, 1, sizeof offset),
      g_variant_new_fixed_array(G_VARIANT_TYPE_UINT32, &pitch, 1, sizeof pitch),
      planes, 0x34325258u, 1280u, 720u, (guint64)0, TRUE));
}

int main(void) {
  Scanout s;
  g_autoptr(GVariant) single = frame(1, 0, 4096);
  g_autoptr(GVariant) cropped = frame(1, 16, 0);
  g_autoptr(GVariant) multi = frame(2, 0, 0);
  g_autoptr(GVariant) legacy = g_variant_ref_sink(g_variant_new(
      "(huuuutb)", 0, 640u, 480u, 2560u, 0x34325258u, (guint64)0, FALSE));
  g_assert_true(parse_scanout(single, TRUE, &s));
  g_assert_true(s.offset == 4096 && s.pitch == 5120 && s.handle == 3 && s.top);
  g_assert_true(s.width == 1280 && s.height == 720 && s.format == 0x34325258u);
  g_assert_false(parse_scanout(single, FALSE, &s));
  g_assert_false(parse_scanout(cropped, TRUE, &s));
  g_assert_false(parse_scanout(multi, TRUE, &s));
  g_assert_true(parse_scanout(legacy, FALSE, &s));
  g_assert_true(!s.offset && s.width == 640 && s.pitch == 2560 && !s.top);
  g_print("PASS: QEMU scanout v1 and v2\n");
  return 0;
}
