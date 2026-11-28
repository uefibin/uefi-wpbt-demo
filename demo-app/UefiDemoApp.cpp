// UEFI 那点事演示 APP - Modern Direct2D + DirectWrite Desktop Demo
// Built with /MT (zero external C++ runtime DLL dependencies)

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <d2d1.h>
#include <dwrite.h>
#include <stdio.h>
#include <string>
#include <vector>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif

#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND 2
#endif

static const wchar_t* kWindowTitle = L"UEFI 那点事演示 APP";
static const wchar_t* kWindowClass = L"UefiWpbtModernDemoWindow";
static const wchar_t* kRepoUrl = L"https://github.com/uefibin/uefi-wpbt-demo";
static const float kBaseWidth = 960.0f;
static const float kBaseHeight = 660.0f;
static const UINT_PTR kTimerRefreshId = 1001;

#pragma pack(push, 1)
struct AcpiDescHeader {
    UINT32 Signature;
    UINT32 Length;
    UINT8  Revision;
    UINT8  Checksum;
    CHAR   OemId[6];
    CHAR   OemTableId[8];
    UINT32 OemRevision;
    UINT32 CreatorId;
    UINT32 CreatorRevision;
};

struct AcpiWpbtTable {
    AcpiDescHeader Header;
    UINT32         HandoffSize;
    UINT64         HandoffAddress;
    UINT8          ContentLayout;
    UINT8          ContentType;
    UINT16         CommandLineArgumentsLength;
};
#pragma pack(pop)

struct TelemetryData {
    bool wpbtPresent = false;
    UINT32 wpbtTableSize = 0;
    UINT32 wpbtHandoffSize = 0;
    UINT64 wpbtHandoffAddr = 0;
    std::wstring wpbtOemId;
    std::wstring wpbtCmdLine;

    bool regPresent = false;
    DWORD bootCount = 0;
    std::wstring stage1Status;
    std::wstring lastRunUtc;
    std::wstring regCmdLine;
    std::wstring regLauncherPath;
    std::wstring regDownloadUrl;

    bool wpbbinPresent = false;
    ULONGLONG wpbbinSize = 0;

    bool launcherStatePresent = false;
    std::wstring launchMode;
    std::wstring launcherStatus;
    std::wstring sourceUrl;
    std::wstring downloadedBytes;
    std::wstring downloadTimestamp;

    std::wstring computerName;
    std::wstring osVersion;
    std::wstring exePath;
    std::wstring dataDir;

    std::vector<std::wstring> logLines;
};

struct UiButton {
    int id = 0;
    std::wstring label;
    D2D1_RECT_F rect = {};
    bool hovered = false;
    bool pressed = false;
    bool primary = false;
};

struct AppState {
    HWND hwnd = nullptr;
    float dpiScale = 1.0f;
    ID2D1Factory* d2dFactory = nullptr;
    IDWriteFactory* dwFactory = nullptr;
    ID2D1HwndRenderTarget* rt = nullptr;
    bool usingSoftwareRt = false;

    IDWriteTextFormat* fmtHero = nullptr;
    IDWriteTextFormat* fmtPill = nullptr;
    IDWriteTextFormat* fmtSub = nullptr;
    IDWriteTextFormat* fmtCardTitle = nullptr;
    IDWriteTextFormat* fmtBadge = nullptr;
    IDWriteTextFormat* fmtBody = nullptr;
    IDWriteTextFormat* fmtMono = nullptr;
    IDWriteTextFormat* fmtBtn = nullptr;

    TelemetryData data;
    std::vector<UiButton> buttons;
    int pressedBtn = -1;
};

template <typename T>
static void SafeRelease(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

static std::wstring Utf8OrAnsiToWide(const std::string& s) {
    if (s.empty()) return L"";
    int len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.c_str(), (int)s.size(), nullptr, 0);
    UINT cp = CP_UTF8;
    if (len <= 0) {
        cp = CP_ACP;
        len = MultiByteToWideChar(cp, 0, s.c_str(), (int)s.size(), nullptr, 0);
    }
    if (len <= 0) return L"";
    std::wstring out((size_t)len, L'\0');
    MultiByteToWideChar(cp, 0, s.c_str(), (int)s.size(), &out[0], len);
    return out;
}

static std::wstring TrimWide(const std::wstring& in) {
    size_t start = 0;
    while (start < in.size() && (in[start] == L' ' || in[start] == L'\t' || in[start] == L'\r' || in[start] == L'\n')) {
        start++;
    }
    size_t end = in.size();
    while (end > start && (in[end - 1] == L' ' || in[end - 1] == L'\t' || in[end - 1] == L'\r' || in[end - 1] == L'\n')) {
        end--;
    }
    return in.substr(start, end - start);
}

static std::wstring FormatBytes(ULONGLONG bytes) {
    wchar_t buf[64] = {};
    if (bytes >= 1024ULL * 1024ULL) {
        swprintf_s(buf, L"%.2f MB (%llu B)", (double)bytes / (1024.0 * 1024.0), bytes);
    } else if (bytes >= 1024ULL) {
        swprintf_s(buf, L"%.1f KB (%llu B)", (double)bytes / 1024.0, bytes);
    } else {
        swprintf_s(buf, L"%llu B", bytes);
    }
    return buf;
}

