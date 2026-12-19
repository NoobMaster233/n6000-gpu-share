// Minimal libva-only program. Test VPP and both directions of image transfer.
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <va/va.h>
#include <va/va_drm.h>
#include <va/va_vpp.h>

#define VA(x)                                                                                      \
  do {                                                                                             \
    VAStatus rc = (x);                                                                             \
    if (rc) {                                                                                      \
      fprintf(stderr, "%s failed at line %d: %s\n", #x, __LINE__, vaErrorStr(rc));                 \
      return 1;                                                                                    \
    }                                                                                              \
  } while (0)
int main(void) {
  int fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC), major, minor, n;
  if (fd < 0) {
    perror("render");
    return 1;
  }
  VADisplay d = vaGetDisplayDRM(fd);
  if (!d)
    return 1;
  VA(vaInitialize(d, &major, &minor));
  printf("libva %d.%d %s\n", major, minor, vaQueryVendorString(d));
  VAImageFormat formats[128] = {0}, fmt = {0};
  if (vaMaxNumImageFormats(d) > 128)
    return 2;
  VA(vaQueryImageFormats(d, formats, &n));
  for (int i = 0; i < n; i++)
    if (formats[i].fourcc == VA_FOURCC_NV12)
      fmt = formats[i];
  if (!fmt.fourcc)
    return 2;
  VASurfaceID s[2];
  VAImage im[2];
  VAConfigID cfg;
  VAContextID ctx;
  VA(vaCreateConfig(d, VAProfileNone, VAEntrypointVideoProc, NULL, 0, &cfg));
  for (int j = 0; j < 2; j++) {
    VA(vaCreateSurfaces(d, VA_RT_FORMAT_YUV420, 640 >> j, 384 >> j, &s[j], 1, NULL, 0));
    VA(vaCreateImage(d, &fmt, 640 >> j, 384 >> j, &im[j]));
  }
  VA(vaCreateContext(d, cfg, 320, 192, VA_PROGRESSIVE, &s[1], 1, &ctx));
  int checked = 0, maxdelta = 0;
  for (int i = 0; i < 12; i++) {
    void *p = NULL;
    VA(vaMapBuffer(d, im[0].buf, &p));
    int v = 24 + i * 18;
    for (int j = 0; j < 2; j++)
      for (int y = 0; y < (384 >> j); y++)
        for (int x = 0; x < 640; x++)
          ((uint8_t *)p)[im[0].offsets[j] + im[0].pitches[j] * y + x] = j ? 128 : v;
    VA(vaUnmapBuffer(d, im[0].buf));
    VA(vaPutImage(d, s[0], im[0].image_id, 0, 0, 640, 384, 0, 0, 640, 384));
    VAProcPipelineParameterBuffer pp = {.surface = s[0]};
    VABufferID buf;
    VA(vaCreateBuffer(d, ctx, VAProcPipelineParameterBufferType, sizeof(pp), 1, &pp, &buf));
    VA(vaBeginPicture(d, ctx, s[1]));
    VA(vaRenderPicture(d, ctx, &buf, 1));
    VA(vaEndPicture(d, ctx));
    VA(vaSyncSurface(d, s[1]));
    VA(vaDestroyBuffer(d, buf));
    VA(vaGetImage(d, s[1], 0, 0, 320, 192, im[1].image_id));
    VA(vaMapBuffer(d, im[1].buf, &p));
    for (int j = 0; j < 2; j++)
      for (int y = 0; y < (192 >> j); y++)
        for (int x = 0; x < 320; x++) {
          int delta =
              abs((int)((uint8_t *)p)[im[1].offsets[j] + im[1].pitches[j] * y + x] - (j ? 128 : v));
          if (delta > maxdelta)
            maxdelta = delta;
          checked++;
        }
    VA(vaUnmapBuffer(d, im[1].buf));
  }
  VA(vaDestroyContext(d, ctx));
  for (int i = 0; i < 2; i++)
    VA(vaDestroyImage(d, im[i].image_id));
  VA(vaDestroySurfaces(d, s, 2));
  VA(vaDestroyConfig(d, cfg));
  VA(vaTerminate(d));
  close(fd);
  printf("LIBVA_VPP_12_FRAMES bytes=%d max_abs_error=%d\n", checked, maxdelta);
  return maxdelta > 1;
}
