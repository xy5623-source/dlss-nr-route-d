// nrtray: tray launcher for hook.dll. Reads nrtray.ini next to the exe and starts
// nrhook.exe with the configured game and NR settings.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <commdlg.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>

#define WM_TRAY (WM_APP + 1)
#define ID_START 1001
#define ID_STOP  1002
#define ID_LOG   1003
#define ID_CONF  1004
#define ID_EXIT  1005
#define ID_PICK  1006
#define ID_MODEL 1007
#define ID_TRAYLOG 1008
#define ID_TRAY  2001

static char g_dir[MAX_PATH];
static char g_ini[MAX_PATH];
static char g_exe[MAX_PATH];
static char g_weights[MAX_PATH];
static char g_hook[MAX_PATH];
static char g_nrhook[MAX_PATH];
static char g_log[MAX_PATH];
static char g_scale[32], g_every[32], g_ui[32];
static char g_model[16] = "ht";      // "ht" or "small": NR_MODEL
static char g_weights_small[MAX_PATH];
static char g_tray_log[MAX_PATH];    // the tray's own log: what it loaded and what it launched
static FILE *g_tray;
static PROCESS_INFORMATION g_pi;
static int g_running;

static void trayf(const char *fmt, ...) {
    if (!g_tray) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(g_tray, "%02d:%02d:%02d ", t.wHour, t.wMinute, t.wSecond);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_tray, fmt, ap);
    va_end(ap);
    fprintf(g_tray, "\n");
    fflush(g_tray);
}

static void cfg_path(char *out, size_t n, const char *name) {
    snprintf(out, n, "%s\\%s", g_dir, name);
}

static void load_cfg(void) {
    GetPrivateProfileStringA("nr", "exe", "", g_exe, MAX_PATH, g_ini);
    GetPrivateProfileStringA("nr", "weights", "", g_weights, MAX_PATH, g_ini);
    GetPrivateProfileStringA("nr", "weights_small", "", g_weights_small, MAX_PATH, g_ini);
    GetPrivateProfileStringA("nr", "model", "ht", g_model, sizeof(g_model), g_ini);
    GetPrivateProfileStringA("nr", "scale", "0.4", g_scale, sizeof(g_scale), g_ini);
    GetPrivateProfileStringA("nr", "every", "1", g_every, sizeof(g_every), g_ini);
    GetPrivateProfileStringA("nr", "ui_mask", "1", g_ui, sizeof(g_ui), g_ini);
    GetPrivateProfileStringA("nr", "log", "nrtray.log", g_log, MAX_PATH, g_ini);
    if (g_log[0] && g_log[1] != ':') {
        char tmp[MAX_PATH];
        snprintf(tmp, sizeof(tmp), "%s\\%s", g_dir, g_log);
        strncpy_s(g_log, sizeof(g_log), tmp, _TRUNCATE);
    }
}

static void save_cfg(void) {
    WritePrivateProfileStringA("nr", "exe", g_exe, g_ini);
    WritePrivateProfileStringA("nr", "weights", g_weights, g_ini);
    WritePrivateProfileStringA("nr", "weights_small", g_weights_small, g_ini);
    WritePrivateProfileStringA("nr", "model", g_model, g_ini);
    WritePrivateProfileStringA("nr", "scale", g_scale, g_ini);
    WritePrivateProfileStringA("nr", "every", g_every, g_ini);
    WritePrivateProfileStringA("nr", "ui_mask", g_ui, g_ini);
}