static std::wstring ReadRegStr(HKEY root, const wchar_t* subkey, const wchar_t* valueName) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, subkey, 0, KEY_READ | KEY_WOW64_64KEY, &hKey) != ERROR_SUCCESS) {
        return L"";
    }
    DWORD type = 0;
    DWORD cb = 0;
    std::wstring res;
    if (RegQueryValueExW(hKey, valueName, nullptr, &type, nullptr, &cb) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ) && cb >= sizeof(wchar_t)) {
        std::vector<wchar_t> buf(cb / sizeof(wchar_t) + 2, L'\0');
        if (RegQueryValueExW(hKey, valueName, nullptr, &type, reinterpret_cast<LPBYTE>(buf.data()), &cb) == ERROR_SUCCESS) {
            res = buf.data();
        }
    }
    RegCloseKey(hKey);
    return res;
}

static bool ReadRegDword(HKEY root, const wchar_t* subkey, const wchar_t* valueName, DWORD& outVal) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, subkey, 0, KEY_READ | KEY_WOW64_64KEY, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD cb = sizeof(DWORD);
    DWORD val = 0;
    bool ok = (RegQueryValueExW(hKey, valueName, nullptr, &type, reinterpret_cast<LPBYTE>(&val), &cb) == ERROR_SUCCESS && type == REG_DWORD);
    RegCloseKey(hKey);
    if (ok) outVal = val;
    return ok;
}

static std::vector<std::wstring> ReadLastLines(const std::wstring& path, size_t maxLines) {
    std::vector<std::wstring> lines;
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return lines;
    }
    LARGE_INTEGER size = {};
    if (GetFileSizeEx(hFile, &size) && size.QuadPart > 0) {
        DWORD toRead = (size.QuadPart > 32768) ? 32768 : (DWORD)size.QuadPart;
        if (size.QuadPart > toRead) {
            LARGE_INTEGER off = {};
            off.QuadPart = size.QuadPart - toRead;
            SetFilePointerEx(hFile, off, nullptr, FILE_BEGIN);
        }
        std::string raw(toRead, '\0');
        DWORD readBytes = 0;
        if (ReadFile(hFile, &raw[0], toRead, &readBytes, nullptr) && readBytes > 0) {
            raw.resize(readBytes);
            std::wstring text = Utf8OrAnsiToWide(raw);
            size_t pos = 0;
            while (pos < text.size()) {
                size_t nl = text.find(L'\n', pos);
                std::wstring line = (nl == std::wstring::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
                line = TrimWide(line);
                if (!line.empty()) {
                    lines.push_back(line);
                }
                if (nl == std::wstring::npos) break;
                pos = nl + 1;
            }
            if (lines.size() > maxLines) {
                lines.erase(lines.begin(), lines.end() - maxLines);
            }
        }
    }
    CloseHandle(hFile);
    return lines;
}

static std::wstring GetTrueWindowsVersion() {
    typedef LONG(WINAPI* RtlGetVersionFn)(PRTL_OSVERSIONINFOW);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (ntdll) {
        auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"));
        if (fn) {
            RTL_OSVERSIONINFOW rovi = {};
            rovi.dwOSVersionInfoSize = sizeof(rovi);
            if (fn(&rovi) == 0) {
                std::wstring ubr = ReadRegStr(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"DisplayVersion");
                if (ubr.empty()) {
                    ubr = ReadRegStr(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"ReleaseId");
                }
                DWORD ubrNum = 0;
                bool hasUbr = ReadRegDword(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"UBR", ubrNum);
                wchar_t buf[128] = {};
                if (hasUbr) {
                    swprintf_s(buf, L"Windows %lu.%lu (Build %lu.%lu%s%s)",
                               rovi.dwMajorVersion, rovi.dwMinorVersion, rovi.dwBuildNumber, ubrNum,
                               ubr.empty() ? L"" : L" ", ubr.c_str());
                } else {
                    swprintf_s(buf, L"Windows %lu.%lu (Build %lu)", rovi.dwMajorVersion, rovi.dwMinorVersion, rovi.dwBuildNumber);
                }
                return buf;
            }
        }
    }
    return L"Windows x64";
}

static void QueryAcpiWpbt(TelemetryData& d) {
    // 'TBWP' little-endian == 0x54425057 ("WPBT")
    const DWORD sigWpbt = 0x54425057;
    UINT needed = GetSystemFirmwareTable('ACPI', sigWpbt, nullptr, 0);
    if (needed < sizeof(AcpiWpbtTable)) {
        return;
    }
    std::vector<BYTE> buf(needed, 0);
    UINT got = GetSystemFirmwareTable('ACPI', sigWpbt, buf.data(), needed);
    if (got < sizeof(AcpiWpbtTable)) {
        return;
    }
    const auto* wpbt = reinterpret_cast<const AcpiWpbtTable*>(buf.data());
    d.wpbtPresent = true;
    d.wpbtTableSize = wpbt->Header.Length;
    d.wpbtHandoffSize = wpbt->HandoffSize;
    d.wpbtHandoffAddr = wpbt->HandoffAddress;

    char oemBuf[16] = {};
    memcpy(oemBuf, wpbt->Header.OemId, 6);
    oemBuf[6] = ' ';
    memcpy(oemBuf + 7, wpbt->Header.OemTableId, 8);
    oemBuf[15] = '\0';
    d.wpbtOemId = TrimWide(Utf8OrAnsiToWide(oemBuf));

    if (wpbt->CommandLineArgumentsLength >= sizeof(wchar_t) &&
        sizeof(AcpiWpbtTable) + wpbt->CommandLineArgumentsLength <= got) {
        size_t chars = wpbt->CommandLineArgumentsLength / sizeof(wchar_t);
        const wchar_t* wptr = reinterpret_cast<const wchar_t*>(buf.data() + sizeof(AcpiWpbtTable));
        std::wstring cmd(wptr, chars);
        size_t nul = cmd.find(L'\0');
        if (nul != std::wstring::npos) cmd.resize(nul);
        d.wpbtCmdLine = cmd;
    }
}

