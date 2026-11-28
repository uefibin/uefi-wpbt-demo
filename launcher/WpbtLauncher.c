// Stage 2 Silent Win32 Downloader for UEFI WPBT Demo
// Launched automatically on desktop login via HKLM\...\Run
// Downloads UefiDemoApp.exe from GitHub Release using WinHTTP and launches it.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")

#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif

#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3 0x00002000
#endif

static const wchar_t* kDefaultPrimaryUrl =
    L"https://github.com/uefibin/uefi-wpbt-demo/releases/latest/download/UefiDemoApp.exe";
static const wchar_t* kFallbackRawUrl =
    L"https://raw.githubusercontent.com/uefibin/uefi-wpbt-demo/main/dist/UefiDemoApp.exe";

static wchar_t g_DataDir[MAX_PATH] = {0};
static wchar_t g_LogPath[MAX_PATH] = {0};

static void GetUtcTimestampW(wchar_t* out, size_t cch) {
    SYSTEMTIME st = {0};
    GetSystemTime(&st);
    swprintf_s(out, cch, L"%04u-%02u-%02u %02u:%02u:%02u UTC",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}

static void AppendLog(const wchar_t* fmt, ...) {
    wchar_t ts[64] = {0};
    wchar_t msg[1024] = {0};
    wchar_t full[1152] = {0};
    va_list ap;

    GetUtcTimestampW(ts, _countof(ts));
    va_start(ap, fmt);
    vswprintf_s(msg, _countof(msg), fmt, ap);
    va_end(ap);

    swprintf_s(full, _countof(full), L"[%s] %s\r\n", ts, msg);

    int utf8Len = WideCharToMultiByte(CP_UTF8, 0, full, -1, NULL, 0, NULL, NULL);
    if (utf8Len <= 1) return;

    char* utf8 = (char*)HeapAlloc(GetProcessHeap(), 0, (SIZE_T)utf8Len);
    if (!utf8) return;
    WideCharToMultiByte(CP_UTF8, 0, full, -1, utf8, utf8Len, NULL, NULL);

    HANDLE hFile = CreateFileW(
        g_LogPath,
        FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        NULL);
    if (hFile != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(hFile, utf8, (DWORD)(utf8Len - 1), &written, NULL);
        CloseHandle(hFile);
    }
    HeapFree(GetProcessHeap(), 0, utf8);
}

static BOOL ReadRegString(HKEY root, const wchar_t* subkey, const wchar_t* name, wchar_t* out, DWORD cchOut) {
    HKEY hKey = NULL;
    if (RegOpenKeyExW(root, subkey, 0, KEY_READ | KEY_WOW64_64KEY, &hKey) != ERROR_SUCCESS) {
        return FALSE;
    }
    DWORD type = 0;
    DWORD cb = cchOut * sizeof(wchar_t);
    LSTATUS st = RegQueryValueExW(hKey, name, NULL, &type, (LPBYTE)out, &cb);
    RegCloseKey(hKey);
    if (st == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && cb >= sizeof(wchar_t)) {
        out[cchOut - 1] = L'\0';
        return out[0] != L'\0';
    }
    return FALSE;
}

static void WriteUserStatusReg(const wchar_t* statusText, const wchar_t* urlText) {
    HKEY hKey = NULL;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\WpbtDemo", 0, NULL,
                          REG_OPTION_NON_VOLATILE, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(hKey, L"LauncherStatus", 0, REG_SZ,
                       (const BYTE*)statusText, (DWORD)((wcslen(statusText) + 1) * sizeof(wchar_t)));
        if (urlText && urlText[0] != L'\0') {
            RegSetValueExW(hKey, L"LastSourceUrl", 0, REG_SZ,
                           (const BYTE*)urlText, (DWORD)((wcslen(urlText) + 1) * sizeof(wchar_t)));
        }
        RegCloseKey(hKey);
    }
}

