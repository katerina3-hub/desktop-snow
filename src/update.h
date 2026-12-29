// Автообновление из GitHub Releases.
//
// 1. Раз в несколько часов запускается короткий помощник (Snow.exe --check-update). Он читает version.txt
//    последнего выпуска, качает более новый Snow.exe, сверяет SHA-256 и кладёт рядом как Snow.new.exe.
//    Отдельный процесс нужен, чтобы сетевые библиотеки не занимали память основной программы.
// 2. Когда окно настроек закрыто, программа меняет файлы местами и запускает новую версию.
// 3. Если новая версия сразу падает, возвращается старая, а этот выпуск больше не предлагается.
#include <winhttp.h>
#include <bcrypt.h>

#ifndef SNOW_REPO
#define SNOW_REPO ""
#endif
#define WIDE2(x) L##x
#define WIDE(x) WIDE2(x)

static const bool HAS_REPO = sizeof(SNOW_REPO) > 1;     // локальная сборка не обновляется
static HANDLE g_updWake, g_worker, g_mutex;
enum { UPD_NONE = 0, UPD_ERROR = 1, UPD_READY = 10 };

static void baseUrl(wchar_t* out) {
#ifdef SNOW_TEST
    if (GetEnvironmentVariableW(L"SNOW_UPDATE_URL", out, 200)) return;
#endif
    lstrcpyW(out, L"https://github.com/" WIDE(SNOW_REPO) L"/releases");
}

// Snow.exe -> Snow.new.exe / Snow.old.exe
static void siblingPath(wchar_t* out, const wchar_t* tag) {
    lstrcpynW(out, g_exe, MAX_PATH - 10);
    wchar_t* dot = wcsrchr(out, L'.'); if (!dot) dot = out + lstrlenW(out);
    lstrcpyW(dot, tag);
}

