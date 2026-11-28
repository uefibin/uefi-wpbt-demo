# OVMF 集成说明 (`WpbtDxe`)

将本目录中的 `WpbtDxe.c` 与 `WpbtDxe.inf` 放入 EDK2 仓库的 `OvmfPkg/WpbtDxe/` 目录，并将编译并签名好的 `WpbtNativeApp.exe` 放入 `OvmfPkg/WpbtDxe/NativeApp/WpbtNativeApp.exe`。

## 1. `OvmfPkg/OvmfPkg.dec`

在 `[Guids]` 节添加：

```ini
  gOvmfWpbtBinaryFileGuid               = {0x6b2e4c71, 0x9a3d, 0x4f12, {0x8c, 0x54, 0x7e, 0x21, 0x9b, 0x0a, 0x3f, 0x82}}
```

## 2. `OvmfPkg/OvmfPkgX64.dsc`

在 `[Components]` 节的 ACPI 驱动区域添加：

```ini
  OvmfPkg/WpbtDxe/WpbtDxe.inf
```

## 3. `OvmfPkg/OvmfPkgX64.fdf`

在 `[FV.DXEFV]` 中添加驱动 INF 与内嵌的 Native PE `RAW` 文件：

```ini
INF  OvmfPkg/WpbtDxe/WpbtDxe.inf
FILE FREEFORM = 6B2E4C71-9A3D-4F12-8C54-7E219B0A3F82 {
  SECTION RAW = OvmfPkg/WpbtDxe/NativeApp/WpbtNativeApp.exe
}
```

## 4. 编译 OVMF

```bat
build -p OvmfPkg/OvmfPkgX64.dsc -t VS2019 -a X64 -b RELEASE -D SECURE_BOOT_ENABLE -D ACPIVIEW_ENABLE=TRUE
```

## 5. 本地测试签名提示

Windows `smss.exe` 强制校验 WPBT 内二进制的 `/INTEGRITYCHECK` 标记与数字签名。
本地虚拟机实验时，可用 `native-app/gen_test_cert.ps1` 生成测试证书给 `WpbtNativeApp.exe` 签名，并在测试机 Windows 内执行：

```bat
bcdedit /set testsigning on
certutil -addstore Root WpbtTestCert.cer
certutil -addstore TrustedPublisher WpbtTestCert.cer
```
