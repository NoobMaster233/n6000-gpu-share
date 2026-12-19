# 搭建与验证

在可回退的实验虚拟机中操作。[先确认信任范围和备份](../SECURITY.md)。宿主机由 i915 控制核显，先确认 `/dev/dri/renderD128` 指向 Intel GPU。如果设备号不同，同步调整宿主程序、服务设备白名单和显示参数。保留独立的 SSH 或串口控制台。

实测组合为 N6000、PVE 内核 7.0、pve-qemu-kvm 11.1.3-4、Mesa 25.0.7、iHD 25.2.3、Windows 10 LTSC 2021 与飞牛 OS。下文的 CID、路径和账户均为示例。公开版在独立目录编译和离线验证，实机数字来自原部署。

## 飞牛端视频

两端使用相同版本的 [wire.hpp](../media/wire.hpp)，要求 x86-64、SSE4.2 和兼容的 libva 结构体布局。开发环境为 libva-dev 2.17，驱动入口为 `__vaDriverInit_1_17`。

1. 在 PVE 上确认 iHD 可用，低功耗编码需核对 [HuC 状态](https://github.com/intel/media-driver#known-issues-and-limitations)。加载 `vhost_vsock`。给测试来宾配置一个独占的 `-device vhost-vsock-pci,guest-cid=4242`。来宾保留 VirtIO GPU 和可访问的 DRM 渲染节点。视频数据单独经 VSOCK 发送到宿主 CID 2、端口 47001。
2. 生成一份独立的 32 字节随机二进制凭据，经可信通道将同一份文件分别放到两端的 `/etc/n6000-share/session`。宿主由 root 持有、权限 0600。来宾只向运行测试的账户开放读取。服务通过 systemd 的 `LoadCredential` 加载凭据。
3. 把 `build/worker` 安装到宿主的 `/opt/n6000-share/bin/worker`。将 [两个服务样例](../media/examples) 去掉末尾的 `.example` 后放入 `/etc/systemd/system/`。检查本机路径及设备权限，执行 `systemctl daemon-reload` 和 `systemctl start n6000-va.socket`。每条连接启动一个非特权进程。
4. 将 `build/n6000_drv_video.so`、`build/check-va` 和 `media/synthetic.sh` 按原目录结构复制到来宾。用有渲染权限的普通账户执行以下命令。环境变量只在子 shell 中有效。

```sh
(
  set -e
  export LIBVA_DRIVERS_PATH="$PWD/build" LIBVA_DRIVER_NAME=n6000
  ./build/check-va
  bash media/synthetic.sh
)
```

检查输出中的 `via N6000 VSOCK VA-API`。第一项从上传、缩放到回读逐像素检查 12 帧，最大允许误差为 1。第二项需要启用 VA-API 的 FFmpeg，合成 144 帧 HEVC，解码、缩放并编码为 H.264，最后软件解码回读应得到 `49766400` 字节。用宿主上的 `intel_gpu_top` 核对 Video 引擎活动。

本桥实现 H.264、HEVC 和基础缩放所需的部分调用。通过单进程测试后，再按需给应用单独配置驱动。飞牛影视部分版本还会按 PCI 设备筛选显卡，原机为对应服务另做了设备识别适配。系统级替换、相册模型和特定应用适配不在本仓库中。

## Windows 图形与 HDMI

确认宿主的 Vulkan、virglrenderer 和 virgl-server 支持 [Venus](https://docs.mesa3d.org/drivers/venus.html)。以下为 Windows 测试机的 QEMU 选项组合。用 `qm showcmd` 对照当前配置，合并重复的显示、内存和机器参数。共享内存大小须与来宾内存一致。D-Bus GL 取代常规 VNC 显示后，原 noVNC 控制台可能无法使用。

```text
-device virtio-vga-gl,xres=1280,yres=720,hostmem=1024M,blob=on,venus=on
-display dbus,gl=on,p2p=on,rendernode=/dev/dri/renderD128
-object memory-backend-memfd,id=sharedram,size=2048M,share=on
-machine memory-backend=sharedram
-accel kvm,honor-guest-pat=on
```

- Windows 使用 [Yttrium](https://github.com/arehnman/yttrium-virtio-gpu) 实验驱动，实测版本 100.2026.11.1。先确认 Vulkan 设备显示 Virtio-GPU Venus 和 Intel UHD，再检查宿主上的 Render 引擎活动。需要 OpenGL 的程序可用 Mesa Zink。
- 在宿主建立非特权账户 `n6000-display`，为其准备独占、起初为空的 `/run/n6000-display` 目录，权限 0700。管理员将 `build/viewer` 安装到 `/opt/n6000-share/bin/viewer`。用该账户在已连接 HDMI 的本地 Wayland 会话中运行 `SDL_VIDEODRIVER=wayland /opt/n6000-share/bin/viewer`。
- 在 22 秒内，由有 QMP 权限的宿主管理端运行 `python3 display/attach.py VMID VM_NAME`，参数换为实际编号和完整名称。它将一个本地显示连接交给选定的虚拟机。关闭查看器后，虚拟机继续运行。手柄和声音由独立 USB 设备提供。
- 查看器为 [QEMU D-Bus](https://www.qemu.org/docs/master/interop/dbus-display.html) 同时注册旧接口和 `ScanoutDMABUF2`。实测使用从原点开始的单平面 RGB，日志应出现 `DMA-BUF v2`。固定场景约 20 秒内，切换接口前后 HDMI 画面分别变化了 575 和 1,032 次。

可选的 [Direct3D 11 探针](../tools/present.c) 在 Linux 上用 MinGW-w64 构建。在 Windows 中运行 `present.exe 480 1 1`，依次选择帧数、同步间隔和翻转呈现。查看三次像素回读的 `tested` 与 `matched` 是否相等。

```sh
mkdir -p build
x86_64-w64-mingw32-gcc -O2 tools/present.c -o build/present.exe -ld3d11 -ldxgi -ld3dcompiler -ldxguid -luuid
```

## 同跑数据

[六轮记录](../results/trials.csv) 来自 PPSSPP 1.15.4、Vulkan、2 倍渲染、关闭跳帧和垂直同步，输出为 720p 60 Hz。关闭录屏，每轮从按键回放开始后 1.75 秒起取 540 个连续刷新间隔。第 3 组有后台语音合成，整组剔除并用第 4 组补测。并发窗口都在转码运行期间。

- `changes` 逐位记录相邻 HDMI 扫描 CRC 是否变化。每组 541 次扫描得到 540 位，每轮变化次数除以 9 秒。这个值包含界面和特效，与模拟器提交帧率分开统计。
- `render_us` 和 `video_us` 为窗口内按 i915 客户端分别取首末差值后求和的引擎时间，单位为微秒。
- `first_frame` 和 `last_frame` 为窗口内首末两次 FFmpeg 进度，`final_frame` 为整次作业输出。每轮转码使用 696 帧的 720p HEVC 录像，输出 360p H.264。上面的 144 帧合成测试仅用于检查链路。

## 停用

先退出测试应用和查看器，停止 `n6000-va.socket` 并确认关联实例已退出。移走本次安装的服务单元后执行 `systemctl daemon-reload`。关机后恢复已保存的显示、内存、VSOCK 和来宾驱动设置，按原状态恢复启动策略。