static void start_game(void) {
    if (g_running) { MessageBoxA(NULL, "已经在运行。", "DLSS-NR", MB_OK | MB_ICONINFORMATION); return; }
    if (!g_exe[0]) { MessageBoxA(NULL, "请先在 nrtray.ini 里填 exe= 游戏路径。", "DLSS-NR", MB_OK | MB_ICONWARNING); return; }
    trayf("start: exe=%s", g_exe);
    trayf("  model=%s weights=%s", g_model, g_weights);
    trayf("  weights_small=%s scale=%s every=%s ui_mask=%s log=%s",
          g_weights_small, g_scale, g_every, g_ui, g_log);
    if (GetFileAttributesA(g_exe) == INVALID_FILE_ATTRIBUTES) {
        trayf("  target does not exist: %s (GetLastError %lu)", g_exe, GetLastError());
        MessageBoxA(NULL, "nrtray.ini 里的 exe= 指向的文件不存在。", "DLSS-NR", MB_OK | MB_ICONERROR);
        return;
    }
    if (GetFileAttributesA(g_weights) == INVALID_FILE_ATTRIBUTES)
        trayf("  weights does not exist: %s", g_weights);
    if (!_stricmp(g_model, "small") && g_weights_small[0] &&
        GetFileAttributesA(g_weights_small) == INVALID_FILE_ATTRIBUTES)
        trayf("  model=small but weights_small does not exist: %s", g_weights_small);
    SetEnvironmentVariableA("NR_WEIGHTS", g_weights);
    SetEnvironmentVariableA("NR_MODEL", g_model);
    if (g_weights_small[0]) SetEnvironmentVariableA("NR_WEIGHTS_SMALL", g_weights_small);
    SetEnvironmentVariableA("NR_SCALE", g_scale);
    SetEnvironmentVariableA("NR_EVERY", g_every);
    SetEnvironmentVariableA("NR_UI_MASK", g_ui);
    SetEnvironmentVariableA("NR_HOOK_LOG", g_log);
    char cmd[4096];
    snprintf(cmd, sizeof(cmd), "\"%s\" \"%s\" \"%s\"", g_nrhook, g_hook, g_exe);
    /* the injector says what it did on stdout, and a tray-launched process has no console:
     * hand it a file instead, so "injection failed" is readable after the fact */
    char nrhook_log[MAX_PATH];
    cfg_path(nrhook_log, sizeof(nrhook_log), "nrhook.out");
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE out = CreateFileA(nrhook_log, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                             CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    STARTUPINFOA si = { sizeof(si) };
    if (out != INVALID_HANDLE_VALUE) {
        si.dwFlags |= STARTF_USESTDHANDLES;
        si.hStdOutput = out;
        si.hStdError = out;
    } else {
        trayf("  cannot open %s (%lu); the injector output is lost", nrhook_log, GetLastError());
    }
    BOOL started = CreateProcessA(NULL, cmd, NULL, NULL, out != INVALID_HANDLE_VALUE, 0, NULL,
                                  g_dir, &si, &g_pi);
    DWORD err = GetLastError();
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    if (!started) {
        trayf("  CreateProcess failed: %lu  cmd=%s", err, cmd);
        char m[256]; snprintf(m, sizeof(m), "启动失败: %lu", err);
        MessageBoxA(NULL, m, "DLSS-NR", MB_OK | MB_ICONERROR);
        return;
    }
    trayf("  started nrhook pid=%lu cmd=%s", g_pi.dwProcessId, cmd);
    g_running = 1;
}

static void stop_game(void) {
    if (!g_running) return;
    TerminateProcess(g_pi.hProcess, 0);
    CloseHandle(g_pi.hProcess); CloseHandle(g_pi.hThread);
    g_running = 0;
}

static void pick_exe(void) {
    char file[MAX_PATH] = { 0 };
    OPENFILENAMEA ofn = { 0 };
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = "Games (*.exe)\0*.exe\0All files\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameA(&ofn)) {
        strncpy_s(g_exe, sizeof(g_exe), file, _TRUNCATE);
        save_cfg();
    }
}

static void tray_add(HWND hwnd) {
    NOTIFYICONDATAA nid = { 0 };
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = ID_TRAY;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_TRAY;
    nid.hIcon = LoadIconA(NULL, (LPCSTR)IDI_APPLICATION);
    strcpy_s(nid.szTip, sizeof(nid.szTip), "DLSS-NR (Intel)");
    /* the shell is the one that can say no -- a hidden icon or a refused one looks the same
     * from the outside, so both are written down */
    BOOL added = Shell_NotifyIconA(NIM_ADD, &nid);
    DWORD shell_error = added ? 0UL : GetLastError();
    trayf("tray icon add ok=%d err=%lu", added, shell_error);
    if (!added) {
        /* err 5 = the shell in this window station is not ours to add icons to (a service
         * session, for instance). Nobody gets a silent tray then: the file says so, and
         * StartGame.cmd is the way in. */
        char note[MAX_PATH];
        cfg_path(note, sizeof(note), "nrtray-error.txt");
        FILE *f = NULL;
        fopen_s(&f, note, "w");
        if (f) {
            fprintf(f,
                    "\u6258\u76d8\u56fe\u6807\u6ce8\u518c\u5931\u8d25 (Shell_NotifyIcon err=%lu)\u3002\n\n"
                    "\u5e38\u89c1\u539f\u56e0\uff1a\u8fdb\u7a0b\u4e0d\u5728\u4ea4\u4e92\u684c\u9762\uff08\u4f8b\u5982\u7531\u670d\u52a1/\u8ba1\u5212\u4efb\u52a1\u542f\u52a8\uff09\uff0c\u6216\u8005 Explorer \u6ca1\u5728\u8fd0\u884c\u3002\n"
                    "\u8fd9\u53ea\u5f71\u54cd\u6258\u76d8\u56fe\u6807\uff0c\u4e0d\u5f71\u54cd\u6ce8\u5165\u3002\u53cc\u51fb hook\\StartGame.cmd \u5c31\u80fd\u5e26 NR \u542f\u52a8\u6e38\u620f\uff1a\n"
                    "    StartGame.cmd         HT\uff0871 \u5757\uff09\n"
                    "    StartGame.cmd small   SMALL\uff0831 \u5757\uff09\n",
                    shell_error);
            fclose(f);
        }
    }
}

/* Windows 11 files a new tray icon under the overflow chevron; a balloon says where it went
 * and which model is armed, so a launch that does nothing is not silent */