static void RefreshTelemetry(TelemetryData& d) {
    d = TelemetryData{};

    QueryAcpiWpbt(d);

    const wchar_t* subkey = L"SOFTWARE\\WpbtDemo";
    DWORD bc = 0;
    if (ReadRegDword(HKEY_LOCAL_MACHINE, subkey, L"BootCount", bc)) {
        d.regPresent = true;
        d.bootCount = bc;
    }
    d.stage1Status = ReadRegStr(HKEY_LOCAL_MACHINE, subkey, L"Status");
    if (!d.stage1Status.empty()) d.regPresent = true;
    d.lastRunUtc = ReadRegStr(HKEY_LOCAL_MACHINE, subkey, L"LastRunUtc");
    d.regCmdLine = ReadRegStr(HKEY_LOCAL_MACHINE, subkey, L"CommandLine");
    d.regLauncherPath = ReadRegStr(HKEY_LOCAL_MACHINE, subkey, L"LauncherPath");
    d.regDownloadUrl = ReadRegStr(HKEY_LOCAL_MACHINE, subkey, L"DownloadUrl");

    wchar_t sysDir[MAX_PATH] = {};
    if (GetSystemDirectoryW(sysDir, MAX_PATH) > 0) {
        std::wstring wpbbin = std::wstring(sysDir) + L"\\wpbbin.exe";
        WIN32_FILE_ATTRIBUTE_DATA fad = {};
        if (GetFileAttributesExW(wpbbin.c_str(), GetFileExInfoStandard, &fad)) {
            d.wpbbinPresent = true;
            d.wpbbinSize = ((ULONGLONG)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
        }
    }

    wchar_t localAppData[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH) > 0) {
        d.dataDir = std::wstring(localAppData) + L"\\WpbtDemo";
    } else {
        wchar_t tempDir[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, tempDir);
        d.dataDir = std::wstring(tempDir) + L"WpbtDemo";
    }

    std::wstring cmdRaw = GetCommandLineW();
    if (cmdRaw.find(L"--offline-cached") != std::wstring::npos) {
        d.launchMode = L"离线缓存兜底启动 (--offline-cached)";
    } else if (cmdRaw.find(L"--from-launcher") != std::wstring::npos) {
        d.launchMode = L"开机自动拉起 (Stage 2 WpbtLauncher)";
    } else {
        d.launchMode = L"手动直接运行";
    }

    std::wstring statePath = d.dataDir + L"\\launcher_state.txt";
    auto stateLines = ReadLastLines(statePath, 16);
    if (!stateLines.empty()) {
        d.launcherStatePresent = true;
        for (const auto& ln : stateLines) {
            size_t eq = ln.find(L'=');
            if (eq == std::wstring::npos) continue;
            std::wstring k = ln.substr(0, eq);
            std::wstring v = ln.substr(eq + 1);
            if (k == L"Status") d.launcherStatus = v;
            else if (k == L"SourceUrl") d.sourceUrl = v;
            else if (k == L"DownloadedBytes") d.downloadedBytes = v;
            else if (k == L"TimestampUtc") d.downloadTimestamp = v;
        }
    }

    wchar_t compName[MAX_COMPUTERNAME_LENGTH + 1] = {};
    DWORD compLen = MAX_COMPUTERNAME_LENGTH + 1;
    if (GetComputerNameW(compName, &compLen)) {
        d.computerName = compName;
    }
    d.osVersion = GetTrueWindowsVersion();

    wchar_t modPath[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, modPath, MAX_PATH) > 0) {
        d.exePath = modPath;
    }

    auto bootLogs = ReadLastLines(L"C:\\wpbt_log.txt", 3);
    if (bootLogs.empty()) {
        wchar_t winDir[MAX_PATH] = {};
        if (GetWindowsDirectoryW(winDir, MAX_PATH) > 0) {
            bootLogs = ReadLastLines(std::wstring(winDir) + L"\\wpbt_log.txt", 3);
        }
    }
    for (const auto& l : bootLogs) {
        d.logLines.push_back(L"[SMSS] " + l);
    }
    auto launcherLogs = ReadLastLines(d.dataDir + L"\\launcher.log", 3);
    for (const auto& l : launcherLogs) {
        d.logLines.push_back(L"[HTTP] " + l);
    }
    if (d.logLines.empty()) {
        d.logLines.push_back(L"暂无本地 WPBT 执行日志。请通过 OVMF + WpbtDxe 引导 Windows 后查看完整全链路记录。");
    }
}

