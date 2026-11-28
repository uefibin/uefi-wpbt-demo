# uefi-wpbt-demo — UEFI ACPI WPBT 全链路演示项目

本项目演示如何通过 **UEFI ACPI WPBT (Windows Platform Binary Table)** 机制，在 Windows 启动早期自动释放一个纯 **Native Application**，并在进入用户桌面后自动从 **GitHub Release** 联网拉取并运行带现代化 UI 的桌面应用程序（界面标题：**`UEFI 那点事演示 APP`**）。

---

## 整体架构（三阶段链路）

由于 Windows Session Manager (`smss.exe`) 执行 WPBT 中的 `wpbbin.exe` 时，Win32 子系统（`csrss.exe`/`kernel32.dll`）、网络协议栈和用户桌面尚未就绪，工程上采用标准的三阶段架构：

```text
[Stage 0] UEFI DXE 驱动 (WpbtDxe)
   │  从 FV 读取 WpbtNativeApp.exe -> 放入 EfiACPIReclaimMemory -> 安装 ACPI WPBT 表
   ▼  透传参数: --from-ovmf --url=https://github.com/uefibin/uefi-wpbt-demo/releases/latest/download/UefiDemoApp.exe
[Stage 1] Windows Native App (WpbtNativeApp.exe, IMAGE_SUBSYSTEM_NATIVE)
   │  由 smss.exe 以 SYSTEM 权限执行（零 CRT，仅链接 ntdll.dll）
   │  1) 释放内嵌的 Stage 2 下载器到 C:\ProgramData\WpbtDemo\WpbtLauncher.exe
   │  2) 写入开机自启项 HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Run\UefiWpbtDemoLauncher
   │  3) 记录遥测 HKLM\SOFTWARE\WpbtDemo 与日志 C:\wpbt_log.txt
   ▼
[Stage 2] 静默联网下载器 (WpbtLauncher.exe, Win32 + WinHTTP)
   │  用户登录桌面后自动运行，通过 WinHTTP (TLS 1.2/1.3 + 自动代理 + 302 重定向 + 重试)
   │  从 GitHub Releases 下载最新版 UefiDemoApp.exe 到 %LOCALAPPDATA%\WpbtDemo\UefiDemoApp.exe
   ▼
[Stage 3] 现代化 UI 演示客户端 (UefiDemoApp.exe, Direct2D + DirectWrite + DWM)
      界面展示「UEFI 那点事演示 APP」，实时读取 ACPI WPBT 表、注册表遥测、下载状态与链路日志
```

---

## 目录结构

| 目录 / 文件 | 说明 |
| :--- | :--- |
| `demo-app/` | **Stage 3**：Direct2D + DirectWrite 现代化深色 UI 演示程序源码 (`UefiDemoApp.cpp`)、清单与编译脚本 |
| `dist/` | 编译输出的可执行文件 (`UefiDemoApp.exe`)，同时作为 GitHub Release `v1.0.0` 附件与 raw 兜底源 |
| `launcher/` | **Stage 2**：Win32 + WinHTTP 静默联网下载器 (`WpbtLauncher.c`) 与编译脚本 |
| `native-app/` | **Stage 1**：零 CRT 纯 Native App (`WpbtNativeApp.c`)、二进制内嵌脚本 (`embed_launcher.py`) 与本地测试证书生成脚本 |
| `firmware/WpbtDxe/` | **Stage 0**：EDK2 OVMF DXE 驱动 (`WpbtDxe.c` / `WpbtDxe.inf`) 与固件集成指南 (`OVMF_INTEGRATION.md`) |

---

## 本地编译步骤（VS2019 x64 + Windows 10 SDK）

### 1. 编译 Stage 3 演示客户端 (`UefiDemoApp.exe`)

```bat
demo-app\build_demo.bat
```

输出：`dist\UefiDemoApp.exe`（`/MT` 静态链接，零外部运行库依赖）。

### 2. 生成测试签名证书（仅用于本地 QEMU / 测试机验证）

```powershell
powershell -ExecutionPolicy Bypass -File native-app\gen_test_cert.ps1
```

> 注意：`.pfx` 私钥文件已在 `.gitignore` 中排除，请勿提交到公开仓库。

### 3. 编译 Stage 2 下载器与 Stage 1 Native App

```bat
native-app\build_native.bat
```

该脚本会自动完成：
1. 调用 `launcher\build_launcher.bat` 生成 `WpbtLauncher.exe`；
2. 运行 `embed_launcher.py` 将 `WpbtLauncher.exe` 转为 `EmbeddedLauncher.h`；
3. 编译链接 `WpbtNativeApp.exe`（`/SUBSYSTEM:NATIVE /NODEFAULTLIB /INTEGRITYCHECK`，严格仅导入 `ntdll.dll`）；
4. 若存在 `WpbtTestCert.pfx`，自动执行 SHA-256 + `/ph` 代码签名。

### 4. 集成到 EDK2 OVMF 固件

参考 [`firmware/WpbtDxe/OVMF_INTEGRATION.md`](firmware/WpbtDxe/OVMF_INTEGRATION.md) 将 `WpbtDxe` 与 `WpbtNativeApp.exe` 集成到 `OvmfPkgX64.dsc` / `OvmfPkgX64.fdf` 并编译 `OVMF.fd`。

---

## 实测效果截图（QEMU + OVMF + Windows 10 22H2）

![UEFI 那点事演示 APP 实测截图](docs/demo_screenshot.png)

---

## 本地测试验证说明

Windows `smss.exe` 会强制校验证书签名与 `/INTEGRITYCHECK`。在测试虚拟机中验证完整链路前，请先以管理员身份执行一次：

```bat
bcdedit /set testsigning on
certutil -addstore Root WpbtTestCert.cer
certutil -addstore TrustedPublisher WpbtTestCert.cer
```

重启并加载启用了 `WpbtDxe` 的 `OVMF.fd` 后：
- **UEFI Shell**：`acpiview -s WPBT` 可查看已安装的 ACPI WPBT 表及参数；
- **Windows 事件日志**：`Microsoft-Windows-Subsys-SMSS` 记录 **Event ID 17**；
- **系统记录**：`C:\wpbt_log.txt` 与 `HKLM\SOFTWARE\WpbtDemo` 自动更新；
- **桌面效果**：进入桌面后 `WpbtLauncher.exe` 自动从 GitHub 下载并启动 **`UEFI 那点事演示 APP`**。