static void WriteStateFile(const wchar_t* status, const wchar_t* url, ULONGLONG bytes) {
    wchar_t statePath[MAX_PATH] = {0};
    wchar_t ts[64] = {0};
    wchar_t content[1536] = {0};

    swprintf_s(statePath, _countof(statePath), L"%s\\launcher_state.txt", g_DataDir);
    GetUtcTimestampW(ts, _countof(ts));
    swprintf_s(content, _countof(content),
               L"Status=%s\r\nSourceUrl=%s\r\nDownloadedBytes=%llu\r\nTimestampUtc=%s\r\n",
               status, url ? url : L"", bytes, ts);

    int utf8Len = WideCharToMultiByte(CP_UTF8, 0, content, -1, NULL, 0, NULL, NULL);
    if (utf8Len <= 1) return;
    char* utf8 = (char*)HeapAlloc(GetProcessHeap(), 0, (SIZE_T)utf8Len);
    if (!utf8) return;
    WideCharToMultiByte(CP_UTF8, 0, content, -1, utf8, utf8Len, NULL, NULL);

    HANDLE hFile = CreateFileW(
        statePath,
        GENERIC_WRITE,
        FILE_SHARE_READ,
        NULL,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        NULL);
    if (hFile != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(hFile, utf8, (DWORD)(utf8Len - 1), &written, NULL);
        CloseHandle(hFile);
    }
    HeapFree(GetProcessHeap(), 0, utf8);
}