static void LayoutButtons(AppState& st, float w, float h) {
    st.buttons.clear();
    float barY = h - 58.0f;
    float btnH = 34.0f;
    float x = 28.0f;
    float gap = 12.0f;

    struct Def { int id; const wchar_t* label; float w; bool primary; };
    Def defs[] = {
        { 1, L"刷新 WPBT 状态", 148.0f, true },
        { 2, L"打开 GitHub 仓库", 154.0f, false },
        { 3, L"打开日志目录", 136.0f, false },
        { 4, L"退出程序", 104.0f, false },
    };
    for (size_t i = 0; i < sizeof(defs) / sizeof(defs[0]); i++) {
        UiButton b;
        b.id = defs[i].id;
        b.label = defs[i].label;
        b.primary = defs[i].primary;
        if (defs[i].id == 4) {
            b.rect = D2D1::RectF(w - 28.0f - defs[i].w, barY, w - 28.0f, barY + btnH);
        } else {
            b.rect = D2D1::RectF(x, barY, x + defs[i].w, barY + btnH);
            x += defs[i].w + gap;
        }
        st.buttons.push_back(b);
    }
}

static HRESULT EnsureRenderResources(AppState& st) {
    if (st.rt) return S_OK;

    RECT rc = {};
    GetClientRect(st.hwnd, &rc);
    D2D1_SIZE_U size = D2D1::SizeU((UINT32)(rc.right - rc.left), (UINT32)(rc.bottom - rc.top));
    if (size.width == 0 || size.height == 0) return S_OK;

    D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_UNKNOWN, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f * st.dpiScale,
        96.0f * st.dpiScale);

    HRESULT hr = st.d2dFactory->CreateHwndRenderTarget(
        rtProps,
        D2D1::HwndRenderTargetProperties(st.hwnd, size),
        &st.rt);
    st.usingSoftwareRt = false;

    if (FAILED(hr)) {
        rtProps.type = D2D1_RENDER_TARGET_TYPE_SOFTWARE;
        hr = st.d2dFactory->CreateHwndRenderTarget(
            rtProps,
            D2D1::HwndRenderTargetProperties(st.hwnd, size),
            &st.rt);
        st.usingSoftwareRt = SUCCEEDED(hr);
    }
    return hr;
}

static void DrawRoundedCard(
    ID2D1HwndRenderTarget* rt,
    const D2D1_RECT_F& r,
    float radius,
    ID2D1Brush* fillBrush,
    ID2D1Brush* borderBrush,
    float borderWidth = 1.0f)
{
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(r, radius, radius);
    if (fillBrush) rt->FillRoundedRectangle(rr, fillBrush);
    if (borderBrush) rt->DrawRoundedRectangle(rr, borderBrush, borderWidth);
}