static void tray_balloon(HWND hwnd, const char *text) {
    NOTIFYICONDATAA nid = { 0 };
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = ID_TRAY;
    nid.uFlags = NIF_INFO;
    strcpy_s(nid.szInfoTitle, sizeof(nid.szInfoTitle), "DLSS-NR");
    strncpy_s(nid.szInfo, sizeof(nid.szInfo), text, _TRUNCATE);
    nid.dwInfoFlags = NIIF_INFO;
    BOOL shown = Shell_NotifyIconA(NIM_MODIFY, &nid);
    trayf("balloon ok=%d err=%lu", shown, shown ? 0UL : GetLastError());
}

static void menu(HWND hwnd) {
    POINT pt; GetCursorPos(&pt);
    HMENU m = CreatePopupMenu();
    AppendMenuA(m, MF_STRING, ID_START, "启动游戏（注入 NR）");
    AppendMenuA(m, MF_STRING, ID_STOP, "停止");
    AppendMenuA(m, MF_SEPARATOR, 0, NULL);
    AppendMenuA(m, MF_STRING, ID_PICK, "选择游戏 exe...");
    AppendMenuA(m, MF_STRING | (_stricmp(g_model, "small") ? MF_UNCHECKED : MF_CHECKED),
                ID_MODEL, "小网络 SMALL（31 块，快 ~1.8x）");
    AppendMenuA(m, MF_STRING, ID_CONF, "打开配置 ini");
    AppendMenuA(m, MF_STRING, ID_LOG, "打开日志（hook）");
    AppendMenuA(m, MF_STRING, ID_TRAYLOG, "打开托盘日志");
    AppendMenuA(m, MF_SEPARATOR, 0, NULL);
    AppendMenuA(m, MF_STRING, ID_EXIT, "退出");
    SetForegroundWindow(hwnd);
    TrackPopupMenu(m, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
    DestroyMenu(m);
}

static LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_TRAY:
        if (LOWORD(lp) == WM_RBUTTONUP) menu(hwnd);
        if (LOWORD(lp) == WM_LBUTTONDBLCLK) start_game();
        break;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_START: start_game(); break;
        case ID_STOP: stop_game(); break;
        case ID_PICK: pick_exe(); break;
        case ID_MODEL:
            strcpy_s(g_model, sizeof(g_model), _stricmp(g_model, "small") ? "small" : "ht");
            save_cfg();
            trayf("model toggled to %s (next launch)", g_model);
            break;
        case ID_CONF: ShellExecuteA(NULL, "open", "notepad.exe", g_ini, NULL, SW_SHOW); break;
        case ID_LOG: ShellExecuteA(NULL, "open", g_log, NULL, NULL, SW_SHOW); break;
        case ID_TRAYLOG: ShellExecuteA(NULL, "open", g_tray_log, NULL, NULL, SW_SHOW); break;
        case ID_EXIT: stop_game(); DestroyWindow(hwnd); break;
        }
        break;
    case WM_DESTROY: PostQuitMessage(0); break;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

int main(int argc, char **argv) {
    GetModuleFileNameA(NULL, g_dir, MAX_PATH);
    char *slash = strrchr(g_dir, '\\'); if (slash) *slash = 0;
    cfg_path(g_ini, sizeof(g_ini), "nrtray.ini");
    cfg_path(g_hook, sizeof(g_hook), "hook.dll");
    cfg_path(g_nrhook, sizeof(g_nrhook), "nrhook.exe");
    load_cfg();
    if (!g_weights[0]) {
        const char *env_w = getenv("NR_WEIGHTS");
        if (env_w && env_w[0]) strncpy_s(g_weights, sizeof(g_weights), env_w, _TRUNCATE);
        else trayf("no weights yet: set weights= in nrtray.ini, or NR_WEIGHTS in the environment");
    }
    if (!g_log[0]) cfg_path(g_log, sizeof(g_log), "nrtray.log");
    cfg_path(g_tray_log, sizeof(g_tray_log), "nrtray-tray.log");
    fopen_s(&g_tray, g_tray_log, "a");
    trayf("---- nrtray up: ini=%s model=%s", g_ini, g_model);
    trayf("     exe=%s", g_exe);
    trayf("     weights=%s", g_weights);
    trayf("     weights_small=%s scale=%s every=%s ui_mask=%s", g_weights_small, g_scale, g_every, g_ui);

    WNDCLASSA wc = { 0 };
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "nrtray";
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowA("nrtray", "nrtray", 0, 0, 0, 0, 0, NULL, NULL, wc.hInstance, NULL);
    tray_add(hwnd);
    {
        char hint[256];
        snprintf(hint, sizeof(hint), "托盘图标在右下角（可能被折叠）；当前 model=%s。右键图标启动游戏。", g_model);
        tray_balloon(hwnd, hint);
    }
    if (argc > 1 && !_stricmp(argv[1], "--start")) start_game();

    MSG msg;
    while (GetMessageA(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return 0;
}
