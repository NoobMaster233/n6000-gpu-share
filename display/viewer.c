/* Local HDMI sink for QEMU's peer-to-peer D-Bus display, no network or input.
 * SDL on Wayland with GLES2. Guest scanout is imported directly from DMA-BUF.
 * The firmware's CPU surfaces are handled separately. */
#define _GNU_SOURCE
#include "scanout.h"
#include <SDL2/SDL.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define BUS "org.qemu.Display1."
#define DMABUF2 BUS "Listener.Unix.ScanoutDMABUF2"
#define CO "/org/qemu/Display1/Console_0"
#define LI "/org/qemu/Display1/Listener"
#define REQUIRE(x)                                                                                 \
  do {                                                                                             \
    if (!(x)) {                                                                                    \
      g_printerr("viewer: %s at %d, %s\n", #x, __LINE__, err ? err->message : SDL_GetError());     \
      exit(1);                                                                                     \
    }                                                                                              \
  } while (0)
static GError *err;
static SDL_Window *window;
static GMainLoop *loop;
static EGLDisplay display;
static PFNEGLCREATEIMAGEKHRPROC make_image;
static PFNEGLDESTROYIMAGEKHRPROC drop_image;
static PFNGLEGLIMAGETARGETTEXTURE2DOESPROC use_image;
static GLuint prog, tex, cur;
static int cur_w, cur_h, hot_x, hot_y, px, py, has_cursor, mouse_dirty;
static int width, height, flip, raw, updates;
static gint64 last, shown;
static const float quad[] = {-1, -1, 1, -1, -1, 1, 1, 1};
static GLuint shader(GLenum kind, const char *src) {
  GLint ok;
  GLuint id = glCreateShader(kind);
  glShaderSource(id, 1, &src, NULL);
  glCompileShader(id);
  glGetShaderiv(id, GL_COMPILE_STATUS, &ok);
  REQUIRE(ok);
  return id;
}
static void init_video(void) {
  REQUIRE(!SDL_Init(SDL_INIT_VIDEO));
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
  window = SDL_CreateWindow("N6000 display", 0, 0, 1280, 720,
                            SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_OPENGL);
  REQUIRE(window && SDL_GL_CreateContext(window));
  SDL_ShowCursor(SDL_DISABLE);
  SDL_GL_SetSwapInterval(0);
  display = eglGetCurrentDisplay();
  REQUIRE(display != EGL_NO_DISPLAY);
  make_image = (void *)eglGetProcAddress("eglCreateImageKHR");
  drop_image = (void *)eglGetProcAddress("eglDestroyImageKHR");
  use_image = (void *)eglGetProcAddress("glEGLImageTargetTexture2DOES");
  REQUIRE(make_image && drop_image && use_image);
  prog = glCreateProgram();
  glAttachShader(prog, shader(GL_VERTEX_SHADER,
                              "attribute vec2 p; varying vec2 uv;uniform float f;"
                              "void main(){gl_Position=vec4(p,0.,1.);uv=vec2(p.x,p.y*f)*.5+.5;}"));
  glAttachShader(prog,
                 shader(GL_FRAGMENT_SHADER,
                        "precision mediump float;varying vec2 uv;uniform sampler2D s;uniform bool "
                        "swaprb;uniform bool cursor;"
                        "void main(){vec4 "
                        "v=texture2D(s,uv);gl_FragColor=vec4(swaprb?v.bgr:v.rgb,cursor?v.a:1.);}"));
  glBindAttribLocation(prog, 0, "p");
  glLinkProgram(prog);
  GLint ok;
  glGetProgramiv(prog, GL_LINK_STATUS, &ok);
  REQUIRE(ok);
  glUseProgram(prog);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, quad);
  glEnableVertexAttribArray(0);
  glClearColor(0, 0, 0, 1);
  glGenTextures(1, &cur);
  glBindTexture(GL_TEXTURE_2D, cur);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glClear(GL_COLOR_BUFFER_BIT);
  SDL_GL_SwapWindow(window);
  g_print("HDMI renderer %s\n", glGetString(GL_RENDERER));
}
static void paint(void) {
  if (width <= 0 || height <= 0)
    return;
  int w, h;
  SDL_GL_GetDrawableSize(window, &w, &h);
  int vw = MIN(w, h * width / height), vh = MIN(h, w * height / width);
  glViewport((w - vw) / 2, (h - vh) / 2, vw, vh);
  glClear(GL_COLOR_BUFFER_BIT);
  glUniform1f(glGetUniformLocation(prog, "f"), flip ? -1.f : 1.f);
  glUniform1i(glGetUniformLocation(prog, "swaprb"), raw);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  REQUIRE(!glGetError());
  if (cur_w && has_cursor && px >= 0 && py >= 0 && px < width && py < height) {
    glEnable(GL_SCISSOR_TEST);
    glScissor((w - vw) / 2, (h - vh) / 2, vw, vh);
    glViewport((w - vw) / 2 + (px - hot_x) * vw / width,
               (h - vh) / 2 + (height - py + hot_y - cur_h) * vh / height,
               MAX(cur_w * vw / width, 1), MAX(cur_h * vh / height, 1));
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUniform1f(glGetUniformLocation(prog, "f"), -1.f);
    glUniform1i(glGetUniformLocation(prog, "swaprb"), 1);
    glUniform1i(glGetUniformLocation(prog, "cursor"), 1);
    glBindTexture(GL_TEXTURE_2D, cur);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindTexture(GL_TEXTURE_2D, tex);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glUniform1i(glGetUniformLocation(prog, "cursor"), 0);
  }
  mouse_dirty = 0;
  glFinish();
  SDL_GL_SwapWindow(window);
  shown = g_get_monotonic_time();
  updates++;
  gint64 now = g_get_monotonic_time();
  if (now - last > 10000000) {
    if (last)
      g_print("HDMI %dx%d -> %dx%d %s %.1f updates/s\n", width, height, w, h,
              raw ? "cpu" : "dmabuf", updates * 1000000. / (now - last));
    last = now;
    updates = 0;
  }
}
static void scanout(GVariant *p, GDBusMethodInvocation *inv, gboolean v2) {
  Scanout frame;
  REQUIRE(parse_scanout(p, v2, &frame));
  const guint w = frame.width, h = frame.height, pitch = frame.pitch, fmt = frame.format;
  const guint64 mod = frame.modifier;
  const gint idx = frame.handle;
  const gboolean top = frame.top;
  GUnixFDList *fds = g_dbus_message_get_unix_fd_list(g_dbus_method_invocation_get_message(inv));
  REQUIRE(fds);
  int fd = g_unix_fd_list_get(fds, idx, &err);
  REQUIRE(fd >= 0);
  EGLint attrs[] = {EGL_WIDTH,
                    w,
                    EGL_HEIGHT,
                    h,
                    EGL_LINUX_DRM_FOURCC_EXT,
                    fmt,
                    EGL_DMA_BUF_PLANE0_FD_EXT,
                    fd,
                    EGL_DMA_BUF_PLANE0_OFFSET_EXT,
                    frame.offset,
                    EGL_DMA_BUF_PLANE0_PITCH_EXT,
                    pitch,
                    EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT,
                    (EGLint)mod,
                    EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT,
                    (EGLint)(mod >> 32),
                    EGL_NONE};
  if (!mod || mod == 0x00ffffffffffffffULL)
    attrs[12] = EGL_NONE;
  EGLImageKHR img = make_image(display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, attrs);
  close(fd);
  if (!img)
    g_printerr("import %ux%u/%u fmt=%x mod=%lx egl=%x\n", w, h, pitch, fmt, (unsigned long)mod,
               eglGetError());
  REQUIRE(img);
  use_image(GL_TEXTURE_2D, img);
  drop_image(display, img);
  REQUIRE(!glGetError());
  if (raw || width != (int)w || height != (int)h)
    g_print("DMA-BUF v%d %ux%u %.4s mod=%lx top=%d\n", v2 ? 2 : 1, w, h, (char *)&fmt,
            (unsigned long)mod, top);
  width = w;
  height = h;
  raw = 0;
  flip = !top;
}
static void cpu_surface(GVariant *p, int full) {
  guint s, fmt;
  gint x = 0, y = 0, w, h;
  GVariant *bytes;
  if (full)
    g_variant_get(p, "(uuuu@ay)", &w, &h, &s, &fmt, &bytes);
  else
    g_variant_get(p, "(iiiiuu@ay)", &x, &y, &w, &h, &s, &fmt, &bytes);
  gsize len = 0;
  const guint8 *buf = g_variant_get_fixed_array(bytes, &len, 1);
  if (w > 0 && w <= 8192 && h > 0 && h <= 8192 && x >= 0 && y >= 0 && s >= 4U * w && s <= 65536 &&
      len >= (h - 1) * s + 4U * w) {
    if (full) {
      flip = raw = 1;
      width = w;
      height = h;
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
      g_print("CPU %dx%d %08x\n", w, h, fmt);
    }
    if (raw && x <= width - w && y <= height - h) {
      if (s == 4U * w)
        glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE, buf);
      else
        for (int i = 0; i < h; i++)
          glTexSubImage2D(GL_TEXTURE_2D, 0, x, y + i, w, 1, GL_RGBA, GL_UNSIGNED_BYTE, buf + i * s);
      paint();
    }
  }
  g_variant_unref(bytes);
}
static void method(GDBusConnection *c, const char *s, const char *o, const char *i, const char *m,
                   GVariant *p, GDBusMethodInvocation *inv, gpointer data) {
  if (!strcmp(m, "ScanoutDMABUF") || !strcmp(m, "ScanoutDMABUF2")) {
    scanout(p, inv, !strcmp(i, DMABUF2));
    paint();
  } else if (!strcmp(m, "UpdateDMABUF")) {
    if (g_get_monotonic_time() - shown > 6500)
      paint();
  } else if (!strcmp(m, "Scanout"))
    cpu_surface(p, 1);
  else if (!strcmp(m, "Update"))
    cpu_surface(p, 0);
  else if (!strcmp(m, "MouseSet")) {
    g_variant_get(p, "(iii)", &px, &py, &has_cursor);
    mouse_dirty = 1;
  } else if (!strcmp(m, "CursorDefine")) {
    GVariant *bytes;
    gsize n;
    g_variant_get(p, "(iiii@ay)", &cur_w, &cur_h, &hot_x, &hot_y, &bytes);
    const guint8 *buf = g_variant_get_fixed_array(bytes, &n, 1);
    if (cur_w > 0 && cur_w <= 512 && cur_h > 0 && cur_h <= 512 && hot_x >= 0 && hot_x < cur_w &&
        hot_y >= 0 && hot_y < cur_h && n == 4U * cur_w * cur_h) {
      glBindTexture(GL_TEXTURE_2D, cur);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, cur_w, cur_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, buf);
      glBindTexture(GL_TEXTURE_2D, tex);
    } else
      cur_w = 0;
    mouse_dirty = 1;
    g_variant_unref(bytes);
  } else if (!strcmp(m, "Disable")) {
    /* Yttrium releases each DMA-BUF immediately after presenting it.
     * Keep the front buffer until a replacement or disconnection. */
  }
  g_dbus_method_invocation_return_value(inv, NULL);
}
static GVariant *prop(GDBusConnection *c, const char *s, const char *o, const char *i,
                      const char *p, GError **e, gpointer data) {
  const gchar *features[] = {DMABUF2, NULL};
  return g_variant_new_strv(features, -1);
}
static const GDBusInterfaceVTable handlers = {.method_call = method, .get_property = prop};
#define A(x) "<arg type='" #x "' direction='in'/>"
#define M(m, args) "<method name='" #m "'>" args "</method>"
#define RECT A(i) A(i) A(i) A(i)
static const char *xml =
    "<node><interface name='" BUS "Listener'>"
    M(Scanout, A(u) A(u) A(u) A(u) A(ay))
    M(Update, RECT A(u) A(u) A(ay))
    M(ScanoutDMABUF, A(h) A(u) A(u) A(u) A(u) A(t) A(b))
    M(UpdateDMABUF, RECT) M(Disable, "") M(MouseSet, A(i) A(i) A(i))
    M(CursorDefine, RECT A(ay))
    "<property name='Interfaces' type='as' access='read'/></interface>"
    "<interface name='" DMABUF2 "'>"
    M(ScanoutDMABUF2, A(ah) A(u) A(u) A(u) A(u) A(au) A(au) A(u) A(u) A(u) A(u) A(t) A(b))
    "</interface></node>";