static void DrawTextClipped(
    ID2D1HwndRenderTarget* rt,
    const std::wstring& text,
    IDWriteTextFormat* fmt,
    const D2D1_RECT_F& r,
    ID2D1Brush* brush)
{
    if (!fmt || !brush) return;
    rt->DrawTextW(text.c_str(), (UINT32)text.size(), fmt, r, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

static void Render(AppState& st) {
    if (FAILED(EnsureRenderResources(st)) || !st.rt) return;

    D2D1_SIZE_F sz = st.rt->GetSize();
    float w = sz.width;
    float h = sz.height;
    LayoutButtons(st, w, h);

    st.rt->BeginDraw();
    st.rt->SetTransform(D2D1::Matrix3x2F::Identity());

    // Background gradient (#0B1120 -> #0F172A)
    ID2D1GradientStopCollection* stops = nullptr;
    D2D1_GRADIENT_STOP gStops[2] = {
        { 0.0f, D2D1::ColorF(0x0B1120) },
        { 1.0f, D2D1::ColorF(0x111C33) }
    };
    ID2D1LinearGradientBrush* bgBrush = nullptr;
    if (SUCCEEDED(st.rt->CreateGradientStopCollection(gStops, 2, &stops))) {
        st.rt->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(w, h)),
            stops,
            &bgBrush);
        stops->Release();
    }
    if (bgBrush) {
        st.rt->FillRectangle(D2D1::RectF(0, 0, w, h), bgBrush);
        bgBrush->Release();
    } else {
        st.rt->Clear(D2D1::ColorF(0x0B1120));
    }

    // Brushes
    ID2D1SolidColorBrush* brCard = nullptr;
    ID2D1SolidColorBrush* brCardAlt = nullptr;
    ID2D1SolidColorBrush* brBorder = nullptr;
    ID2D1SolidColorBrush* brText = nullptr;
    ID2D1SolidColorBrush* brMuted = nullptr;
    ID2D1SolidColorBrush* brCyan = nullptr;
    ID2D1SolidColorBrush* brGreen = nullptr;
    ID2D1SolidColorBrush* brAmber = nullptr;
    ID2D1SolidColorBrush* brIndigo = nullptr;
    ID2D1SolidColorBrush* brPillBg = nullptr;
    ID2D1SolidColorBrush* brBtnBg = nullptr;
    ID2D1SolidColorBrush* brBtnHover = nullptr;
    ID2D1SolidColorBrush* brPrimaryBg = nullptr;
    ID2D1SolidColorBrush* brPrimaryHover = nullptr;
    ID2D1SolidColorBrush* brDarkText = nullptr;

    st.rt->CreateSolidColorBrush(D2D1::ColorF(0x162033, 0.96f), &brCard);
    st.rt->CreateSolidColorBrush(D2D1::ColorF(0x0D1526, 0.96f), &brCardAlt);
    st.rt->CreateSolidColorBrush(D2D1::ColorF(0x27354F), &brBorder);
    st.rt->CreateSolidColorBrush(D2D1::ColorF(0xF1F5F9), &brText);
    st.rt->CreateSolidColorBrush(D2D1::ColorF(0x94A3B8), &brMuted);
    st.rt->CreateSolidColorBrush(D2D1::ColorF(0x38BDF8), &brCyan);
    st.rt->CreateSolidColorBrush(D2D1::ColorF(0x34D399), &brGreen);
    st.rt->CreateSolidColorBrush(D2D1::ColorF(0xFBBF24), &brAmber);
    st.rt->CreateSolidColorBrush(D2D1::ColorF(0x818CF8), &brIndigo);
    st.rt->CreateSolidColorBrush(D2D1::ColorF(0x1E293B), &brPillBg);
    st.rt->CreateSolidColorBrush(D2D1::ColorF(0x1E293B), &brBtnBg);
    st.rt->CreateSolidColorBrush(D2D1::ColorF(0x2A3952), &brBtnHover);
    st.rt->CreateSolidColorBrush(D2D1::ColorF(0x0EA5E9), &brPrimaryBg);
    st.rt->CreateSolidColorBrush(D2D1::ColorF(0x38BDF8), &brPrimaryHover);
    st.rt->CreateSolidColorBrush(D2D1::ColorF(0x06121E), &brDarkText);

    // Top accent glow line
    st.rt->FillRectangle(D2D1::RectF(0, 0, w, 3.0f), brCyan);

    // 1. Hero Header
    const float pad = 28.0f;
    D2D1_RECT_F pillRect = D2D1::RectF(pad, 20.0f, pad + 265.0f, 44.0f);
    DrawRoundedCard(st.rt, pillRect, 12.0f, brPillBg, brCyan, 1.0f);
    DrawTextClipped(st.rt, L"ACPI WPBT  •  固件到桌面全链路演示", st.fmtPill,
                    D2D1::RectF(pillRect.left + 12.0f, pillRect.top + 4.0f, pillRect.right - 8.0f, pillRect.bottom), brCyan);

    // Right status indicator pill
    D2D1_RECT_F rightPill = D2D1::RectF(w - pad - 210.0f, 20.0f, w - pad, 44.0f);
    bool fullChainOk = st.data.wpbtPresent && st.data.regPresent;
    DrawRoundedCard(st.rt, rightPill, 12.0f, brPillBg, fullChainOk ? brGreen : brAmber, 1.0f);
    DrawTextClipped(st.rt,
                    fullChainOk ? L"● WPBT 固件链路已激活" : L"● 独立运行 / 未检测到 WPBT",
                    st.fmtPill,
                    D2D1::RectF(rightPill.left + 14.0f, rightPill.top + 4.0f, rightPill.right - 8.0f, rightPill.bottom),
                    fullChainOk ? brGreen : brAmber);

    DrawTextClipped(st.rt, L"UEFI 那点事演示 APP", st.fmtHero,
                    D2D1::RectF(pad, 52.0f, w - pad, 96.0f), brText);

    DrawTextClipped(st.rt,
                    L"由 UEFI 固件 ACPI WPBT 表释放 Native Dropper -> 开机后联网拉取 GitHub 最新现代化 UI 客户端并启动",
                    st.fmtSub,
                    D2D1::RectF(pad, 96.0f, w - pad, 120.0f), brMuted);

    // 2. 3-Stage Pipeline Strip
    float stripTop = 128.0f;
    float stripH = 104.0f;
    float cardGap = 14.0f;
    float stageW = (w - pad * 2.0f - cardGap * 2.0f) / 3.0f;

    struct StageInfo {
        const wchar_t* step;
        const wchar_t* title;
        std::wstring badge;
        std::wstring line1;
        std::wstring line2;
        bool active;
        ID2D1SolidColorBrush* accent;
    };

    wchar_t buf1[128] = {}, buf2[128] = {}, buf3[128] = {};
    if (st.data.wpbtPresent) {
        swprintf_s(buf1, L"表大小: %u B  |  PE: %s", st.data.wpbtTableSize, FormatBytes(st.data.wpbtHandoffSize).c_str());
    } else {
        swprintf_s(buf1, L"GetSystemFirmwareTable('WPBT') 未命中");
    }
    if (st.data.regPresent) {
        swprintf_s(buf2, L"BootCount = %lu  |  wpbbin: %s",
                   st.data.bootCount,
                   st.data.wpbbinPresent ? FormatBytes(st.data.wpbbinSize).c_str() : L"已清理/未见");
    } else {
        swprintf_s(buf2, L"HKLM\\SOFTWARE\\WpbtDemo 尚无记录");
    }
    if (st.data.launcherStatePresent) {
        swprintf_s(buf3, L"状态: %s (%s)",
                   st.data.launcherStatus.empty() ? L"OK" : st.data.launcherStatus.c_str(),
                   st.data.downloadedBytes.empty() ? L"cached" : (st.data.downloadedBytes + L" B").c_str());
    } else {
        swprintf_s(buf3, L"当前方式: %s", st.data.launchMode.c_str());
    }

    StageInfo stages[3] = {
        { L"STAGE 01", L"UEFI 固件发布 WPBT",
          st.data.wpbtPresent ? L"已检测" : L"未检测到",
          buf1,
          st.data.wpbtPresent ? (L"OEM ID: " + st.data.wpbtOemId) : L"需通过带 WpbtDxe 的 OVMF 引导",
          st.data.wpbtPresent, brCyan },
        { L"STAGE 02", L"smss.exe Native 释放",
          st.data.regPresent ? L"已执行" : L"待触发",
          buf2,
          st.data.stage1Status.empty() ? L"Waiting for early-boot smss.exe" : (L"阶段状态: " + st.data.stage1Status),
          st.data.regPresent, brIndigo },
        { L"STAGE 03", L"GitHub 联网拉取 UI",
          st.data.launcherStatePresent ? L"已同步" : L"就绪",
          buf3,
          st.data.downloadTimestamp.empty() ? L"仓库: uefibin/uefi-wpbt-demo" : (L"时间: " + st.data.downloadTimestamp),
          true, brGreen },
    };

    for (int i = 0; i < 3; i++) {
        float x0 = pad + i * (stageW + cardGap);
        D2D1_RECT_F r = D2D1::RectF(x0, stripTop, x0 + stageW, stripTop + stripH);
        DrawRoundedCard(st.rt, r, 10.0f, brCard, stages[i].active ? stages[i].accent : brBorder, 1.0f);
        st.rt->FillRectangle(D2D1::RectF(r.left + 12.0f, r.top, r.left + 64.0f, r.top + 3.0f), stages[i].accent);

        DrawTextClipped(st.rt, stages[i].step, st.fmtBadge, D2D1::RectF(r.left + 14.0f, r.top + 10.0f, r.left + 120.0f, r.top + 28.0f), stages[i].accent);

        D2D1_RECT_F bRect = D2D1::RectF(r.right - 84.0f, r.top + 9.0f, r.right - 12.0f, r.top + 28.0f);
        DrawRoundedCard(st.rt, bRect, 8.0f, brPillBg, stages[i].active ? stages[i].accent : brBorder, 1.0f);
        DrawTextClipped(st.rt, stages[i].badge, st.fmtBadge, D2D1::RectF(bRect.left + 10.0f, bRect.top + 2.0f, bRect.right - 4.0f, bRect.bottom),
                        stages[i].active ? stages[i].accent : brMuted);

        DrawTextClipped(st.rt, stages[i].title, st.fmtCardTitle, D2D1::RectF(r.left + 14.0f, r.top + 30.0f, r.right - 12.0f, r.top + 54.0f), brText);
        DrawTextClipped(st.rt, stages[i].line1, st.fmtBody, D2D1::RectF(r.left + 14.0f, r.top + 56.0f, r.right - 12.0f, r.top + 76.0f), brMuted);
        DrawTextClipped(st.rt, stages[i].line2, st.fmtBody, D2D1::RectF(r.left + 14.0f, r.top + 76.0f, r.right - 12.0f, r.top + 96.0f), brMuted);
    }

    // 3. Telemetry 2x2 Grid
    float gridTop = stripTop + stripH + 14.0f;
    float gridRowH = 112.0f;
    float gridW = (w - pad * 2.0f - cardGap) / 2.0f;

    struct GridCard {
        const wchar_t* title;
        std::wstring line1;
        std::wstring line2;
        std::wstring line3;
        bool mono;
    };

    std::wstring cmdVal = !st.data.regCmdLine.empty() ? st.data.regCmdLine : (!st.data.wpbtCmdLine.empty() ? st.data.wpbtCmdLine : L"(未检测到 WPBT 命令行参数)");
    std::wstring urlVal = !st.data.sourceUrl.empty() ? st.data.sourceUrl : (!st.data.regDownloadUrl.empty() ? st.data.regDownloadUrl : L"https://github.com/uefibin/uefi-wpbt-demo/releases/latest/download/UefiDemoApp.exe");

    GridCard cards[4] = {
        { L"固件透传参数 (ACPI WPBT CommandLine)",
          cmdVal,
          L"物理交接地址 (HandoffAddress): " + ([&]() -> std::wstring {
              if (!st.data.wpbtPresent) return L"N/A";
              wchar_t hb[32] = {};
              swprintf_s(hb, L"0x%llX", (unsigned long long)st.data.wpbtHandoffAddr);
              return hb;
          })(),
          L"ACPI 表格源: GetSystemFirmwareTable('ACPI', 'WPBT')",
          true },
        { L"Native 启动遥测 (HKLM\\SOFTWARE\\WpbtDemo)",
          L"最近运行时间 (UTC): " + (st.data.lastRunUtc.empty() ? L"N/A" : st.data.lastRunUtc),
          L"释放的 Stage 2 Launcher: " + (st.data.regLauncherPath.empty() ? L"C:\\ProgramData\\WpbtDemo\\WpbtLauncher.exe" : st.data.regLauncherPath),
          std::wstring(L"系统释放文件: ") + (st.data.wpbbinPresent ? L"C:\\Windows\\System32\\wpbbin.exe 存在" : L"wpbbin.exe 尚未写入"),
          false },
        { L"GitHub 自动下载信息 (Stage 2 -> Stage 3)",
          L"下载地址: " + urlVal,
          L"触发模式: " + st.data.launchMode,
          L"渲染后端: Direct2D (" + std::wstring(st.usingSoftwareRt ? L"WARP Software" : L"Hardware/Default") + L")",
          false },
        { L"本地运行环境信息",
          L"主机名: " + (st.data.computerName.empty() ? L"Unknown" : st.data.computerName) + L"   |   架构: x64",
          L"系统版本: " + st.data.osVersion,
          L"当前进程: " + st.data.exePath,
          false }
    };

    for (int i = 0; i < 4; i++) {
        int row = i / 2;
        int col = i % 2;
        float x0 = pad + col * (gridW + cardGap);
        float y0 = gridTop + row * (gridRowH + 12.0f);
        D2D1_RECT_F r = D2D1::RectF(x0, y0, x0 + gridW, y0 + gridRowH);
        DrawRoundedCard(st.rt, r, 10.0f, brCard, brBorder, 1.0f);

        DrawTextClipped(st.rt, cards[i].title, st.fmtCardTitle, D2D1::RectF(r.left + 14.0f, r.top + 10.0f, r.right - 14.0f, r.top + 32.0f), brCyan);
        DrawTextClipped(st.rt, cards[i].line1, cards[i].mono ? st.fmtMono : st.fmtBody, D2D1::RectF(r.left + 14.0f, r.top + 36.0f, r.right - 14.0f, r.top + 60.0f), brText);
        DrawTextClipped(st.rt, cards[i].line2, st.fmtBody, D2D1::RectF(r.left + 14.0f, r.top + 62.0f, r.right - 14.0f, r.top + 82.0f), brMuted);
        DrawTextClipped(st.rt, cards[i].line3, st.fmtBody, D2D1::RectF(r.left + 14.0f, r.top + 84.0f, r.right - 14.0f, r.top + 104.0f), brMuted);
    }

    // 4. Live Log Viewer Card
    float logTop = gridTop + gridRowH * 2.0f + 24.0f;
    float logBottom = h - 72.0f;
    D2D1_RECT_F logRect = D2D1::RectF(pad, logTop, w - pad, logBottom);
    DrawRoundedCard(st.rt, logRect, 10.0f, brCardAlt, brBorder, 1.0f);
    DrawTextClipped(st.rt, L"实时链路日志 (C:\\wpbt_log.txt & %LOCALAPPDATA%\\WpbtDemo\\launcher.log)",
                    st.fmtCardTitle, D2D1::RectF(logRect.left + 14.0f, logRect.top + 8.0f, logRect.right - 14.0f, logRect.top + 30.0f), brIndigo);

    std::wstring joinedLogs;
    for (size_t i = 0; i < st.data.logLines.size(); i++) {
        if (i > 0) joinedLogs += L"\n";
        joinedLogs += st.data.logLines[i];
    }
    DrawTextClipped(st.rt, joinedLogs, st.fmtMono,
                    D2D1::RectF(logRect.left + 14.0f, logRect.top + 32.0f, logRect.right - 14.0f, logRect.bottom - 8.0f), brText);

    // 5. Action Buttons
    for (const auto& b : st.buttons) {
        ID2D1SolidColorBrush* bg = nullptr;
        ID2D1SolidColorBrush* border = brBorder;
        ID2D1SolidColorBrush* fg = brText;
        if (b.primary) {
            bg = b.hovered ? brPrimaryHover : brPrimaryBg;
            border = brCyan;
            fg = brDarkText;
        } else {
            bg = b.hovered ? brBtnHover : brBtnBg;
        }
        DrawRoundedCard(st.rt, b.rect, 8.0f, bg, border, 1.0f);
        DrawTextClipped(st.rt, b.label, st.fmtBtn, b.rect, fg);
    }

    HRESULT hr = st.rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        SafeRelease(st.rt);
    }

    SafeRelease(brCard);
    SafeRelease(brCardAlt);
    SafeRelease(brBorder);
    SafeRelease(brText);
    SafeRelease(brMuted);
    SafeRelease(brCyan);
    SafeRelease(brGreen);
    SafeRelease(brAmber);
    SafeRelease(brIndigo);
    SafeRelease(brPillBg);
    SafeRelease(brBtnBg);
    SafeRelease(brBtnHover);
    SafeRelease(brPrimaryBg);
    SafeRelease(brPrimaryHover);
    SafeRelease(brDarkText);
}

