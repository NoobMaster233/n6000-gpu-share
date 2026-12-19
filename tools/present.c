// A small native Direct3D 11 test. Never selects WARP or a reference device.
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#define CHECK(x)                                                                                   \
  do {                                                                                             \
    HRESULT h_ = (x);                                                                              \
    if (FAILED(h_)) {                                                                              \
      printf("VN5_FAIL line=%d hr=0x%08lx\n", __LINE__, (unsigned long)h_);                        \
      return 2;                                                                                    \
    }                                                                                              \
  } while (0)
static const char shader[] = "struct Vertex {float4 p:SV_POSITION;float3 c:COLOR;};"
                             "Vertex vs(uint i:SV_VertexID){Vertex o;"
                             "float2 p[3]={float2(-.84,-.73),float2(0,.82),float2(.84,-.73)};"
                             "float3 c[3]={float3(.1,.88,.98),float3(.38,.25,1),float3(1,.32,.20)};"
                             "o.p=float4(p[i],.15,1);o.c=c[i];return o;}"
                             "float4 ps(Vertex v):SV_TARGET{return float4(v.c,1);}";
static int examine(ID3D11DeviceContext *ctx, ID3D11Texture2D *st, ID3D11Texture2D *out, UINT w,
                   UINT h) {
  ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)st, (ID3D11Resource *)out);
  D3D11_MAPPED_SUBRESOURCE m;
  CHECK(ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)st, 0, D3D11_MAP_READ, 0, &m));
  unsigned good = 0, tested = 0, center = 0;
  for (unsigned y = 0; y < h; y += 4)
    for (unsigned x = 0; x < w; x += 4) {
      const BYTE *v = (const BYTE *)m.pData + m.RowPitch * y + 4 * x;
      if (x == w / 2 && y == h / 2)
        center = ((unsigned)v[0] << 16) | ((unsigned)v[1] << 8) | v[2];
      float a = 2 * (x + .5f) / w - 1, b = 1 - 2 * (y + .5f) / h;
      float l1 = (b + .73f) / 1.55f, l2 = (1 - l1 + a / .84f) / 2, l0 = 1 - l1 - l2;
      if (l0 > .015f && l1 > .015f && l2 > .015f) {
        int e0 = (int)(255 * (.1f * l0 + .38f * l1 + l2) + .5f);
        int e1 = (int)(255 * (.88f * l0 + .25f * l1 + .32f * l2) + .5f);
        int e2 = (int)(255 * (.98f * l0 + l1 + .2f * l2) + .5f);
        tested++;
        if (abs(v[0] - e0) <= 2 && abs(v[1] - e1) <= 2 && abs(v[2] - e2) <= 2 && v[3] == 255)
          good++;
      } else if (l0 < -.015f || l1 < -.015f || l2 < -.015f) {
        tested++;
        if (abs(v[0] - 6) <= 1 && abs(v[1] - 16) <= 1 && abs(v[2] - 33) <= 1 && v[3] == 255)
          good++;
      }
    }
  ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)st, 0);
  printf("VN5_PIXELS tested=%u matched=%u center=%06x\n", tested, good, center);
  return tested > 10000 && good == tested ? 0 : 1;
}
int main(int argc, char **argv) {
  setvbuf(stdout, NULL, _IONBF, 0);
  const UINT w = 1280, h = 720;
  const int sync = argc > 2 ? atoi(argv[2]) : 1, flip = argc > 3 ? atoi(argv[3]) : 0;
  const int loops = argc > 1 ? atoi(argv[1]) : 180;
  if (loops < 1 || loops > 2400)
    return 8;
  SetProcessDPIAware();
  HWND wnd = CreateWindowExA(WS_EX_TOPMOST, "STATIC", "N6000 D3D11 test", WS_POPUP | WS_VISIBLE, 0,
                             0, w, h, NULL, NULL, GetModuleHandleA(NULL), NULL);
  if (!wnd) {
    puts("VN5_WINDOW_ERROR");
    return 1;
  }
  SetForegroundWindow(wnd);
  ShowWindow(wnd, SW_SHOW);
  DXGI_SWAP_CHAIN_DESC sd = {0};
  sd.BufferDesc.Width = w;
  sd.BufferDesc.Height = h;
  sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  sd.SampleDesc.Count = 1;
  sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  sd.BufferCount = 2;
  sd.OutputWindow = wnd;
  sd.Windowed = TRUE;
  sd.SwapEffect = flip ? DXGI_SWAP_EFFECT_FLIP_DISCARD : DXGI_SWAP_EFFECT_DISCARD;
  printf("VN5_MODE sync=%d flip=%d\n", sync, flip);
  ID3D11Device *dev;
  ID3D11DeviceContext *ctx;
  IDXGISwapChain *swap;
  D3D_FEATURE_LEVEL feature;
  CHECK(D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0,
                                      D3D11_SDK_VERSION, &sd, &swap, &dev, &feature, &ctx));
  IDXGIDevice *dg;
  IDXGIAdapter *ad;
  DXGI_ADAPTER_DESC desc = {0};
  CHECK(ID3D11Device_QueryInterface(dev, &IID_IDXGIDevice, (void **)&dg));
  CHECK(IDXGIDevice_GetAdapter(dg, &ad));
  CHECK(IDXGIAdapter_GetDesc(ad, &desc));
  char name[540] = {0};
  WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name) - 1, 0, 0);
  printf("VN5_DXGI %04x:%04x FL=%04x %s\n", desc.VendorId, desc.DeviceId, feature, name);
  if (desc.VendorId == 0x1414 || desc.VendorId == 0 || strstr(name, "WARP") ||
      strstr(name, "Basic Render"))
    return 4;
  ID3D11Texture2D *rt, *st;
  ID3D11RenderTargetView *rtv;
  D3D11_TEXTURE2D_DESC td;
  CHECK(IDXGISwapChain_GetBuffer(swap, 0, &IID_ID3D11Texture2D, (void **)&rt));
  CHECK(ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)rt, NULL, &rtv));
  ID3D11Texture2D_GetDesc(rt, &td);
  td.Usage = D3D11_USAGE_STAGING;
  td.BindFlags = td.MiscFlags = 0;
  td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  CHECK(ID3D11Device_CreateTexture2D(dev, &td, NULL, &st));
  ID3DBlob *vs, *ps;
  ID3D11VertexShader *vsh;
  ID3D11PixelShader *psh;
  CHECK(D3DCompile(shader, strlen(shader), NULL, NULL, NULL, "vs", "vs_4_0", 0, 0, &vs, NULL));
  CHECK(D3DCompile(shader, strlen(shader), NULL, NULL, NULL, "ps", "ps_4_0", 0, 0, &ps, NULL));
  CHECK(ID3D11Device_CreateVertexShader(dev, ID3D10Blob_GetBufferPointer(vs),
                                        ID3D10Blob_GetBufferSize(vs), NULL, &vsh));
  CHECK(ID3D11Device_CreatePixelShader(dev, ID3D10Blob_GetBufferPointer(ps),
                                       ID3D10Blob_GetBufferSize(ps), NULL, &psh));
  ID3D11DeviceContext_VSSetShader(ctx, vsh, NULL, 0);
  ID3D11DeviceContext_PSSetShader(ctx, psh, NULL, 0);
  ID3D11DeviceContext_IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  D3D11_VIEWPORT vp = {0, 0, (float)w, (float)h, 0, 1};
  ID3D11DeviceContext_RSSetViewports(ctx, 1, &vp);
  float bg[] = {6 / 255.f, 16 / 255.f, 33 / 255.f, 1};
  ULONGLONG start = GetTickCount64();
  for (int i = 0; i < loops; i++) {
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
      TranslateMessage(&msg);
      DispatchMessage(&msg);
    }
    ID3D11DeviceContext_OMSetRenderTargets(ctx, 1, &rtv, NULL);
    bg[0] = (i == 0 || i == loops - 1 || i == loops / 2) ? 6 / 255.f : (6 + (i % 44)) / 255.f;
    ID3D11DeviceContext_ClearRenderTargetView(ctx, rtv, bg);
    ID3D11DeviceContext_Draw(ctx, 3, 0);
    if ((i == 0 || i == loops - 1 || i == loops / 2) && examine(ctx, st, rt, w, h))
      return 5;
    CHECK(IDXGISwapChain_Present(swap, sync, 0));
  }
  CHECK(ID3D11Device_GetDeviceRemovedReason(dev));
  printf("VN5_D3D_OK frames=%d elapsed_ms=%llu 1280x720\n", loops, GetTickCount64() - start);
  Sleep(600);
  DestroyWindow(wnd);
  return 0;
}
