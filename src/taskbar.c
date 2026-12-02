/*
 * 任务栏常驻性能小窗
 * ---------------------------------------------------------------
 * 贴靠任务栏通知区左侧：CPU / 内存 / 上行 / 下行。
 * 文字用灰阶蒙版做 alpha，背景完全透明，所以看起来像任务栏自带的一段文字。
 * 不联网、不读用户文件；只读注册表里的“任务栏浅色/深色”以决定文字颜色。
 */
#define UNICODE
#define _UNICODE
#define WINVER 0x0601
#define _WIN32_WINNT 0x0601

#include <windows.h>
#include <windowsx.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <iphlpapi.h>
#include <iptypes.h>
#include "taskbar.h"

#define TB_CLASS   L"FXTaskBarC"
#define TB_TITLE   L"任务栏性能"

enum {
    TB_ID_CPU = 7801, TB_ID_MEM = 7802, TB_ID_UP = 7803, TB_ID_DOWN = 7804,
    TB_ID_FREQ = 7810,            /* +0..5：0.5/1/2/3/5/10 秒 */
    TB_ID_TWOROW = 7830,
    TB_ID_OPEN = 7820, TB_ID_HIDE = 7821
};

typedef struct {
    HDC dc, mask;
    HBITMAP bm, mbm;
    HGDIOBJ oldBm, oldMbm;
    void* bits;
    unsigned char* pix;
    unsigned char* maskBits;
    int w, h, stride;
} TSurf;

static HWND  g_h;
static HINSTANCE g_hi;
static wchar_t g_root[MAX_PATH], g_ini[MAX_PATH];
static BOOL  g_enabled = TRUE;
static int   g_interval = 1000;
static int   g_showCpu = 1, g_showMem = 1, g_showUp = 1, g_showDown = 1;
static int   g_twoRow = 1;

static double g_cpu = 0.0, g_mem = 0.0, g_up = 0.0, g_down = 0.0;
static ULARGE_INTEGER g_lastIdle, g_lastKern, g_lastUser;
static BOOL  g_hasCpu = FALSE;
static ULONGLONG g_lastIn = 0, g_lastOut = 0;
static DWORD g_lastTick = 0;
static TSurf g_surf;
static BOOL  g_surfOk = FALSE;
static int   g_surfW = 0, g_surfH = 0;
static char  g_sig[256];

/* 把任务栏设为小窗的“拥有者”。Windows 保证 owned window 永远显示在
 * owner 之上，所以用户点任务栏、任务栏把自己抬高时，小窗不会再被压到
 * 下面，也不需要每次刷新都 SetWindowPos 抢 z 序（那会造成一闪）。 */