static bool InitDeviceIndependent(AppState& st) {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &st.d2dFactory))) {
        return false;
    }
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&st.dwFactory)))) {
        return false;
    }

    auto mkFmt = [&](const wchar_t* font, float size, DWRITE_FONT_WEIGHT weight, IDWriteTextFormat** out,
                     DWRITE_TEXT_ALIGNMENT hAlign = DWRITE_TEXT_ALIGNMENT_LEADING,
                     DWRITE_PARAGRAPH_ALIGNMENT vAlign = DWRITE_PARAGRAPH_ALIGNMENT_NEAR) {
        if (SUCCEEDED(st.dwFactory->CreateTextFormat(font, nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", out))) {
            (*out)->SetTextAlignment(hAlign);
            (*out)->SetParagraphAlignment(vAlign);
            (*out)->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            DWRITE_TRIMMING trim = { DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
            (*out)->SetTrimming(&trim, nullptr);
        }
    };

    mkFmt(L"Microsoft YaHei UI", 30.0f, DWRITE_FONT_WEIGHT_BOLD, &st.fmtHero);
    mkFmt(L"Microsoft YaHei UI", 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, &st.fmtPill);
    mkFmt(L"Microsoft YaHei UI", 13.0f, DWRITE_FONT_WEIGHT_NORMAL, &st.fmtSub);
    mkFmt(L"Microsoft YaHei UI", 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, &st.fmtCardTitle);
    mkFmt(L"Microsoft YaHei UI", 11.0f, DWRITE_FONT_WEIGHT_BOLD, &st.fmtBadge);
    mkFmt(L"Microsoft YaHei UI", 12.0f, DWRITE_FONT_WEIGHT_NORMAL, &st.fmtBody);
    mkFmt(L"Consolas", 11.5f, DWRITE_FONT_WEIGHT_NORMAL, &st.fmtMono);
    mkFmt(L"Microsoft YaHei UI", 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, &st.fmtBtn,
          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    return st.fmtHero != nullptr && st.fmtBody != nullptr;
}

static void HandleButtonClick(AppState& st, int id) {
    if (id == 1) {
        RefreshTelemetry(st.data);
        InvalidateRect(st.hwnd, nullptr, FALSE);
    } else if (id == 2) {
        ShellExecuteW(st.hwnd, L"open", kRepoUrl, nullptr, nullptr, SW_SHOWNORMAL);
    } else if (id == 3) {
        CreateDirectoryW(st.data.dataDir.c_str(), nullptr);
        ShellExecuteW(st.hwnd, L"open", st.data.dataDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    } else if (id == 4) {
        PostMessageW(st.hwnd, WM_CLOSE, 0, 0);
    }
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<AppState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        st = reinterpret_cast<AppState*>(cs->lpCreateParams);
        st->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        SetTimer(hwnd, kTimerRefreshId, 5000, nullptr);
        return 0;
    }
    case WM_SIZE:
        if (st && st->rt) {
            UINT w = LOWORD(lp);
            UINT h = HIWORD(lp);
            if (w > 0 && h > 0) {
                st->rt->Resize(D2D1::SizeU(w, h));
            }
        }
        return 0;
    case WM_TIMER:
        if (st && wp == kTimerRefreshId) {
            RefreshTelemetry(st->data);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSEMOVE:
        if (st) {
            float x = (float)(short)LOWORD(lp) / st->dpiScale;
            float y = (float)(short)HIWORD(lp) / st->dpiScale;
            bool changed = false;
            bool anyHover = false;
            for (auto& b : st->buttons) {
                bool h = (x >= b.rect.left && x <= b.rect.right && y >= b.rect.top && y <= b.rect.bottom);
                if (h != b.hovered) {
                    b.hovered = h;
                    changed = true;
                }
                if (h) anyHover = true;
            }
            SetCursor(LoadCursorW(nullptr, anyHover ? IDC_HAND : IDC_ARROW));
            if (changed) InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN:
        if (st) {
            float x = (float)(short)LOWORD(lp) / st->dpiScale;
            float y = (float)(short)HIWORD(lp) / st->dpiScale;
            st->pressedBtn = -1;
            for (const auto& b : st->buttons) {
                if (x >= b.rect.left && x <= b.rect.right && y >= b.rect.top && y <= b.rect.bottom) {
                    st->pressedBtn = b.id;
                    SetCapture(hwnd);
                    break;
                }
            }
        }
        return 0;
    case WM_LBUTTONUP:
        if (st) {
            int pressed = st->pressedBtn;
            st->pressedBtn = -1;
            ReleaseCapture();
            if (pressed != -1) {
                float x = (float)(short)LOWORD(lp) / st->dpiScale;
                float y = (float)(short)HIWORD(lp) / st->dpiScale;
                for (const auto& b : st->buttons) {
                    if (b.id == pressed && x >= b.rect.left && x <= b.rect.right && y >= b.rect.top && y <= b.rect.bottom) {
                        HandleButtonClick(*st, b.id);
                        break;
                    }
                }
            }
        }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps = {};
        BeginPaint(hwnd, &ps);
        if (st) Render(*st);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DESTROY:
        KillTimer(hwnd, kTimerRefreshId);
        if (st) SafeRelease(st->rt);
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nCmdShow) {
    SetProcessDPIAware();

    AppState st;
    HDC screenDc = GetDC(nullptr);
    if (screenDc) {
        st.dpiScale = (float)GetDeviceCaps(screenDc, LOGPIXELSX) / 96.0f;
        if (st.dpiScale < 1.0f) st.dpiScale = 1.0f;
        ReleaseDC(nullptr, screenDc);
    }

    if (!InitDeviceIndependent(st)) {
        MessageBoxW(nullptr, L"无法初始化 Direct2D / DirectWrite 渲染引擎。", kWindowTitle, MB_ICONERROR);
        return 1;
    }
    RefreshTelemetry(st.data);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.lpszClassName = kWindowClass;
    RegisterClassExW(&wc);

    RECT rc = { 0, 0, (LONG)(kBaseWidth * st.dpiScale), (LONG)(kBaseHeight * st.dpiScale) };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&rc, style, FALSE);
    int winW = rc.right - rc.left;
    int winH = rc.bottom - rc.top;
    int posX = (GetSystemMetrics(SM_CXSCREEN) - winW) / 2;
    int posY = (GetSystemMetrics(SM_CYSCREEN) - winH) / 2;

    HWND hwnd = CreateWindowExW(
        0, kWindowClass, kWindowTitle, style,
        posX, posY, winW, winH,
        nullptr, nullptr, hInst, &st);
    if (!hwnd) return 1;

    BOOL dark = TRUE;
    if (FAILED(DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark)))) {
        DwmSetWindowAttribute(hwnd, 19, &dark, sizeof(dark));
    }
    DWORD corner = DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg = {};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    SafeRelease(st.fmtHero);
    SafeRelease(st.fmtPill);
    SafeRelease(st.fmtSub);
    SafeRelease(st.fmtCardTitle);
    SafeRelease(st.fmtBadge);
    SafeRelease(st.fmtBody);
    SafeRelease(st.fmtMono);
    SafeRelease(st.fmtBtn);
    SafeRelease(st.dwFactory);
    SafeRelease(st.d2dFactory);
    return (int)msg.wParam;
}
