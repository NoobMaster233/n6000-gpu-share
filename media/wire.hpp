// x86-64 only. Local VSOCK for a single trusted VM. No TCP listeners.
#pragma once
#include <va/va.h>
#include <va/va_vpp.h>
#include <sys/socket.h>
#include <linux/vm_sockets.h>
#include <unistd.h>
#include <fcntl.h>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <vector>
#include <array>
#include <map>
#include <memory>
#include <mutex>
#include <limits>
#include <type_traits>
#include <cerrno>
using U = uint32_t;
using Byte = unsigned char;
using Data = std::vector<Byte>;
using Key = std::array<Byte, 32>;
constexpr U cid = 4242, port = 47001, magic = 0x4a534c06, maxdata = 64u << 20, maxlist = 256;
constexpr int bad = VA_STATUS_ERROR_INVALID_PARAMETER, no = VA_STATUS_ERROR_UNIMPLEMENTED;
enum Op : U {
  Hello,
  Profiles,
  Entries,
  GetAttrs,
  NewCfg,
  DelCfg,
  CfgInfo,
  SurfaceAttrs,
  Surfaces,
  DelSurfaces,
  Context,
  DelContext,
  Buffer,
  DelBuffer,
  Download,
  Upload,
  Begin,
  Render,
  End,
  Sync,
  SyncBuf,
  SurfaceStatus,
  Formats,
  Image,
  DelImage,
  GetImage,
  PutImage,
  VideoCaps,
  Close
};
struct Msg {
  U tag = magic, op = 0, n = 0;
  int status = 0;
  U a[12] = {};
};
struct Pipeline {
  VAProcPipelineParameterBuffer v;
  VARectangle src, dst;
  U hasSrc, hasDst;
};
struct VideoCapsData {
  VAProcPipelineCaps caps;
  VAProcColorStandardType in[64], out[64];
  U input[64], output[64];
};
static_assert(sizeof(Msg) == 64 && sizeof(void *) == 8);
inline bool keyfile(Key &buf, const char *path) {
  int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0)
    return false;
  Byte extra;
  bool ok = read(fd, buf.data(), buf.size()) == ssize_t(buf.size()) && read(fd, &extra, 1) == 0;
  close(fd);
  return ok;
}
inline bool io(int fd, void *ptr, size_t length, bool write) {
  auto *p = (Byte *)ptr;
  while (length) {
    ssize_t n = write ? send(fd, p, length, MSG_NOSIGNAL) : recv(fd, p, length, 0);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      return false;
    p += n;
    length -= n;
  }
  return true;
}
inline void setlimit(int fd, int timeout) {
  unsigned long budget = 4 * 1024 * 1024;
  setsockopt(fd, AF_VSOCK, SO_VM_SOCKETS_BUFFER_SIZE, &budget, sizeof budget);
  timeval t{timeout, 0};
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof t);
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof t);
}
#include <nmmintrin.h>
__attribute__((target("sse4.2"))) inline U crc(const void *p, size_t len) {
  auto *s = (const Byte *)p;
  uint64_t sum = 0;
  while (len >= 8) {
    uint64_t v;
    memcpy(&v, s, 8);
    sum = _mm_crc32_u64(sum, v);
    s += 8;
    len -= 8;
  }
  while (len--)
    sum = _mm_crc32_u8(sum, *s++);
  return U(sum);
}
// Old 6.18 guest on 7.0 host: bound the number of bytes in flight.
inline bool body(int fd, void *ptr, size_t n, bool write) {
  auto p = (Byte *)ptr;
  constexpr size_t window = 112 * 1024;
  while (n) {
    size_t size = std::min(n, window);
    if (!io(fd, p, size, write))
      return false;
    n -= size;
    p += size;
    if (n) {
      Byte ack = write ? 0 : 0x5a;
      if (!io(fd, &ack, 1, !write) || ack != 0x5a)
        return false;
    }
  }
  return true;
}
inline bool readmsg(int fd, Msg &m, Data &buf) {
  if (!io(fd, &m, sizeof m, false) || m.tag != magic || m.n > maxdata)
    return false;
  buf.resize(m.n);
  return body(fd, buf.data(), m.n, false) && crc(buf.data(), m.n) == m.a[11];
}
inline bool writemsg(int fd, Msg &m, const void *data, size_t n) {
  if (n > maxdata || (!data && n))
    return false;
  m.n = n;
  m.a[11] = crc(data, n);
  return io(fd, &m, sizeof m, true) && body(fd, const_cast<void *>(data), n, true);
}
template <typename T> bool copyout(const Data &d, T *p, size_t n = 1) {
  if (n > maxdata / sizeof(T) || n * sizeof(T) != d.size() || (!p && n))
    return false;
  if (n)
    memcpy(p, d.data(), d.size());
  return true;
}
inline U len64(uint64_t n) { return n <= maxdata ? U(n) : 0; }
inline bool profile_ok(int p) {
  return p == VAProfileH264Main || p == VAProfileH264High ||
         p == VAProfileH264ConstrainedBaseline || p == VAProfileHEVCMain ||
         p == VAProfileHEVCMain10 || p == VAProfileNone;
}
inline bool entry_ok(int e) {
  return e == VAEntrypointVLD || e == VAEntrypointEncSliceLP || e == VAEntrypointEncSlice ||
         e == VAEntrypointVideoProc;
}
