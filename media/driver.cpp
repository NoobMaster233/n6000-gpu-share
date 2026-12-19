// VA-API driver for fnOS, one VSOCK connection per VADisplay.
#include "wire.hpp"
#include <va/va_backend.h>
#include <va/va_backend_vpp.h>
#include <initializer_list>
using C = VADriverContextP;
struct Mem {
  U type = 0, bytes = 0;
  Data buf;
  VACodedBufferSegment coded{};
  bool mapped = false, download = false;
};
struct Client {
  int fd = -1;
  std::mutex mu;
  Data out;
  Msg r{};
  std::map<U, VideoCapsData> infos;
  std::map<U, Mem> buffers;
  std::map<U, VAImage> images;
  ~Client() {
    if (fd >= 0)
      close(fd);
  }
  bool openbridge() {
    Key key{};
    if (!keyfile(key, "/etc/n6000-share/session"))
      return false;
    fd = socket(AF_VSOCK, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
      return false;
    setlimit(fd, 4);
    sockaddr_vm dest{};
    dest.svm_family = AF_VSOCK;
    dest.svm_cid = VMADDR_CID_HOST;
    dest.svm_port = port;
    if (connect(fd, (sockaddr *)&dest, sizeof dest) || !io(fd, key.data(), key.size(), true))
      return false;
    if (call(Hello))
      return false;
    setlimit(fd, 30);
    return true;
  }
  int call(Op op, std::initializer_list<U> a = {}, const void *p = nullptr, size_t n = 0) {
    Msg q;
    q.op = op;
    if (a.size() > 12)
      return bad;
    std::copy(a.begin(), a.end(), q.a);
    if (fd < 0 || !writemsg(fd, q, p, n) || !readmsg(fd, r, out) || r.op != q.op) {
      if (fd >= 0)
        close(fd);
      fd = -1;
      return VA_STATUS_ERROR_OPERATION_FAILED;
    }
    if (getenv("N6000_VA_TRACE"))
      fprintf(stderr, "n6000 op=%u a=%u,%u,%u,%u send=%zu recv=%zu status=%d\n", op, q.a[0], q.a[1],
              q.a[2], q.a[3], n, out.size(), r.status);
    return r.status;
  }
  template <typename T> int receive(T *p, int *n) {
    if (!n || r.a[0] > maxlist || !copyout(out, p, r.a[0]))
      return bad;
    *n = r.a[0];
    return 0;
  }
  int put(Op op, std::initializer_list<U> a, U t, const void *b, U len) {
    if (!b || t != VAProcPipelineParameterBufferType)
      return call(op, a, b, b ? len : 0);
    if (len != sizeof(VAProcPipelineParameterBuffer))
      return no;
    Pipeline x{};
    memcpy(&x.v, b, len);
    if (x.v.surface_region) {
      x.src = *x.v.surface_region;
      x.hasSrc = 1;
      x.v.surface_region = nullptr;
    }
    if (x.v.output_region) {
      x.dst = *x.v.output_region;
      x.hasDst = 1;
      x.v.output_region = nullptr;
    }
    if (x.v.num_filters || x.v.num_forward_references || x.v.num_backward_references ||
        x.v.num_additional_outputs || x.v.blend_state || x.v.output_hdr_metadata)
      return no;
    x.v.filters = nullptr;
    x.v.forward_references = nullptr;
    x.v.backward_references = nullptr;
    x.v.additional_outputs = nullptr;
    return call(op, a, &x, sizeof x);
  }
};
#define LOCK                                                                                       \
  auto &s = *(Client *)ctx->pDriverData;                                                           \
  std::lock_guard<std::mutex> lock(s.mu);                                                          \
  auto &x = s.r.a;                                                                                 \
  (void)x
#define CALL(...)                                                                                  \
  do {                                                                                             \
    int rc = s.call(__VA_ARGS__);                                                                  \
    if (rc)                                                                                        \
      return rc;                                                                                   \
  } while (false)
template <typename... A> static VAStatus unsupported(A...) { return no; }
static int term(C ctx) {
  delete (Client *)ctx->pDriverData;
  ctx->pDriverData = nullptr;
  return 0;
}
static int profiles(C ctx, VAProfile *p, int *n) {
  LOCK;
  CALL(Profiles);
  return s.receive(p, n);
}
static int entries(C ctx, VAProfile p, VAEntrypoint *e, int *n) {
  LOCK;
  CALL(Entries, {U(p)});
  return s.receive(e, n);
}
static int attrs(C ctx, VAProfile p, VAEntrypoint e, VAConfigAttrib *a, int n) {
  LOCK;
  CALL(GetAttrs, {U(p), U(e), U(n)}, a, n * sizeof(*a));
  return copyout(s.out, a, n) ? 0 : bad;
}
static int cfg(C ctx, VAProfile p, VAEntrypoint e, VAConfigAttrib *a, int n, U *id) {
  LOCK;
  CALL(NewCfg, {U(p), U(e), U(n)}, a, n * sizeof(*a));
  *id = x[0];
  return 0;
}
static int cfginfo(C ctx, U id, VAProfile *p, VAEntrypoint *e, VAConfigAttrib *a, int *n) {
  LOCK;
  CALL(CfgInfo, {id});
  *p = VAProfile(x[1]);
  *e = VAEntrypoint(x[2]);
  return s.receive(a, n);
}
static int surfattrs(C ctx, U id, VASurfaceAttrib *a, U *count) {
  LOCK;
  CALL(SurfaceAttrs, {id});
  if (!count)
    return bad;
  U cap = *count;
  *count = x[0];
  if (!a)
    return 0;
  if (cap < x[0])
    return VA_STATUS_ERROR_MAX_NUM_EXCEEDED;
  return copyout(s.out, a, x[0]) ? 0 : bad;
}
static int surfaces(C ctx, U fm, U w, U h, U *ids, U n, VASurfaceAttrib *a, U m) {
  LOCK;
  CALL(Surfaces, {fm, w, h, n, m}, a, m * sizeof(*a));
  return copyout(s.out, ids, n) ? 0 : bad;
}
static int surfacesold(C ctx, int w, int h, int fmt, int n, U *ids) {
  return surfaces(ctx, fmt, w, h, ids, n, nullptr, 0);
}
static int delsurfaces(C ctx, U *ids, int n) {
  LOCK;
  return s.call(DelSurfaces, {U(n)}, ids, n * sizeof(U));
}
static int context(C ctx, U c, int w, int h, int f, U *ids, int n, U *out) {
  LOCK;
  CALL(Context, {c, U(w), U(h), U(f), U(n)}, ids, n * sizeof(U));
  *out = x[0];
  return 0;
}
static int buffer(C ctx, U c, VABufferType t, U size, U count, void *p, U *id) {
  LOCK;
  U bytes = len64(uint64_t(size) * count);
  if (!bytes)
    return bad;
  int st = s.put(Buffer, {c, U(t), size, count}, t, p, bytes);
  if (st)
    return st;
  *id = x[0];
  Mem m;
  m.type = t;
  m.bytes = bytes;
  if (p && t != VASliceDataBufferType && t != VAEncCodedBufferType)
    m.buf.assign((Byte *)p, (Byte *)p + bytes);
  s.buffers[*id] = std::move(m);
  return 0;
}
static int delbuffer(C ctx, U id) {
  LOCK;
  int st = s.call(DelBuffer, {id});
  s.buffers.erase(id);
  return st;
}
static int mapbuf(C ctx, U id, void **ptr) {
  LOCK;
  auto it = s.buffers.find(id);
  if (it == s.buffers.end())
    return VA_STATUS_ERROR_INVALID_BUFFER;
  Mem &m = it->second;
  if (m.mapped || !ptr)
    return bad;
  try {
    if (m.type == VAEncCodedBufferType) {
      CALL(Download, {id});
      m.buf.swap(s.out);
      m.coded = {};
      m.coded.buf = m.buf.data();
      m.coded.size = m.buf.size();
      m.coded.status = x[0];
      *ptr = &m.coded;
    } else {
      if (m.type == VAImageBufferType && m.download) {
        CALL(Download, {id});
        if (s.out.size() != m.bytes)
          return bad;
        m.buf.swap(s.out);
      }
      m.buf.resize(m.bytes);
      *ptr = m.buf.data();
    }
  } catch (...) {
    return VA_STATUS_ERROR_ALLOCATION_FAILED;
  }
  m.mapped = true;
  return 0;
}
static int unmap(C ctx, U id) {
  LOCK;
  auto it = s.buffers.find(id);
  if (it == s.buffers.end() || !it->second.mapped)
    return VA_STATUS_ERROR_INVALID_BUFFER;
  Mem &m = it->second;
  m.mapped = false;
  if (m.type == VAEncCodedBufferType || m.type == VAImageBufferType)
    return 0;
  return s.put(Upload, {id}, m.type, m.buf.data(), m.bytes);
}
static int begin(C ctx, U id, U target) {
  LOCK;
  return s.call(Begin, {id, target});
}
static int render(C ctx, U id, U *b, int n) {
  LOCK;
  return s.call(Render, {id, U(n)}, b, n * sizeof(U));
}
template <Op op> static int simple(C ctx, U id) {
  LOCK;
  return s.call(op, {id});
}
static int syncbuf(C ctx, U id, uint64_t ns) {
  LOCK;
  return s.call(SyncBuf, {id, U(ns), U(ns >> 32)});
}
static int state(C ctx, U id, VASurfaceStatus *st) {
  LOCK;
  CALL(SurfaceStatus, {id});
  *st = VASurfaceStatus(x[0]);
  return 0;
}
static int formats(C ctx, VAImageFormat *f, int *n) {
  LOCK;
  CALL(Formats);
  return s.receive(f, n);
}
static int image(C ctx, VAImageFormat *f, int w, int h, VAImage *v) {
  LOCK;
  CALL(Image, {U(w), U(h)}, f, sizeof(*f));
  if (!copyout(s.out, v) || !v->data_size || v->data_size > maxdata)
    return bad;
  s.images[v->image_id] = *v;
  Mem m;
  m.type = VAImageBufferType;
  m.bytes = v->data_size;
  s.buffers[v->buf] = std::move(m);
  return 0;
}
static int delimage(C ctx, U id) {
  LOCK;
  auto it = s.images.find(id);
  if (it == s.images.end())
    return VA_STATUS_ERROR_INVALID_IMAGE;
  CALL(DelImage, {id});
  s.buffers.erase(it->second.buf);
  s.images.erase(it);
  return 0;
}
static int getimage(C ctx, U sf, int u, int v, U w, U h, U id) {
  LOCK;
  auto it = s.images.find(id);
  if (it == s.images.end())
    return VA_STATUS_ERROR_INVALID_IMAGE;
  CALL(GetImage, {sf, U(u), U(v), w, h, id});
  s.buffers[it->second.buf].download = true;
  return 0;
}
static int putimage(C ctx, U sf, U id, int a, int b, U c, U d, int e, int f, U g, U h) {
  LOCK;
  auto it = s.images.find(id);
  if (it == s.images.end())
    return VA_STATUS_ERROR_INVALID_IMAGE;
  Mem &m = s.buffers.at(it->second.buf);
  if (m.buf.size() != m.bytes)
    return bad;
  CALL(Upload, {it->second.buf}, m.buf.data(), m.buf.size());
  return s.call(PutImage, {sf, id, U(a), U(b), c, d, U(e), U(f), g, h});
}
static int filters(C, VAContextID, VAProcFilterType *, U *n) {
  *n = 0;
  return 0;
}
static int caps(C ctx, VAContextID c, VABufferID *, U n, VAProcPipelineCaps *p) {
  LOCK;
  if (n || !p)
    return no;
  CALL(VideoCaps, {c});
  auto &v = s.infos[c];
  if (!copyout(s.out, &v))
    return bad;
#define RESTORE(field, cnt, src)                                                                   \
  do {                                                                                             \
    if (v.caps.cnt > 64)                                                                           \
      return bad;                                                                                  \
    v.caps.field = v.caps.cnt ? v.src : nullptr;                                                   \
  } while (false)
  RESTORE(input_color_standards, num_input_color_standards, in);
  RESTORE(output_color_standards, num_output_color_standards, out);
  RESTORE(input_pixel_format, num_input_pixel_formats, input);
  RESTORE(output_pixel_format, num_output_pixel_formats, output);
  *p = v.caps;
  return 0;
}

extern "C" __attribute__((visibility("default"))) VAStatus __vaDriverInit_1_17(C ctx) {
  if (!ctx || !ctx->vtable)
    return bad;
  try {
    auto c = std::make_unique<Client>();
    if (!c->openbridge())
      return VA_STATUS_ERROR_OPERATION_FAILED;
    ctx->version_major = VA_MAJOR_VERSION;
    ctx->version_minor = VA_MINOR_VERSION;
    ctx->max_profiles = c->r.a[0];
    ctx->max_entrypoints = c->r.a[1];
    ctx->max_attributes = c->r.a[2];
    ctx->max_image_formats = c->r.a[3];
    ctx->max_subpic_formats = 1;
    ctx->max_display_attributes = 1;
    ctx->str_vendor = "Intel iHD driver for Intel(R) Gen Graphics via N6000 VSOCK VA-API";
    auto &t = *ctx->vtable;
    t.vaTerminate = term;
    t.vaQueryConfigProfiles = profiles;
    t.vaQueryConfigEntrypoints = entries;
    t.vaGetConfigAttributes = attrs;
    t.vaCreateConfig = cfg;
    t.vaDestroyConfig = simple<DelCfg>;
    t.vaQueryConfigAttributes = cfginfo;
    t.vaCreateSurfaces = surfacesold;
    t.vaCreateSurfaces2 = surfaces;
    t.vaQuerySurfaceAttributes = surfattrs;
    t.vaDestroySurfaces = delsurfaces;
    t.vaCreateContext = context;
    t.vaDestroyContext = simple<DelContext>;
    t.vaCreateBuffer = buffer;
    t.vaDestroyBuffer = delbuffer;
    t.vaBufferSetNumElements = unsupported;
    t.vaMapBuffer = mapbuf;
    t.vaUnmapBuffer = unmap;
    t.vaBeginPicture = begin;
    t.vaRenderPicture = render;
    t.vaEndPicture = simple<End>;
    t.vaSyncSurface = simple<Sync>;
    t.vaSyncBuffer = syncbuf;
    t.vaQuerySurfaceStatus = state;
    t.vaQuerySurfaceError = unsupported;
    t.vaPutSurface = unsupported;
    t.vaQueryImageFormats = formats;
    t.vaCreateImage = image;
    t.vaDeriveImage = unsupported;
    t.vaDestroyImage = delimage;
    t.vaSetImagePalette = unsupported;
    t.vaGetImage = getimage;
    t.vaPutImage = putimage;
    t.vaQuerySubpictureFormats = unsupported;
    t.vaCreateSubpicture = unsupported;
    t.vaDestroySubpicture = unsupported;
    t.vaSetSubpictureImage = unsupported;
    t.vaSetSubpictureChromakey = unsupported;
    t.vaSetSubpictureGlobalAlpha = unsupported;
    t.vaAssociateSubpicture = unsupported;
    t.vaDeassociateSubpicture = unsupported;
    t.vaQueryDisplayAttributes = unsupported;
    t.vaGetDisplayAttributes = unsupported;
    t.vaSetDisplayAttributes = unsupported;
    if (ctx->vtable_vpp) {
      auto &v = *ctx->vtable_vpp;
      v.version = VA_DRIVER_VTABLE_VPP_VERSION;
      v.vaQueryVideoProcFilters = filters;
      v.vaQueryVideoProcFilterCaps = unsupported;
      v.vaQueryVideoProcPipelineCaps = caps;
    }
    ctx->pDriverData = c.release();
    return 0;
  } catch (...) {
    return VA_STATUS_ERROR_ALLOCATION_FAILED;
  }
}
