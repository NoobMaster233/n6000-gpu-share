# N6000 核显共享 · PVE

让一台 N6000 小主机同时跑两台虚拟机。Windows 用核显渲染游戏，飞牛 OS 用同一颗核显做 HEVC 转码。PVE 保留 i915 和 HDMI 的控制权，两台虚拟机按需共享算力，执行单元没有固定分区。

[看 B 站实录](https://www.bilibili.com/video/BV1KgUVz9EUi/) · [04:46 同跑测试](https://www.bilibili.com/video/BV1KgUVz9EUi/?t=286) · [搭建与验证](docs/lab.md) · [使用边界](SECURITY.md)

| 路径 | 实现 |
| --- | --- |
| Windows 图形 | Yttrium → VirtIO GPU / Venus → 宿主 Mesa 和 Intel 核显 |
| 飞牛转码 | [VA-API 来宾驱动](media/driver.cpp) → VSOCK → [宿主进程](media/host.cpp) → Intel iHD |
| 本地显示 | QEMU D-Bus → [DMA-BUF 查看器](display/viewer.c) → Wayland → HDMI |

Windows 用上游驱动。仓库提供视频桥、显示查看器、检测工具和实测数据。适合有独立管理通道的可信实验环境，需自行适配 QEMU 参数和系统服务。

## 先看结果

同一个游戏存档，重放同一组操作，每轮取 9 秒。下表统计 HDMI 输出相邻两次扫描之间的画面变化，包含特效和界面刷新。

| 场景 | 三轮画面变化次数 | 平均每秒 |
| --- | --- | ---: |
| Windows 单独运行 | 438、412、417 | 46.93 |
| 同时运行飞牛转码 | 384、313、394 | 40.41 |

开启转码后，画面更新频率平均下降 **13.89%**。[复算数据](results/trials.csv) 只需 Python 3.9+ 标准库。

```sh
python3 tools/verify.py
```

## 构建

在 Debian 12 x86-64 上安装 `build-essential pkg-config libva-dev libsdl2-dev libglib2.0-dev libegl-dev libgles-dev python3`。视频桥两端及其传输测试需要 SSE4.2。

```sh
make -j2
make test
```

默认只编译到 `build/`。离线测试覆盖 D-Bus 扫描参数解析、分块传输和实测数据。上机前请阅读[搭建与验证](docs/lab.md)，先分别跑通视频和图形，再测试并发。

[MIT](LICENSE) · 上游组件按各自许可分发。