static void closed(GDBusConnection *c, gboolean remote, GError *e, gpointer data) {
  g_main_loop_quit(loop);
}
static GDBusConnection *peer(int fd) {
  GSocket *sock = g_socket_new_from_fd(fd, &err);
  REQUIRE(sock);
  GSocketConnection *conn = g_socket_connection_factory_create_connection(sock);
  GDBusConnection *db =
      g_dbus_connection_new_sync(G_IO_STREAM(conn), NULL,
                                 G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                                     G_DBUS_CONNECTION_FLAGS_DELAY_MESSAGE_PROCESSING,
                                 NULL, NULL, &err);
  REQUIRE(db);
  g_object_unref(conn);
  g_object_unref(sock);
  g_signal_connect(db, "closed", G_CALLBACK(closed), NULL);
  return db;
}
static gboolean pump(gpointer data) {
  if (mouse_dirty && g_get_monotonic_time() - shown > 8000)
    paint();
  SDL_Event e;
  while (SDL_PollEvent(&e))
    if (e.type == SDL_QUIT)
      g_main_loop_quit(loop);
  return G_SOURCE_CONTINUE;
}
int main(void) {
  if (geteuid() == 0) {
    fputs("Use a dedicated unprivileged account.\n", stderr);
    return 2;
  }
  alarm(22);
  init_video();
  loop = g_main_loop_new(NULL, FALSE);
  struct sockaddr_un addr = {.sun_family = AF_UNIX, .sun_path = "/run/n6000-display/display"};
  int server = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  REQUIRE(server >= 0);
  REQUIRE(!bind(server, (void *)&addr, sizeof(addr)) && !listen(server, 1));
  int fd = accept4(server, NULL, NULL, SOCK_CLOEXEC);
  REQUIRE(fd >= 0);
  close(server);
  unlink(addr.sun_path);
  GDBusConnection *db = peer(fd);
  g_dbus_connection_start_message_processing(db);
  int pair[2];
  REQUIRE(!socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair));
  GUnixFDList *list = g_unix_fd_list_new_from_array(pair, 1);
  GVariant *r = g_dbus_connection_call_with_unix_fd_list_sync(
      db, NULL, CO, BUS "Console", "RegisterListener", g_variant_new("(h)", 0), NULL, 0, 5000, list,
      NULL, NULL, &err);
  REQUIRE(r);
  g_variant_unref(r);
  g_object_unref(list);
  GDBusConnection *l = peer(pair[1]);
  GDBusNodeInfo *node = g_dbus_node_info_new_for_xml(xml, &err);
  REQUIRE(node);
  for (guint j = 0; node->interfaces[j]; j++)
    REQUIRE(g_dbus_connection_register_object(l, LI, node->interfaces[j], &handlers, NULL, NULL, &err));
  g_dbus_connection_start_message_processing(l);
  g_timeout_add(12, pump, NULL);
  alarm(0);
  g_print("HDMI linked\n");
  g_main_loop_run(loop);
  SDL_Quit();
  return 0;
}