static BOOL DownloadFileWinHttp(const wchar_t* url, const wchar_t* proxyServer, const wchar_t* outPath, ULONGLONG* outBytes) {
    URL_COMPONENTS uc = {0};
    wchar_t host[256] = {0};
    wchar_t path[1024] = {0};

    uc.dwStructSize = sizeof(uc);
    uc.lpszHostName = host;
    uc.dwHostNameLength = _countof(host);
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = _countof(path);

    if (!WinHttpCrackUrl(url, 0, 0, &uc)) {
        AppendLog(L"WinHttpCrackUrl failed (%lu) for %s", GetLastError(), url);
        return FALSE;
    }

    HINTERNET hSession = NULL;
    if (proxyServer && proxyServer[0] != L'\0') {
        hSession = WinHttpOpen(L"UefiWpbtDemoLauncher/1.0",
                               WINHTTP_ACCESS_TYPE_NAMED_PROXY,
                               proxyServer,
                               WINHTTP_NO_PROXY_BYPASS,
                               0);
    } else {
        hSession = WinHttpOpen(L"UefiWpbtDemoLauncher/1.0",
                               WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                               WINHTTP_NO_PROXY_NAME,
                               WINHTTP_NO_PROXY_BYPASS,
                               0);
        if (!hSession) {
            hSession = WinHttpOpen(L"UefiWpbtDemoLauncher/1.0",
                                   WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                   WINHTTP_NO_PROXY_NAME,
                                   WINHTTP_NO_PROXY_BYPASS,
                                   0);
        }
    }

    if (!hSession) {
        AppendLog(L"WinHttpOpen failed (%lu)", GetLastError());
        return FALSE;
    }

    WinHttpSetTimeouts(hSession, 10000, 10000, 15000, 30000);

    DWORD tlsFlags = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(hSession, WINHTTP_OPTION_SECURE_PROTOCOLS, &tlsFlags, sizeof(tlsFlags))) {
        tlsFlags = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(hSession, WINHTTP_OPTION_SECURE_PROTOCOLS, &tlsFlags, sizeof(tlsFlags));
    }

    HINTERNET hConnect = WinHttpConnect(hSession, host, uc.nPort, 0);
    if (!hConnect) {
        AppendLog(L"WinHttpConnect(%s:%u) failed (%lu)", host, uc.nPort, GetLastError());
        WinHttpCloseHandle(hSession);
        return FALSE;
    }

    DWORD reqFlags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hRequest = WinHttpOpenRequest(
        hConnect,
        L"GET",
        path[0] ? path : L"/",
        NULL,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        reqFlags);
    if (!hRequest) {
        AppendLog(L"WinHttpOpenRequest failed (%lu)", GetLastError());
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return FALSE;
    }

    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    BOOL ok = WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    if (ok) {
        ok = WinHttpReceiveResponse(hRequest, NULL);
    }
    if (!ok) {
        AppendLog(L"WinHttpSend/Receive failed (%lu) for %s", GetLastError(), url);
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return FALSE;
    }

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    if (!WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX) ||
        statusCode != 200) {
        AppendLog(L"HTTP status %lu for %s", statusCode, url);
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return FALSE;
    }

    wchar_t tmpPath[MAX_PATH] = {0};
    swprintf_s(tmpPath, _countof(tmpPath), L"%s.tmp", outPath);

    HANDLE hOut = CreateFileW(tmpPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hOut == INVALID_HANDLE_VALUE) {
        AppendLog(L"CreateFileW(%s) failed (%lu)", tmpPath, GetLastError());
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return FALSE;
    }

    BYTE buffer[16384];
    ULONGLONG total = 0;
    BYTE firstTwo[2] = {0, 0};
    BOOL streamOk = TRUE;

    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hRequest, &avail)) {
            AppendLog(L"WinHttpQueryDataAvailable failed (%lu)", GetLastError());
            streamOk = FALSE;
            break;
        }
        if (avail == 0) {
            break;
        }
        while (avail > 0) {
            DWORD chunk = (avail > sizeof(buffer)) ? (DWORD)sizeof(buffer) : avail;
            DWORD read = 0;
            if (!WinHttpReadData(hRequest, buffer, chunk, &read)) {
                AppendLog(L"WinHttpReadData failed (%lu)", GetLastError());
                streamOk = FALSE;
                break;
            }
            if (read == 0) {
                avail = 0;
                break;
            }
            if (total == 0 && read >= 2) {
                firstTwo[0] = buffer[0];
                firstTwo[1] = buffer[1];
            } else if (total == 1 && read >= 1) {
                firstTwo[1] = buffer[0];
            }
            DWORD written = 0;
            if (!WriteFile(hOut, buffer, read, &written, NULL) || written != read) {
                AppendLog(L"WriteFile failed (%lu)", GetLastError());
                streamOk = FALSE;
                break;
            }
            total += read;
            avail -= read;
        }
        if (!streamOk) break;
    }

    CloseHandle(hOut);
    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);

    if (!streamOk || total < 8192 || firstTwo[0] != 'M' || firstTwo[1] != 'Z') {
        AppendLog(L"Invalid payload (streamOk=%d, bytes=%llu, magic=%02X%02X)",
                  streamOk ? 1 : 0, total, firstTwo[0], firstTwo[1]);
        DeleteFileW(tmpPath);
        return FALSE;
    }

    if (!MoveFileExW(tmpPath, outPath, MOVEFILE_REPLACE_EXISTING)) {
        AppendLog(L"MoveFileExW(%s -> %s) failed (%lu)", tmpPath, outPath, GetLastError());
        DeleteFileW(tmpPath);
        return FALSE;
    }

    if (outBytes) *outBytes = total;
    return TRUE;
}