static void OwnTaskbar(void)
{
    HWND tray;
    if (!g_h) return;
    tray = FindWindowW(L"Shell_TrayWnd", NULL);
    if (tray) {
        SetWindowLongPtrW(g_h, GWLP_HWNDPARENT, (LONG_PTR)tray);
        SetWindowPos(g_h, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

/* ---------------- ini ---------------- */
static void IniPath(void)
{
    _snwprintf(g_ini, MAX_PATH, L"%s\\任务栏监控.ini", g_root);
}
static int IniGet(const wchar_t* k, int def)
{
    return (int)GetPrivateProfileIntW(L"traybar", k, def, g_ini);
}
static void IniSet(const wchar_t* k, int v)
{
    wchar_t buf[32];
    if (GetFileAttributesW(g_ini) == INVALID_FILE_ATTRIBUTES) {
        HANDLE h = CreateFileW(g_ini, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);   /* 先建文件，API 才能写入中文文件名 */
    }
    _snwprintf(buf, 32, L"%d", v);
    WritePrivateProfileStringW(L"traybar", k, buf, g_ini);
}
static void CfgLoad(void)
{
    g_enabled  = IniGet(L"enabled", 1) ? TRUE : FALSE;
    g_interval = IniGet(L"interval", 1000);
    g_showCpu  = IniGet(L"cpu", 1) ? 1 : 0;
    g_showMem  = IniGet(L"mem", 1) ? 1 : 0;
    g_showUp   = IniGet(L"up", 1) ? 1 : 0;
    g_showDown = IniGet(L"down", 1) ? 1 : 0;
    g_twoRow   = IniGet(L"tworow", 1) ? 1 : 0;
    if (g_interval < 500) g_interval = 500;
    if (g_interval > 10000) g_interval = 10000;
    if (!g_showCpu && !g_showMem && !g_showUp && !g_showDown) g_showCpu = 1;
}

/* ---------------- 采样 ---------------- */
static double CpuNow(void)
{
    FILETIME idle, kern, user;
    ULARGE_INTEGER i, k, u;
    double busy, total;
    if (!GetSystemTimes(&idle, &kern, &user)) return g_cpu;
    i.LowPart = idle.dwLowDateTime; i.HighPart = idle.dwHighDateTime;
    k.LowPart = kern.dwLowDateTime; k.HighPart = kern.dwHighDateTime;
    u.LowPart = user.dwLowDateTime; u.HighPart = user.dwHighDateTime;
    if (!g_hasCpu) {
        g_lastIdle = i; g_lastKern = k; g_lastUser = u; g_hasCpu = TRUE;
        return 0.0;
    }
    busy = (double)((k.QuadPart - g_lastKern.QuadPart) + (u.QuadPart - g_lastUser.QuadPart)
                    - (i.QuadPart - g_lastIdle.QuadPart));
    total = (double)((k.QuadPart - g_lastKern.QuadPart) + (u.QuadPart - g_lastUser.QuadPart));
    g_lastIdle = i; g_lastKern = k; g_lastUser = u;
    if (total <= 0) return g_cpu;
    if (busy < 0) busy = 0;
    return busy * 100.0 / total;
}
static double MemNow(void)
{
    MEMORYSTATUSEX ms;
    ms.dwLength = sizeof(ms);
    if (!GlobalMemoryStatusEx(&ms)) return g_mem;
    return (double)ms.dwMemoryLoad;
}
static void NetNow(double* down, double* up)
{
    PMIB_IFTABLE tab = NULL;
    DWORD size = 0;
    ULONGLONG in = 0, out = 0;
    DWORD now = GetTickCount();
    DWORD elapsed;

    if (GetIfTable(NULL, &size, FALSE) == ERROR_INSUFFICIENT_BUFFER) {
        tab = (PMIB_IFTABLE)malloc(size);
        if (tab && GetIfTable(tab, &size, FALSE) == NO_ERROR) {
            DWORD i;
            for (i = 0; i < tab->dwNumEntries; i++) {
                MIB_IFROW* r = &tab->table[i];
                if (r->dwType == 24) continue;      /* 24 = software loopback */
                in += r->dwInOctets;
                out += r->dwOutOctets;
            }
        }
    }
    free(tab);

    elapsed = now - g_lastTick;
    if (elapsed < 200 || g_lastTick == 0) { g_lastIn = in; g_lastOut = out; g_lastTick = now; return; }
    *down = in >= g_lastIn ? (double)(in - g_lastIn) * 1000.0 / elapsed : 0.0;
    *up   = out >= g_lastOut ? (double)(out - g_lastOut) * 1000.0 / elapsed : 0.0;
    g_lastIn = in; g_lastOut = out; g_lastTick = now;
}

/* ---------------- 表面 ---------------- */
static int SurfInit(TSurf* s, int w, int h)
{
    BITMAPINFO bi;
    void* bits = NULL;
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    ZeroMemory(s, sizeof(*s));
    s->w = w; s->h = h; s->stride = w * 4;
    s->dc = CreateCompatibleDC(NULL);
    s->bm = CreateDIBSection(s->dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    s->pix = (unsigned char*)bits;
    if (s->bm) s->oldBm = SelectObject(s->dc, s->bm);
    s->mask = CreateCompatibleDC(NULL);
    s->mbm = CreateDIBSection(s->mask, &bi, DIB_RGB_COLORS, (void**)&s->maskBits, NULL, 0);
    if (s->mbm) s->oldMbm = SelectObject(s->mask, s->mbm);
    return s->pix != NULL && s->maskBits != NULL;
}
static void SurfFree(TSurf* s)
{
    if (s->bm) { SelectObject(s->dc, s->oldBm); DeleteObject(s->bm); s->bm = NULL; }
    if (s->dc) { DeleteDC(s->dc); s->dc = NULL; }
    if (s->mbm) { SelectObject(s->mask, s->oldMbm); DeleteObject(s->mbm); s->mbm = NULL; }
    if (s->mask) { DeleteDC(s->mask); s->mask = NULL; }
    s->pix = NULL; s->maskBits = NULL;
}
static void Blend(TSurf* s, int x, int y, unsigned int argb)
{
    unsigned int sa = (argb >> 24) & 0xFF;
    unsigned char* p;
    if (x < 0 || y < 0 || x >= s->w || y >= s->h || !sa) return;
    p = s->pix + (size_t)y * s->stride + x * 4;
    if (sa >= 255) {
        p[0] = (unsigned char)(argb & 0xFF);
        p[1] = (unsigned char)((argb >> 8) & 0xFF);
        p[2] = (unsigned char)((argb >> 16) & 0xFF);
        p[3] = 255;
        return;
    }
    {
        int da = p[3], a = (int)sa;
        int outA = a + da * (255 - a) / 255;
        int sr = (argb >> 16) & 0xFF, sg = (argb >> 8) & 0xFF, sb = argb & 0xFF;
        p[2] = (unsigned char)((sr * a + p[2] * da * (255 - a) / 255) / (outA ? outA : 1));
        p[1] = (unsigned char)((sg * a + p[1] * da * (255 - a) / 255) / (outA ? outA : 1));
        p[0] = (unsigned char)((sb * a + p[0] * da * (255 - a) / 255) / (outA ? outA : 1));
        p[3] = (unsigned char)outA;
    }
}
static const wchar_t* TaskbarFace(void)
{
    static wchar_t face[LF_FACESIZE];
    if (face[0]) return face;

    /* TrafficMonitor 中文默认字体是微软雅黑 9pt 常规；
     * 系统没有雅黑时退回 Segoe UI。 */
    {
        HDC dc = CreateCompatibleDC(NULL);
        HFONT f = CreateFontW(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei");
        wchar_t got[LF_FACESIZE] = L"";
        HFONT old = (HFONT)SelectObject(dc, f);
        GetTextFaceW(dc, LF_FACESIZE, got);
        SelectObject(dc, old);
        DeleteObject(f);
        DeleteDC(dc);
        if (!_wcsicmp(got, L"Microsoft YaHei") || !_wcsicmp(got, L"微软雅黑"))
            wcscpy(face, L"Microsoft YaHei");
        else
            wcscpy(face, L"Segoe UI");
    }
    return face;
}
static HFONT MakeFont(int px)
{
    LOGFONTW lf;
    ZeroMemory(&lf, sizeof(lf));
    lf.lfHeight = -px;
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    /* 和 TrafficMonitor 一样走系统默认字体质量：在黑色不透明底上
     * 让 GDI 使用 ClearType，再把像素覆盖率取出来做 alpha。 */
    lf.lfQuality = DEFAULT_QUALITY;
    wcscpy(lf.lfFaceName, TaskbarFace());
    return CreateFontIndirectW(&lf);
}
static int TextWidth(HFONT f, const wchar_t* s)
{
    SIZE sz;
    HDC dc = CreateCompatibleDC(NULL);
    HFONT old = (HFONT)SelectObject(dc, f);
    GetTextExtentPoint32W(dc, s, (int)wcslen(s), &sz);
    SelectObject(dc, old);
    DeleteDC(dc);
    return sz.cx;
}
static int TextHeight(HFONT f)
{
    SIZE sz;
    HDC dc = CreateCompatibleDC(NULL);
    HFONT old = (HFONT)SelectObject(dc, f);
    GetTextExtentPoint32W(dc, L"国A", 2, &sz);
    SelectObject(dc, old);
    DeleteDC(dc);
    return sz.cy;
}
/* 2 倍超采样文字：先按 2x 画进临时 DIB，再 2x2 平均成 alpha，边缘比直接 1x 平滑 */
static HDC g_aaDC = NULL;
static HBITMAP g_aaBM = NULL;
static void* g_aaBits = NULL;
static int g_aaW = 0, g_aaH = 0, g_aaStride = 0;

static void AAFree(void)
{
    if (g_aaBM) { DeleteObject(g_aaBM); g_aaBM = NULL; }
    if (g_aaDC) { DeleteDC(g_aaDC); g_aaDC = NULL; }
    g_aaBits = NULL; g_aaW = g_aaH = g_aaStride = 0;
}
static BOOL AAEnsure(int w, int h)
{
    BITMAPINFO bi;
    if (g_aaDC && w <= g_aaW && h <= g_aaH) return TRUE;
    AAFree();
    if (w < 64) w = 64;
    if (h < 32) h = 32;
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    g_aaDC = CreateCompatibleDC(NULL);
    g_aaBM = CreateDIBSection(g_aaDC, &bi, DIB_RGB_COLORS, &g_aaBits, NULL, 0);
    if (!g_aaBM) { AAFree(); return FALSE; }
    SelectObject(g_aaDC, g_aaBM);
    g_aaW = w; g_aaH = h; g_aaStride = w * 4;
    return TRUE;
}
static HFONT ScaleFont(HFONT f, int scale)
{
    LOGFONTW lf;
    if (!GetObjectW(f, sizeof(lf), &lf)) return NULL;
    lf.lfHeight *= scale;
    lf.lfWidth *= scale;
    lf.lfQuality = DEFAULT_QUALITY;
    return CreateFontIndirectW(&lf);
}
static int RunWidth(HFONT f, const wchar_t* str)
{
    HFONT f2 = ScaleFont(f, 2);
    int w2;
    if (!f2) return TextWidth(f, str);
    w2 = TextWidth(f2, str);
    DeleteObject(f2);
    return (w2 + 1) / 2;
}
static int DrawRun(TSurf* s, int x, int y, HFONT f, COLORREF col, const wchar_t* str)
{
    int tw2, th2, tw, th, i, j, sy, sx;
    unsigned int rgb;
    HFONT f2, old;
    unsigned char* bits;

    if (!str || !*str) return 0;
    f2 = ScaleFont(f, 2);
    if (!f2) return 0;
    tw2 = TextWidth(f2, str);
    th2 = TextHeight(f2);
    if (tw2 <= 0 || th2 <= 0) { DeleteObject(f2); return 0; }
    tw = (tw2 + 1) / 2;
    th = (th2 + 1) / 2;
    if (!AAEnsure(tw2 + 8, th2 + 8)) { DeleteObject(f2); return 0; }

    PatBlt(g_aaDC, 0, 0, tw2 + 8, th2 + 8, BLACKNESS);
    old = (HFONT)SelectObject(g_aaDC, f2);
    SetBkMode(g_aaDC, OPAQUE);
    SetBkColor(g_aaDC, RGB(0, 0, 0));
    SetTextColor(g_aaDC, RGB(255, 255, 255));
    TextOutW(g_aaDC, 4, 4, str, (int)wcslen(str));
    SelectObject(g_aaDC, old);
    DeleteObject(f2);

    bits = (unsigned char*)g_aaBits;
    rgb = ((unsigned)GetRValue(col) << 16) | ((unsigned)GetGValue(col) << 8) | GetBValue(col);
    for (j = 0; j < th; j++) {
        int yy = y + j;
        if (yy < 0 || yy >= s->h) continue;
        for (i = 0; i < tw; i++) {
            int xx = x + i, a = 0;
            if (xx < 0 || xx >= s->w) continue;
            /* 2x2 区域采样：2 倍字号的覆盖率平均回 1 倍。 */
            for (sy = 0; sy < 2; sy++) {
                unsigned char* row = bits + (size_t)(4 + j * 2 + sy) * g_aaStride;
                for (sx = 0; sx < 2; sx++) {
                    unsigned char* p = row + (size_t)(4 + i * 2 + sx) * 4;
                    a += ((int)p[0] + (int)p[1] + (int)p[2]) / 3;
                }
            }
            a /= 4;
            /* 2x 采样把笔画边缘抹平后，用一条轻对比曲线把中间灰阶压深，
             * 保住实心笔画，避免整行字发灰；>=240 直接落成实心。 */
            if (a >= 240) a = 255;
            else if (a > 0) a += (a * (255 - a) + 255) / 510;
            if (!a) continue;
            Blend(s, xx, yy, ((unsigned)a << 24) | rgb);
        }
    }
    return tw;
}
static int SlotWidth(HFONT f, const wchar_t* label, const wchar_t* v1, const wchar_t* v2)
{
    int vw = RunWidth(f, v1);
    int w2 = RunWidth(f, v2);
    if (w2 > vw) vw = w2;
    return RunWidth(f, label) + 6 + vw;
}
static void DrawSlot(TSurf* s, int x, int w, int y, HFONT f,
                     COLORREF lcol, COLORREF vcol,
                     const wchar_t* label, const wchar_t* val)
{
    int lw = RunWidth(f, label);
    int vw = RunWidth(f, val);
    if (lw) DrawRun(s, x, y, f, lcol, label);
    DrawRun(s, x + w - vw, y, f, vcol, val);
}
static void FmtRate(wchar_t* out, int cch, double v)
{
    if (v >= 1048576.0) _snwprintf(out, cch, L"%.1fM/s", v / 1048576.0);
    else if (v >= 1024.0) _snwprintf(out, cch, L"%.0fK/s", v / 1024.0);
    else _snwprintf(out, cch, L"%.0fB/s", v);
}

/* ---------------- 主题 ---------------- */
static BOOL SystemLight(void)
{
    DWORD v = 0, cb = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"SystemUsesLightTheme", RRF_RT_REG_DWORD, NULL, &v, &cb) == ERROR_SUCCESS)
        return v ? TRUE : FALSE;
    return FALSE;
}

/* ---------------- 位置 ---------------- */
typedef struct { int x, y, w, h; BOOL ok; } TBRect;

static BOOL TaskbarRect(RECT* tr)
{
    HWND tray = FindWindowW(L"Shell_TrayWnd", NULL);
    if (!tray || !IsWindowVisible(tray)) return FALSE;
    if (!GetWindowRect(tray, tr)) return FALSE;
    if (tr->bottom - tr->top < 8 || tr->right - tr->left < 8) return FALSE;
    return TRUE;
}
static BOOL FullscreenForeground(void)
{
    HWND fg = GetForegroundWindow();
    RECT r;
    MONITORINFO mi;
    wchar_t cls[64];
    if (!fg || fg == g_h) return FALSE;
    GetClassNameW(fg, cls, 64);
    if (!wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW")) return FALSE;
    /* 有标题栏的普通窗口（包括普通最大化、无边框但保留标题栏的浏览器）
     * 即使窗口矩形铺满显示器，也不是全屏应用，不能因此隐藏小窗。 */
    if (GetWindowLongW(fg, GWL_STYLE) & WS_CAPTION) return FALSE;
    /* 最大化窗口的 rect 常常也铺满整个显示器，但它不是全屏，不能因此隐藏小窗 */
    if (IsZoomed(fg)) return FALSE;
    if (!GetWindowRect(fg, &r)) return FALSE;
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST), &mi)) return FALSE;
    return r.left <= mi.rcMonitor.left && r.top <= mi.rcMonitor.top &&
           r.right >= mi.rcMonitor.right && r.bottom >= mi.rcMonitor.bottom;
}

static TBRect PlaceFor(int w, int h)
{
    TBRect o;
    RECT tr, nr;
    HWND tray, notify;
    int tw, th;
    ZeroMemory(&o, sizeof(o));
    tray = FindWindowW(L"Shell_TrayWnd", NULL);
    if (!tray) return o;
    if (!GetWindowRect(tray, &tr)) return o;
    tw = tr.right - tr.left;
    th = tr.bottom - tr.top;
    if (th < 8 || tw < 8) return o;

    notify = FindWindowExW(tray, NULL, L"TrayNotifyWnd", NULL);
    if (!notify || !GetWindowRect(notify, &nr)) { nr = tr; nr.left = tr.right - 220; }

    if (tw >= th) {                     /* 横任务栏：贴在通知区左边 */
        o.x = nr.left - w - 6;
        o.y = tr.top + (th - h) / 2;
        if (o.x < tr.left + 2) o.x = tr.left + 2;
        if (o.x + w > tr.right) o.x = tr.right - w;
    } else {                            /* 竖任务栏：贴在通知区上边 */
        o.x = tr.left + (tw - w) / 2;
        o.y = nr.top - h - 6;
        if (o.y < tr.top + 2) o.y = tr.top + 2;
        if (o.y + h > tr.bottom) o.y = tr.bottom - h;
    }
    o.w = w; o.h = h; o.ok = TRUE;
    return o;
}
static BOOL ShouldShow(void)
{
    RECT tr;
    if (!g_enabled || !g_h) return FALSE;
    if (!TaskbarRect(&tr)) return FALSE;
    if (FullscreenForeground()) return FALSE;
    return TRUE;
}

/* ---------------- 绘制 ---------------- */
static void Render(void)
{
    wchar_t cpuV[32] = L"", memV[32] = L"", upV[32] = L"", downV[32] = L"";
    COLORREF cText;
    HDC screen;
    HFONT f;
    int fontPx, th, totalW, h, i, x, y;
    int wCpu = 0, wMem = 0, wUp = 0, wDown = 0, col1 = 0, col2 = 0;
    const int pad = 5, padR = 6, gap = 10;
    BOOL light = SystemLight();
    BOOL topUsed, botUsed, two, leftUsed, rightUsed;
    char sig[256];
    TBRect pos;
    TSurf* s = &g_surf;

    {
        typedef UINT (WINAPI* PFN_GetDpiForWindow)(HWND);
        HDC dc = GetDC(NULL);
        int dpi = GetDeviceCaps(dc, LOGPIXELSY);
        ReleaseDC(NULL, dc);
        if (dpi < 72 || dpi > 480) {          /* 个别会话/远程桌面会给出异常 DPI */
            PFN_GetDpiForWindow fn = NULL;
            FARPROC raw = GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
            if (raw) memcpy(&fn, &raw, sizeof(raw));
            if (fn && g_h) dpi = (int)fn(g_h);
        }
        if (dpi < 72 || dpi > 480) dpi = 96;
        fontPx = MulDiv(9, dpi, 72);
        if (fontPx < 12) fontPx = 12;
        if (fontPx > 30) fontPx = 30;
    }

    if (light) {
        cText = RGB(0, 0, 0);      /* 浅色任务栏：与时钟同样的近黑文字 */
    } else {
        cText = RGB(255, 255, 255);/* 深色任务栏：与时钟同样的近白文字 */
    }

    if (g_showCpu) _snwprintf(cpuV, 32, L"%.0f%%", g_cpu);
    if (g_showMem) _snwprintf(memV, 32, L"%.0f%%", g_mem);
    if (g_showUp) FmtRate(upV, 32, g_up);
    if (g_showDown) FmtRate(downV, 32, g_down);

    f = MakeFont(fontPx);
    if (!f) f = MakeFont(12);
    th = f ? TextHeight(f) : 0;
    if (th < 8) {                         /* 字体创建失败或度量异常时退回 9pt 基准 */
        if (f) DeleteObject(f);
        fontPx = 12;
        f = MakeFont(fontPx);
        th = f ? TextHeight(f) : 0;
    }
    if (!f || th < 8) return;
    /* 每个格子按“标签 + 最宽数值”预留固定宽度，数值或单位变化时整条不会伸缩 */
    if (g_showCpu)  wCpu  = SlotWidth(f, L"CPU",  L"100%", L"100%");
    if (g_showMem)  wMem  = SlotWidth(f, L"内存", L"100%", L"100%");
    if (g_showUp)   wUp   = SlotWidth(f, L"↑", L"1023K/s", L"99.9M/s");
    if (g_showDown) wDown = SlotWidth(f, L"↓", L"1023K/s", L"99.9M/s");

    topUsed = g_showCpu || g_showMem;
    botUsed = g_showUp || g_showDown;
    {
        RECT tr;
        int tbH = TaskbarRect(&tr) ? (tr.bottom - tr.top) : 0;
        /* 任务栏只有 40px 高时放不下两行，自动退回单行 */
        two = g_twoRow && topUsed && botUsed && (tbH == 0 || th * 2 + 8 <= tbH - 2);
    }
    leftUsed = g_showCpu || g_showMem;
    rightUsed = g_showUp || g_showDown;

    if (two) {
        if (g_showCpu && wCpu > col1) col1 = wCpu;
        if (g_showMem && wMem > col1) col1 = wMem;
        if (g_showUp && wUp > col2) col2 = wUp;
        if (g_showDown && wDown > col2) col2 = wDown;
        totalW = pad + col1 + (leftUsed && rightUsed ? gap : 0) + (rightUsed ? col2 : 0) + padR;
        h = th * 2 + 2 + 6;
    } else {
        totalW = pad;
        if (g_showCpu)  totalW += wCpu + gap;
        if (g_showMem)  totalW += wMem + gap;
        if (g_showUp)   totalW += wUp + gap;
        if (g_showDown) totalW += wDown + gap;
        totalW -= gap;
        totalW += padR;
        h = th + 6;
    }
    if (totalW < 20) { DeleteObject(f); return; }

    pos = PlaceFor(totalW, h);
    if (!pos.ok) { DeleteObject(f); ShowWindow(g_h, SW_HIDE); g_sig[0] = 0; return; }

    /* 内容、位置、主题、布局都没变就不重画 */
    _snprintf(sig, sizeof(sig), "%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d",
              light, pos.x, pos.y, pos.w, pos.h, two,
              (int)g_cpu, (int)g_mem, (int)(g_up / 1024), (int)(g_down / 1024),
              g_showCpu, g_showMem, g_showUp, g_showDown);
    if (IsWindowVisible(g_h) && strcmp(sig, g_sig) == 0) { DeleteObject(f); return; }

    if (g_surfOk && (g_surfW != pos.w || g_surfH != pos.h)) { SurfFree(s); g_surfOk = FALSE; }
    if (!g_surfOk) {
        if (!SurfInit(s, pos.w, pos.h)) { DeleteObject(f); return; }
        g_surfOk = TRUE; g_surfW = pos.w; g_surfH = pos.h;
    }
    memset(s->pix, 0, (size_t)s->stride * s->h);

    if (two) {
        int xL = pad;
        int xR = (leftUsed && rightUsed) ? pad + col1 + gap : pad;
        int y1 = 3, y2 = 3 + th + 2;
        if (g_showCpu)  DrawSlot(s, xL, col1, y1, f, cText, cText, L"CPU", cpuV);
        if (g_showMem)  DrawSlot(s, xL, col1, y2, f, cText, cText, L"内存", memV);
        if (g_showUp)   DrawSlot(s, xR, col2, y1, f, cText, cText, L"↑", upV);
        if (g_showDown) DrawSlot(s, xR, col2, y2, f, cText, cText, L"↓", downV);
    } else {
        x = pad; y = 3;
        if (g_showCpu)  { DrawSlot(s, x, wCpu, y, f, cText, cText, L"CPU", cpuV);  x += wCpu + gap; }
        if (g_showMem)  { DrawSlot(s, x, wMem, y, f, cText, cText, L"内存", memV); x += wMem + gap; }
        if (g_showUp)   { DrawSlot(s, x, wUp, y, f, cText, cText, L"↑", upV);       x += wUp + gap; }
        if (g_showDown) { DrawSlot(s, x, wDown, y, f, cText, cText, L"↓", downV); }
    }
    DeleteObject(f);

    /* 预乘 alpha */
    for (i = 0; i < s->h; i++) {
        unsigned char* p = s->pix + (size_t)i * s->stride;
        int k;
        for (k = 0; k < s->w; k++, p += 4) {
            unsigned int a = p[3];
            if (a == 255) continue;
            if (a == 0) { p[0] = p[1] = p[2] = 0; continue; }
            p[0] = (unsigned char)(p[0] * a / 255);
            p[1] = (unsigned char)(p[1] * a / 255);
            p[2] = (unsigned char)(p[2] * a / 255);
        }
    }

    screen = GetDC(NULL);
    {
        SIZE sz = { pos.w, pos.h };
        POINT pt = { pos.x, pos.y };
        POINT src = { 0, 0 };
        BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        if (!UpdateLayeredWindow(g_h, screen, &pt, &sz, s->dc, &src, 0, &bf, ULW_ALPHA)) {
            /* 分层窗口更新失败时至少把窗口尺寸摆正，下一轮会重画 */
            SetWindowPos(g_h, NULL, pos.x, pos.y, pos.w, pos.h,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        }
    }
    ReleaseDC(NULL, screen);

    strcpy(g_sig, sig);
}

/* ---------------- 菜单 ---------------- */
static void Popup(void)
{
    HMENU m = CreatePopupMenu();
    HMENU f = CreatePopupMenu();
    HMENU d = CreatePopupMenu();
    static const wchar_t* names[6] = { L"每 0.5 秒", L"每 1 秒", L"每 2 秒", L"每 3 秒", L"每 5 秒", L"每 10 秒" };
    static const int kFreq[6] = { 500, 1000, 2000, 3000, 5000, 10000 };
    POINT pt;
    int cmd, i;

    if (!m) return;
    AppendMenuW(m, MF_STRING, TB_ID_OPEN, L"打开性能监视器");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    for (i = 0; i < 6; i++)
        AppendMenuW(f, MF_STRING | (g_interval == kFreq[i] ? MF_CHECKED : 0), TB_ID_FREQ + i, names[i]);
    AppendMenuW(m, MF_POPUP, (UINT_PTR)f, L"刷新频率");
    AppendMenuW(d, MF_STRING | (g_showCpu ? MF_CHECKED : 0), TB_ID_CPU, L"CPU");
    AppendMenuW(d, MF_STRING | (g_showMem ? MF_CHECKED : 0), TB_ID_MEM, L"内存");
    AppendMenuW(d, MF_STRING | (g_showUp ? MF_CHECKED : 0), TB_ID_UP, L"上行速度");
    AppendMenuW(d, MF_STRING | (g_showDown ? MF_CHECKED : 0), TB_ID_DOWN, L"下行速度");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)d, L"显示项目");
    AppendMenuW(m, MF_STRING | (g_twoRow ? MF_CHECKED : 0), TB_ID_TWOROW, L"双行显示");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, TB_ID_HIDE, L"隐藏任务栏小窗");

    GetCursorPos(&pt);
    SetForegroundWindow(g_h);
    cmd = (int)TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN,
                              pt.x, pt.y, 0, g_h, NULL);
    DestroyMenu(m);

    if (cmd >= TB_ID_FREQ && cmd <= TB_ID_FREQ + 5) {
        g_interval = kFreq[cmd - TB_ID_FREQ];
        IniSet(L"interval", g_interval);
        KillTimer(g_h, 1);
        SetTimer(g_h, 1, (UINT)g_interval, NULL);
    } else if (cmd == TB_ID_CPU) { g_showCpu = !g_showCpu; if (!g_showCpu && !g_showMem && !g_showUp && !g_showDown) g_showCpu = 1; IniSet(L"cpu", g_showCpu); }
    else if (cmd == TB_ID_MEM) { g_showMem = !g_showMem; if (!g_showCpu && !g_showMem && !g_showUp && !g_showDown) g_showMem = 1; IniSet(L"mem", g_showMem); }
    else if (cmd == TB_ID_UP) { g_showUp = !g_showUp; if (!g_showCpu && !g_showMem && !g_showUp && !g_showDown) g_showUp = 1; IniSet(L"up", g_showUp); }
    else if (cmd == TB_ID_DOWN) { g_showDown = !g_showDown; if (!g_showCpu && !g_showMem && !g_showUp && !g_showDown) g_showDown = 1; IniSet(L"down", g_showDown); }
    else if (cmd == TB_ID_TWOROW) { g_twoRow = !g_twoRow; IniSet(L"tworow", g_twoRow); }
    else if (cmd == TB_ID_OPEN) {
        HWND host = FindWindowW(L"FXSuiteMainC", NULL);
        if (host) PostMessageW(host, WM_COMMAND, 1001, 0);
    } else if (cmd == TB_ID_HIDE) {
        TBSetEnabled(FALSE);
        return;
    }
    Render();
}

