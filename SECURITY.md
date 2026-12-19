# 适用环境

仅在可恢复、由自己管理的可信虚拟机上使用。来宾提交的图形和视频数据会进入宿主驱动。请先阅读 [QEMU 对 3D 加速的信任要求](https://www.qemu.org/docs/master/system/devices/virtio/virtio-gpu.html)。

- 视频桥限单个来宾 CID。VSOCK 上传输的凭据与视频数据均为明文，CRC 用于检查传输错误。为每套环境单独生成 32 字节随机凭据，仅授权宿主服务和指定来宾进程读取。不要转发到网络。
- 查看器和转码进程使用独立非特权身份。QMP 仅供宿主管理端调用。程序文件及父目录限管理员写入。查看器套接字使用私有目录，权限 0700。
- 本次 Windows 测试使用实验驱动，关闭了该来宾的 Secure Boot 并启用[测试签名](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/the-testsigning-boot-configuration-option)。保留系统盘、EFI、虚拟机配置备份和独立管理通道。
- 提交问题时请删去凭据、真实机器标识、私人媒体、账户资料和完整虚拟机配置。