static uint8_t* fetch(const wchar_t* url, DWORD maxSize, DWORD& size) {
    HMODULE m = LoadLibraryExW(L"winhttp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!m) return nullptr;
#define FN(n) auto p##n = (decltype(&n))(void*)GetProcAddress(m, #n)
    FN(WinHttpOpen); FN(WinHttpCrackUrl); FN(WinHttpConnect); FN(WinHttpOpenRequest); FN(WinHttpSendRequest);
    FN(WinHttpReceiveResponse); FN(WinHttpQueryHeaders); FN(WinHttpReadData); FN(WinHttpCloseHandle);
#undef FN
    wchar_t host[256], path[1024];
    URL_COMPONENTS u; memset(&u, 0, sizeof u);
    u.dwStructSize = sizeof u; u.lpszHostName = host; u.dwHostNameLength = 256; u.lpszUrlPath = path; u.dwUrlPathLength = 1024;
    if (!pWinHttpCrackUrl(url, 0, 0, &u)) return nullptr;
    uint8_t* buf = nullptr; size = 0;
    HINTERNET s = pWinHttpOpen(L"DesktopSnow-Updater", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    HINTERNET c = s ? pWinHttpConnect(s, host, u.nPort, 0) : nullptr;
    // переадресации GitHub обрабатываются сами, переход с https на http WinHTTP по умолчанию запрещает
    HINTERNET r = c ? pWinHttpOpenRequest(c, L"GET", path, nullptr, nullptr, nullptr, u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) : nullptr;
    DWORD code = 0, n = sizeof code;
    if (r && pWinHttpSendRequest(r, nullptr, 0, nullptr, 0, 0, 0) && pWinHttpReceiveResponse(r, nullptr)
        && pWinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &code, &n, nullptr) && code == 200) {
        buf = (uint8_t*)malloc(maxSize + 1);
        bool ok = false;
        while (buf && size <= maxSize) {
            DWORD got = 0;
            if (!pWinHttpReadData(r, buf + size, maxSize + 1 - size, &got)) break;
            if (!got) { ok = true; break; }
            size += got;
        }
        if (!ok) { free(buf); buf = nullptr; }
    }
    if (r) pWinHttpCloseHandle(r);
    if (c) pWinHttpCloseHandle(c);
    if (s) pWinHttpCloseHandle(s);
    return buf;
}

static bool sha256Matches(uint8_t* data, DWORD size, const char* hex) {
    HMODULE m = LoadLibraryExW(L"bcrypt.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto open = m ? (decltype(&BCryptOpenAlgorithmProvider))(void*)GetProcAddress(m, "BCryptOpenAlgorithmProvider") : nullptr;
    auto hash = m ? (decltype(&BCryptHash))(void*)GetProcAddress(m, "BCryptHash") : nullptr;
    BCRYPT_ALG_HANDLE alg; uint8_t d[32];
    if (!open || !hash || open(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) || hash(alg, nullptr, 0, data, size, d, 32)) return false;
    for (int i = 0; i < 64; i++) {
        int v = i & 1 ? d[i / 2] & 15 : d[i / 2] >> 4;
        if ((hex[i] | 32) != (v < 10 ? '0' + v : 'a' + v - 10)) return false;
    }
    return true;
}

// Тело процесса-помощника.
static int checkUpdate() {
    wchar_t base[260], url[400], path[MAX_PATH]; DWORD size;
    baseUrl(base);
    lstrcpyW(url, base); lstrcatW(url, L"/latest/download/version.txt");
    uint8_t* v = fetch(url, 4096, size);
    if (!v) return UPD_ERROR;
    v[size] = 0;
    char* hex; long build = strtol((char*)v, &hex, 10);            // «номер sha256»
    while (*hex == ' ') hex++;
    if (build <= 0 || strspn(hex, "0123456789abcdefABCDEF") != 64) return UPD_ERROR;
    if (build <= SNOW_BUILD || build <= (long)GetPrivateProfileIntW(L"snow", L"skip_build", 0, g_ini)) return UPD_NONE;

    wchar_t num[16]; wsprintfW(num, L"%d", (int)build);
    lstrcpyW(url, base); lstrcatW(url, L"/download/v1.0."); lstrcatW(url, num); lstrcatW(url, L"/Snow.exe");
    uint8_t* exe = fetch(url, 32 << 20, size);
    if (!exe || size < 1024 || exe[0] != 'M' || exe[1] != 'Z' || !sha256Matches(exe, size, hex)) return UPD_ERROR;
    siblingPath(path, L".new.exe");
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return UPD_ERROR;
    DWORD w = 0; bool ok = WriteFile(f, exe, size, &w, nullptr) && w == size;
    CloseHandle(f);
    if (!ok) { DeleteFileW(path); return UPD_ERROR; }
    WritePrivateProfileStringW(L"snow", L"pending_build", num, g_ini);
    return UPD_READY;
}

static HANDLE runSelf(const wchar_t* args) {
    wchar_t cmd[MAX_PATH + 64]; lstrcpyW(cmd, L"\""); lstrcatW(cmd, g_exe); lstrcatW(cmd, L"\" "); lstrcatW(cmd, args);
    STARTUPINFOW si; memset(&si, 0, sizeof si); si.cb = sizeof si; PROCESS_INFORMATION pi;
    if (!CreateProcessW(g_exe, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return nullptr;
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

static DWORD WINAPI updater(void*) {
#ifdef SNOW_TEST
    Sleep(2000);
#else
    Sleep(20000);                                                  // дать системе спокойно загрузиться
#endif
    wchar_t old[MAX_PATH]; siblingPath(old, L".old.exe"); DeleteFileW(old);
    for (;;) {
        DWORD code = UPD_NONE;
        if (g_autoupd) {
            code = UPD_ERROR;
            if (HANDLE p = runSelf(L"--check-update")) {
                if (WaitForSingleObject(p, 300000) == WAIT_TIMEOUT) TerminateProcess(p, UPD_ERROR);
                GetExitCodeProcess(p, &code); CloseHandle(p);
            }
            if (code == UPD_READY) { PostMessageW(g_main, WM_UPDATE, 0, 0); return 0; }
        }
        WaitForSingleObject(g_updWake, code == UPD_ERROR ? 15 * 60000 : 4 * 3600000);   // нет сети — попробовать скорее
    }
}

// Возвращает true, если пора завершаться: работу продолжит другая копия.
static bool applyUpdate() {
    wchar_t neu[MAX_PATH], old[MAX_PATH];
    siblingPath(neu, L".new.exe"); siblingPath(old, L".old.exe");
    save();
    DeleteFileW(old);
    if (!MoveFileW(g_exe, old)) return false;                      // запущенный exe переименовать можно, перезаписать нельзя
    if (!MoveFileW(neu, g_exe)) { MoveFileW(old, g_exe); return false; }
    g_quit = 1; SetEvent(g_wake); WaitForSingleObject(g_worker, 3000);
    trayIcon(NIM_DELETE);
    CloseHandle(g_mutex);
    HANDLE p = runSelf(L"--tray");
    DWORD code = 1;
    bool ok = p && WaitForSingleObject(p, 6000) == WAIT_TIMEOUT;
    if (p && !ok) ok = GetExitCodeProcess(p, &code) && code == 0;  // пользователь успел сам нажать «Выход»
    if (!ok) {                                                     // новая версия не запускается: откат
        wchar_t b[16]; wsprintfW(b, L"%d", (int)GetPrivateProfileIntW(L"snow", L"pending_build", 0, g_ini));
        WritePrivateProfileStringW(L"snow", L"skip_build", b, g_ini);
        DeleteFileW(g_exe);
        if (MoveFileW(old, g_exe)) runSelf(L"--tray");
    }
    return true;
}