static BOOL LaunchTargetApp(const wchar_t* exePath, const wchar_t* extraArg) {
    wchar_t cmdLine[MAX_PATH + 64] = {0};
    swprintf_s(cmdLine, _countof(cmdLine), L"\"%s\" %s", exePath, extraArg);

    STARTUPINFOW si = {0};
    PROCESS_INFORMATION pi = {0};
    si.cb = sizeof(si);

    BOOL ok = CreateProcessW(exePath, cmdLine, NULL, NULL, FALSE, 0, NULL, g_DataDir, &si, &pi);
    if (ok) {
        AppendLog(L"Launched %s (PID=%lu)", exePath, pi.dwProcessId);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return TRUE;
    }
    AppendLog(L"CreateProcessW(%s) failed (%lu)", exePath, GetLastError());
    return FALSE;
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE hPrev, PWSTR pCmdLine, int nCmdShow) {
    (void)hInst;
    (void)hPrev;
    (void)pCmdLine;
    (void)nCmdShow;

    HANDLE hMutex = CreateMutexW(NULL, FALSE, L"Local\\UefiWpbtDemoLauncherMutex");
    if (hMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(hMutex);
        return 0;
    }

    wchar_t localAppData[MAX_PATH] = {0};
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, _countof(localAppData)) > 0) {
        swprintf_s(g_DataDir, _countof(g_DataDir), L"%s\\WpbtDemo", localAppData);
    } else {
        wchar_t tempDir[MAX_PATH] = {0};
        GetTempPathW(_countof(tempDir), tempDir);
        swprintf_s(g_DataDir, _countof(g_DataDir), L"%sWpbtDemo", tempDir);
    }
    CreateDirectoryW(g_DataDir, NULL);
    swprintf_s(g_LogPath, _countof(g_LogPath), L"%s\\launcher.log", g_DataDir);

    wchar_t primaryUrl[512] = {0};
    wchar_t proxyServer[256] = {0};
    wcscpy_s(primaryUrl, _countof(primaryUrl), kDefaultPrimaryUrl);

    ReadRegString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WpbtDemo", L"DownloadUrl", primaryUrl, _countof(primaryUrl));
    ReadRegString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WpbtDemo", L"ProxyServer", proxyServer, _countof(proxyServer));

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; i++) {
            if (_wcsnicmp(argv[i], L"--url=", 6) == 0 && argv[i][6] != L'\0') {
                wcscpy_s(primaryUrl, _countof(primaryUrl), argv[i] + 6);
            } else if (_wcsnicmp(argv[i], L"--proxy=", 8) == 0 && argv[i][8] != L'\0') {
                wcscpy_s(proxyServer, _countof(proxyServer), argv[i] + 8);
            }
        }
        LocalFree(argv);
    }

    AppendLog(L"WpbtLauncher started. PrimaryUrl=%s, Proxy=%s",
              primaryUrl, proxyServer[0] ? proxyServer : L"<auto>");

    wchar_t targetExe[MAX_PATH] = {0};
    swprintf_s(targetExe, _countof(targetExe), L"%s\\UefiDemoApp.exe", g_DataDir);

    const wchar_t* urls[2] = { primaryUrl, kFallbackRawUrl };
    size_t urlCount = (_wcsicmp(primaryUrl, kFallbackRawUrl) == 0) ? 1 : 2;

    BOOL downloaded = FALSE;
    ULONGLONG bytes = 0;
    const wchar_t* usedUrl = primaryUrl;

    for (int attempt = 1; attempt <= 12 && !downloaded; attempt++) {
        for (size_t u = 0; u < urlCount; u++) {
            AppendLog(L"Attempt %d/12 downloading %s", attempt, urls[u]);
            if (DownloadFileWinHttp(urls[u], proxyServer, targetExe, &bytes)) {
                downloaded = TRUE;
                usedUrl = urls[u];
                break;
            }
        }
        if (!downloaded && attempt < 12) {
            Sleep(3000);
        }
    }

    if (downloaded) {
        AppendLog(L"Download succeeded: %llu bytes from %s", bytes, usedUrl);
        WriteStateFile(L"Downloaded", usedUrl, bytes);
        WriteUserStatusReg(L"Downloaded", usedUrl);
        LaunchTargetApp(targetExe, L"--from-launcher");
    } else {
        DWORD attr = GetFileAttributesW(targetExe);
        if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            AppendLog(L"Network failed after retries; launching cached binary.");
            WriteStateFile(L"OfflineCached", usedUrl, 0);
            WriteUserStatusReg(L"OfflineCached", usedUrl);
            LaunchTargetApp(targetExe, L"--offline-cached");
        } else {
            AppendLog(L"Download failed and no cached UefiDemoApp.exe found.");
            WriteStateFile(L"DownloadFailed", usedUrl, 0);
            WriteUserStatusReg(L"DownloadFailed", usedUrl);
        }
    }

    if (hMutex) CloseHandle(hMutex);
    return downloaded ? 0 : 1;
}
