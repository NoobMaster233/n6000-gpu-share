// One private iHD session per VSOCK stream, isolated by the systemd socket unit.
#include "wire.hpp"
#include <va/va_drm.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <csignal>
#include <string>

static bool fits(U w, U h) {
  return w && h && w <= 4096 && h <= 4096 && uint64_t(w) * h <= 4096 * 2304;
}
static bool is_input(U t) {
  switch (t) {
  case VAPictureParameterBufferType:
  case VAIQMatrixBufferType:
  case VASliceParameterBufferType:
  case VASliceDataBufferType:
  case VAEncCodedBufferType:
  case VAEncSequenceParameterBufferType:
  case VAEncPictureParameterBufferType:
  case VAEncSliceParameterBufferType:
  case VAEncPackedHeaderParameterBufferType:
  case VAEncPackedHeaderDataBufferType:
  case VAEncMiscParameterBufferType:
  case VAProcPipelineParameterBufferType:
    return true;
  default:
    return false;
  }
}
static bool misc_ok(const Data &b) {
  if (b.size() < 8)
    return false;
  U t;
  memcpy(&t, b.data(), 4);
  return t <= 9 || t == 12 || t == 15 || t == 16;
}
struct Record {
  U type, bytes;
  std::unique_ptr<Pipeline> pipeline;
  bool initialized;
};
struct Session {
  VADisplay va = nullptr;
  Data in, out;
  Msg r{};
  std::map<U, Record> bufs;
  std::map<U, VAImage> images;
  uint64_t decoded = 0, encoded = 0, uploaded = 0, downloaded = 0;
  template <typename T> int result(T *d, size_t n = 1) {
    if (n > maxdata / sizeof(T) || (!d && n))
      return bad;
    out.resize(n * sizeof(T));
    if (n)
      memcpy(out.data(), d, out.size());
    return 0;
  }
  template <typename T> int list(T *d, size_t n) {
    r.a[0] = n;
    return result(d, n);
  }
  int pipeline(Record &b, void **ptr) {
    if (in.size() != sizeof(Pipeline) || b.bytes != sizeof(VAProcPipelineParameterBuffer))
      return bad;
    auto t = std::make_unique<Pipeline>();
    memcpy(t.get(), in.data(), sizeof(Pipeline));
    auto &v = t->v;
    if (v.num_filters || v.num_forward_references || v.num_backward_references ||
        v.num_additional_outputs || v.blend_state || v.output_hdr_metadata)
      return no;
    v.filters = nullptr;
    v.forward_references = nullptr;
    v.backward_references = nullptr;
    v.additional_outputs = nullptr;
    v.surface_region = t->hasSrc ? &t->src : nullptr;
    v.output_region = t->hasDst ? &t->dst : nullptr;
    memset(v.va_reserved, 0, sizeof v.va_reserved);
    *ptr = &v;
    b.pipeline = std::move(t);
    return 0;
  }
  int payload(Record &b, void **p) {
    if (b.type == VAProcPipelineParameterBufferType)
      return pipeline(b, p);
    if (in.size() != b.bytes || b.type == VAEncCodedBufferType)
      return bad;
    if (b.type == VAEncMiscParameterBufferType && !misc_ok(in))
      return no;
    *p = in.data();
    return 0;
  }
  int xfer(U id, bool write) {
    auto it = bufs.find(id);
    if (it == bufs.end())
      return VA_STATUS_ERROR_INVALID_BUFFER;
    Record &b = it->second;
    void *src = nullptr, *dst = nullptr;
    if (write) {
      int ec = payload(b, &src);
      if (ec)
        return ec;
    } else if (b.type != VAImageBufferType && b.type != VAEncCodedBufferType)
      return no;
    int st = vaMapBuffer(va, id, &dst);
    if (st)
      return st;
    if (!dst)
      st = VA_STATUS_ERROR_OPERATION_FAILED;
    else if (write) {
      memcpy(dst, src, b.bytes);
      b.initialized = true;
      uploaded += b.bytes;
    } else if (b.type == VAEncCodedBufferType) {
      U count = 0;
      auto s = (VACodedBufferSegment *)dst;
      for (; s; s = (VACodedBufferSegment *)s->next) {
        if (++count > 64 || s->size > maxdata - out.size() || s->size > b.bytes || s->bit_offset ||
            (!s->buf && s->size)) {
          st = bad;
          break;
        }
        r.a[0] |= s->status;
        if (s->size) {
          auto p = (Byte *)s->buf;
          out.insert(out.end(), p, p + s->size);
        }
      }
      encoded += out.size();
    } else {
      out.resize(b.bytes);
      memcpy(out.data(), dst, b.bytes);
      downloaded += b.bytes;
    }
    int e = vaUnmapBuffer(va, id);
    return st ? st : e;
  }
  int handle(Msg &q) {
    auto a = q.a;
    auto z = r.a;
    int n = 0, st = 0;
    U ids[maxlist] = {};
    auto arr = [&](U k) { return k <= maxlist && copyout(in, ids, k); };
    switch (q.op) {
    case Hello:
      z[0] = vaMaxNumProfiles(va);
      z[1] = vaMaxNumEntrypoints(va);
      z[2] = vaMaxNumConfigAttributes(va);
      z[3] = vaMaxNumImageFormats(va);
      for (int i = 0; i < 4; i++)
        if (!z[i] || z[i] > maxlist)
          return bad;
      return 0;
    case Profiles: {
      VAProfile p[maxlist] = {};
      st = vaQueryConfigProfiles(va, p, &n);
      if (st)
        return st;
      int j = 0;
      for (int i = 0; i < n; i++)
        if (profile_ok(p[i]))
          p[j++] = p[i];
      return list(p, j);
    }
    case Entries: {
      if (!profile_ok(a[0]))
        return VA_STATUS_ERROR_UNSUPPORTED_PROFILE;
      VAEntrypoint p[maxlist] = {};
      st = vaQueryConfigEntrypoints(va, VAProfile(a[0]), p, &n);
      if (st)
        return st;
      int j = 0;
      for (int i = 0; i < n; i++)
        if (entry_ok(p[i]))
          p[j++] = p[i];
      return list(p, j);
    }
    case GetAttrs:
    case NewCfg: {
      if (!profile_ok(a[0]) || !entry_ok(a[1]) || a[2] > maxlist)
        return bad;
      VAConfigAttrib c[maxlist] = {};
      if (!copyout(in, c, a[2]))
        return bad;
      if (q.op == GetAttrs) {
        st = vaGetConfigAttributes(va, VAProfile(a[0]), VAEntrypoint(a[1]), c, a[2]);
        if (st)
          return st;
        return result(c, a[2]);
      }
      return vaCreateConfig(va, VAProfile(a[0]), VAEntrypoint(a[1]), c, a[2], z);
    }
    case DelCfg:
      return vaDestroyConfig(va, a[0]);
    case CfgInfo: {
      VAProfile p;
      VAEntrypoint e;
      VAConfigAttrib c[maxlist] = {};
      st = vaQueryConfigAttributes(va, a[0], &p, &e, c, &n);
      if (st)
        return st;
      z[1] = p;
      z[2] = e;
      return list(c, n);
    }
    case SurfaceAttrs: {
      U count = maxlist;
      VASurfaceAttrib at[maxlist] = {};
      st = vaQuerySurfaceAttributes(va, a[0], at, &count);
      if (st)
        return st;
      if (count > maxlist)
        return bad;
      U j = 0;
      for (U i = 0; i < count; i++) {
        if (at[i].value.type != VAGenericValueTypeInteger)
          continue;
        if (at[i].type == VASurfaceAttribMemoryType)
          at[i].value.value.i = VA_SURFACE_ATTRIB_MEM_TYPE_VA;
        at[j++] = at[i];
      }
      return list(at, j);
    }
    case Surfaces: {
      if (!fits(a[1], a[2]) || !a[3] || a[3] > 96 || a[4] > 12)
        return bad;
      VASurfaceAttrib at[12] = {};
      if (!copyout(in, at, a[4]))
        return bad;
      for (U i = 0; i < a[4]; i++) {
        if (at[i].value.type != VAGenericValueTypeInteger)
          return no;
        if (at[i].type == VASurfaceAttribMemoryType &&
            at[i].value.value.i != VA_SURFACE_ATTRIB_MEM_TYPE_VA)
          return no;
        if (at[i].type != VASurfaceAttribPixelFormat && at[i].type != VASurfaceAttribMemoryType &&
            at[i].type != VASurfaceAttribUsageHint)
          return no;
      }
      st = vaCreateSurfaces(va, a[0], a[1], a[2], ids, a[3], at, a[4]);
      return st ? st : result(ids, a[3]);
    }
    case DelSurfaces:
      return arr(a[0]) ? vaDestroySurfaces(va, ids, a[0]) : bad;
    case Context:
      if (!arr(a[4]) || (!fits(a[1], a[2]) && (a[1] || a[2])))
        return bad;
      return vaCreateContext(va, a[0], a[1], a[2], a[3], a[4] ? ids : nullptr, a[4], z);
    case DelContext:
      return vaDestroyContext(va, a[0]);
    case Buffer: {
      U bytes = len64(uint64_t(a[2]) * a[3]);
      if (!bytes || !is_input(a[1]) || bufs.size() >= 4096 || a[3] > 8192)
        return bad;
      Record b{a[1], bytes, nullptr, !in.empty() || a[1] == VAEncCodedBufferType};
      void *ptr = nullptr;
      if (!in.empty()) {
        st = payload(b, &ptr);
        if (st)
          return st;
      }
      st = vaCreateBuffer(va, a[0], VABufferType(a[1]), a[2], a[3], ptr, z);
      if (!st)
        bufs[*z] = std::move(b);
      return st;
    }
    case DelBuffer:
      st = vaDestroyBuffer(va, a[0]);
      if (!st)
        bufs.erase(a[0]);
      return st;
    case Download:
    case Upload:
      return xfer(a[0], q.op == Upload);
    case Begin:
      return vaBeginPicture(va, a[0], a[1]);
    case Render:
      if (!arr(a[1]))
        return bad;
      for (U i = 0; i < a[1]; i++) {
        auto it = bufs.find(ids[i]);
        if (it == bufs.end() || !it->second.initialized)
          return VA_STATUS_ERROR_INVALID_BUFFER;
      }
      return vaRenderPicture(va, a[0], ids, a[1]);
    case End:
      st = vaEndPicture(va, a[0]);
      if (!st)
        decoded++;
      return st;
    case Sync:
      return vaSyncSurface(va, a[0]);
    case SyncBuf:
      return vaSyncBuffer(va, a[0], (uint64_t(a[2]) << 32) | a[1]);
    case SurfaceStatus: {
      VASurfaceStatus s;
      st = vaQuerySurfaceStatus(va, a[0], &s);
      if (!st)
        z[0] = s;
      return st;
    }
    case Formats: {
      VAImageFormat f[maxlist] = {};
      st = vaQueryImageFormats(va, f, &n);
      return st ? st : list(f, n);
    }
    case Image: {
      VAImage img{};
      VAImageFormat fmt{};
      if (!copyout(in, &fmt) || !fits(a[0], a[1]))
        return bad;
      st = vaCreateImage(va, &fmt, a[0], a[1], &img);
      if (st)
        return st;
      if (!img.data_size || img.data_size > maxdata) {
        vaDestroyImage(va, img.image_id);
        return bad;
      }
      images[img.image_id] = img;
      bufs[img.buf] = {VAImageBufferType, img.data_size, nullptr, true};
      return result(&img);
    }
    case DelImage: {
      auto it = images.find(a[0]);
      if (it == images.end())
        return bad;
      st = vaDestroyImage(va, a[0]);
      if (!st) {
        bufs.erase(it->second.buf);
        images.erase(it);
      }
      return st;
    }
    case GetImage:
      return vaGetImage(va, a[0], a[1], a[2], a[3], a[4], a[5]);
    case PutImage:
      return vaPutImage(va, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9]);
    case VideoCaps: {
      VideoCapsData d{};
      auto &v = d.caps;
      v.input_color_standards = d.in;
      v.output_color_standards = d.out;
      v.num_input_color_standards = v.num_output_color_standards = 64;
      v.input_pixel_format = d.input;
      v.output_pixel_format = d.output;
      v.num_input_pixel_formats = v.num_output_pixel_formats = 64;
      st = vaQueryVideoProcPipelineCaps(va, a[0], nullptr, 0, &v);
      if (st)
        return st;
      if (v.num_input_pixel_formats > 64 || v.num_output_pixel_formats > 64 ||
          v.num_input_color_standards > 64 || v.num_output_color_standards > 64)
        return bad;
// iHD can return pointers into its own tables. Copy before discarding addresses.
#define SAVE(field, cnt, dst)                                                                      \
  do {                                                                                             \
    if (v.cnt && !v.field)                                                                         \
      return bad;                                                                                  \
    if (v.cnt && v.field != d.dst)                                                                 \
      std::copy_n(v.field, v.cnt, d.dst);                                                          \
    v.field = nullptr;                                                                             \
  } while (false)
      SAVE(input_color_standards, num_input_color_standards, in);
      SAVE(output_color_standards, num_output_color_standards, out);
      SAVE(input_pixel_format, num_input_pixel_formats, input);
      SAVE(output_pixel_format, num_output_pixel_formats, output);
      return result(&d);
    }
    default:
      return no;
    }
  }
  void run(int fd) {
    Msg q;
    while (readmsg(fd, q, in)) {
      if (q.op == Close)
        break;
      out.clear();
      r = Msg{};
      r.op = q.op;
      r.status = handle(q);
      if (r.status && q.op != SyncBuf)
        fprintf(stderr, "VA error op=%u args=%u,%u,%u,%u rc=%d\n", q.op, q.a[0], q.a[1], q.a[2],
                q.a[3], r.status);
      if (!writemsg(fd, r, out.data(), r.status ? 0 : out.size()))
        break;
    }
    fprintf(stderr, "session pictures=%llu encoded_bytes=%llu upload=%llu download=%llu\n",
            (unsigned long long)decoded, (unsigned long long)encoded, (unsigned long long)uploaded,
            (unsigned long long)downloaded);
  }
};
static bool authorize(int fd) {
  sockaddr_vm peer{};
  socklen_t size = sizeof peer;
  if (getpeername(fd, (sockaddr *)&peer, &size) || peer.svm_family != AF_VSOCK ||
      peer.svm_cid != cid)
    return false;
  setlimit(fd, 3);
  Key ref{}, given{};
  const char *dir = getenv("CREDENTIALS_DIRECTORY");
  if (!dir || !keyfile(ref, (std::string(dir) + "/session").c_str()) ||
      !io(fd, given.data(), given.size(), false))
    return false;
  unsigned diff = 0;
  for (size_t i = 0; i < ref.size(); i++)
    diff |= (ref[i] ^ given[i]);
  return !diff;
}
int main() {
  if (getuid() == 0 || !authorize(0))
    return 0;
  prctl(PR_SET_DUMPABLE, 0);
  setlimit(0, 3600);
  int drm = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
  if (drm < 0) {
    perror("dri");
    return 1;
  }
  Session s;
  s.va = vaGetDisplayDRM(drm);
  int a, b;
  if (!s.va || vaInitialize(s.va, &a, &b))
    return 2;
  try {
    s.run(0);
  } catch (...) {
    fprintf(stderr, "session allocation or transport error\n");
  }
  vaTerminate(s.va);
  close(drm);
  return 0;
}