/* ---------------- 窗口过程 ---------------- */
static LRESULT CALLBACK TBProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_TIMER:
        if (wp == 1) {
            if (!g_enabled) return 0;
            g_cpu = CpuNow();
            g_mem = MemNow();
            NetNow(&g_down, &g_up);
            if (!ShouldShow()) { ShowWindow(h, SW_HIDE); return 0; }
            Render();
            if (!IsWindowVisible(h)) ShowWindow(h, SW_SHOWNOACTIVATE);
            /* 分辨率/任务栏切换后，渲染可能因缓存跳过；这里做一次位置兜底 */
            {
                RECT rr;
                TBRect p;
                if (GetWindowRect(h, &rr)) {
                    p = PlaceFor(rr.right - rr.left, rr.bottom - rr.top);
                    if (p.ok && (rr.left != p.x || rr.top != p.y))
                        SetWindowPos(h, NULL, p.x, p.y, 0, 0,
                                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                }
            }
        }
        return 0;
    case WM_RBUTTONUP:
        Popup();
        return 0;
    case WM_LBUTTONUP:
        Popup();
        return 0;
    case WM_COMMAND:
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE:
        g_sig[0] = 0;
        if (g_enabled) {
            KillTimer(h, 1);
            SetTimer(h, 1, (UINT)g_interval, NULL);
        }
        Render();
        return 0;
    case WM_DESTROY:
        g_h = NULL;
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

/* ---------------- 对外 ---------------- */
BOOL TBIsEnabled(void) { return g_enabled; }

void TBSetEnabled(BOOL on)
{
    g_enabled = on ? TRUE : FALSE;
    IniSet(L"enabled", g_enabled);
    if (!g_h) return;
    if (g_enabled) {
        KillTimer(g_h, 1);
        SetTimer(g_h, 1, (UINT)g_interval, NULL);
        g_hasCpu = FALSE;
        g_lastTick = 0;
        g_sig[0] = 0;
        g_cpu = CpuNow();
        g_mem = MemNow();
        NetNow(&g_down, &g_up);
        Render();
        if (!IsWindowVisible(g_h)) ShowWindow(g_h, SW_SHOWNOACTIVATE);
    } else {
        KillTimer(g_h, 1);
        ShowWindow(g_h, SW_HIDE);
    }
}

static void TBMakeWindow(void)
{
    WNDCLASSEXW wc;

    if (g_h && IsWindow(g_h)) return;

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = TBProc;
    wc.hInstance = g_hi;
    wc.lpszClassName = TB_CLASS;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    RegisterClassExW(&wc);

    g_h = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
        TB_CLASS, TB_TITLE, WS_POPUP,
        -3000, -3000, 1, 1, NULL, NULL, g_hi, NULL);
    if (!g_h) return;

    /* 认任务栏做 owner：任务栏抬高时小窗自动跟着在上面，不需要定时抢 z 序 */
    OwnTaskbar();
    SetWindowPos(g_h, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

    g_cpu = CpuNow();
    g_mem = MemNow();
    NetNow(&g_down, &g_up);

    SetTimer(g_h, 1, (UINT)g_interval, NULL);
    if (g_enabled) {
        Render();
        if (ShouldShow() && !IsWindowVisible(g_h)) ShowWindow(g_h, SW_SHOWNOACTIVATE);
    }
}

void TBInit(HINSTANCE hi, const wchar_t* root)
{
    g_hi = hi;
    if (root && root[0]) wcscpy(g_root, root); else g_root[0] = 0;
    IniPath();
    CfgLoad();
    TBMakeWindow();
}

void TBQuit(void)
{
    if (g_h) { KillTimer(g_h, 1); DestroyWindow(g_h); }
    g_h = NULL;
    if (g_surfOk) { SurfFree(&g_surf); g_surfOk = FALSE; }
    AAFree();
    g_sig[0] = 0;
}

void TBOnTaskbarCreated(void)
{
    /* Explorer 重启会连带销毁 owned window，这里重建并重新认 owner */
    if (!g_h || !IsWindow(g_h)) { TBMakeWindow(); return; }
    OwnTaskbar();
    if (g_enabled) {
        Render();
        if (ShouldShow() && !IsWindowVisible(g_h)) ShowWindow(g_h, SW_SHOWNOACTIVATE);
    }
}

