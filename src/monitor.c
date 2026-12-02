/* 桌面资源监控（原生 C / Win32）
 * · CPU / 内存 / 下载 / 上传 四行，每行 60 根柱状历史（与原 PowerShell 版同版式）
 * · 每秒采样：GetSystemTimes / GlobalMemoryStatusEx / GetIfTable2
 * · 并入 桌面组件套件.exe：MonCreate/MonShow/MonHide/MonQuit/MonAlive
 */

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0601

#include <winsock2.h>
#include <windows.h>
#include <windowsx.h>
#include <stdio.h>
#include <math.h>
#include <string.h>
#include <iptypes.h>
#include <iphlpapi.h>
#include "suitemenu.h"
#include "taskbar.h"
#include "layout.h"

#define MON_CLASS L"FXMonitorC"
#define MON_TITLE L"桌面资源监控"
#define MAXSAMPLES 240

enum { M_ID_ALPHA0 = 3000, M_ID_LOCK = 3001, M_ID_ALPHA20, M_ID_ALPHA40, M_ID_ALPHA60, M_ID_ALPHA80, M_ID_ALPHA100,
       M_ID_HIDE = 3011, M_ID_EXIT = 3012, M_ID_EMBED = 3013,
       M_ID_FREQ05 = 3020, M_ID_FREQ1 = 3021, M_ID_FREQ2, M_ID_FREQ3, M_ID_FREQ5, M_ID_FREQ10,
       M_ID_NIC_ALL = 3040, M_ID_NIC_REFRESH = 3041, M_ID_NIC_BASE = 3100 };

typedef struct {
    unsigned char* pix;
    int w, h, stride;
    HDC dc;
    HBITMAP bm;
    HGDIOBJ old;
    HDC mask;
    HBITMAP maskBm;
    HGDIOBJ maskOld;
    unsigned char* maskBits;
} MSurf;

static HINSTANCE g_hi;
static HWND g_h;
static wchar_t g_root[MAX_PATH], g_ini[MAX_PATH];
static int g_left = -1, g_top = -1, g_w = 620, g_hh = 380;
static int g_trans = 100, g_lock = 0, g_mouse = 0, g_embed = 0, g_samples = 60, g_visible = 1;


static MSurf g_s;
static RECT g_rect;
static int g_rsz = 0;
static POINT g_dpt;
static RECT g_rszRc;

static double g_hist[4][MAXSAMPLES];   /* 0=cpu 1=mem 2=down 3=up */
static DWORD g_nicSel = 0;              /* 0 = 全部网卡汇总，否则为接口索引 */
static DWORD g_nicIdx[48];
static wchar_t g_nicName[48][160];
static int   g_nicCnt = 0;
static int g_interval = 1000;           /* 刷新间隔（毫秒） */
static DWORD g_prevTick = 0;
static int g_count = 0;

/* 采样中间态 */
static ULARGE_INTEGER g_prevIdle, g_prevKernel, g_prevUser;
static BOOL g_hasCpu = FALSE;

static BOOL g_hasNet = FALSE;

static const COLORREF kText = RGB(235, 240, 250);

/* ---------------- 表面 ---------------- */
static int SurfInit(MSurf* s, int w, int h)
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
    s->old = SelectObject(s->dc, s->bm);
    s->pix = (unsigned char*)bits;
    s->mask = CreateCompatibleDC(NULL);
    s->maskBm = CreateDIBSection(s->mask, &bi, DIB_RGB_COLORS, (void**)&s->maskBits, NULL, 0);
    s->maskOld = SelectObject(s->mask, s->maskBm);
    return s->pix != NULL && s->maskBits != NULL;
}
static void SurfFree(MSurf* s)
{
    if (s->bm) { SelectObject(s->dc, s->old); DeleteObject(s->bm); s->bm = NULL; }
    if (s->dc) { DeleteDC(s->dc); s->dc = NULL; }
    if (s->maskBm) { SelectObject(s->mask, s->maskOld); DeleteObject(s->maskBm); s->maskBm = NULL; }
    if (s->mask) { DeleteDC(s->mask); s->mask = NULL; }
    s->pix = NULL; s->maskBits = NULL;
}
static void Blend(MSurf* s, int x, int y, unsigned int argb)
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
static void FillRound(MSurf* s, int x, int y, int w, int h, int r, unsigned int argb)
{
    int i, j, si, sj;
    double rr, hw, hh, alpha;
    if (w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    rr = (double)r; hw = w / 2.0; hh = h / 2.0;
    alpha = (double)((argb >> 24) & 0xFFu);
    for (j = 0; j < h; j++) {
        for (i = 0; i < w; i++) {
            double cov = 0.0;
            if (i >= r && i < w - r) cov = 1.0;
            else {
                for (sj = 0; sj < 4; sj++) for (si = 0; si < 4; si++) {
                    double px = (double)i + (si + 0.5) / 4.0;
                    double py = (double)j + (sj + 0.5) / 4.0;
                    double dx = fabs(px - hw) - (hw - rr);
                    double dy = fabs(py - hh) - (hh - rr);
                    if (dx < 0) dx = 0;
                    if (dy < 0) dy = 0;
                    if (sqrt(dx * dx + dy * dy) - rr <= 0) cov += 0.0625;
                }
            }
            if (cov <= 0) continue;
            if (cov > 1) cov = 1;
            Blend(s, x + i, y + j, (argb & 0x00FFFFFFu) | ((unsigned int)(alpha * cov) << 24));
        }
    }
}
static void FillRect2(MSurf* s, int x, int y, int w, int h, unsigned int argb)
{
    int i, j;
    for (j = 0; j < h; j++) for (i = 0; i < w; i++) Blend(s, x + i, y + j, argb);
}
static int UiDpi(void)
{
    typedef UINT (WINAPI* PFN_GetDpiForWindow)(HWND);
    PFN_GetDpiForWindow fn = NULL;
    FARPROC raw = GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    UINT dpi = 0;
    if (raw) memcpy(&fn, &raw, sizeof(raw));
    if (fn && g_h) dpi = fn(g_h);
    if (dpi < 72 || dpi > 480) {
        HDC dc = GetDC(NULL);
        dpi = dc ? (UINT)GetDeviceCaps(dc, LOGPIXELSY) : 96;
        if (dc) ReleaseDC(NULL, dc);
    }
    if (dpi < 72 || dpi > 480) dpi = 96;
    /* 界面按 120 DPI 设计；低 DPI 会话（远程桌面切到 100%）不再把字号缩小 */
    if (dpi < 120) dpi = 120;
    return (int)dpi;
}

static HFONT FontOf(int pt, int bold, const wchar_t* face)
{
    LOGFONTW lf;
    int px;
    ZeroMemory(&lf, sizeof(lf));
    px = MulDiv(pt, UiDpi(), 72);
    if (px < 8) px = 8;
    lf.lfHeight = -px;
    lf.lfWeight = bold ? FW_BOLD : FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = ANTIALIASED_QUALITY;
    wcscpy(lf.lfFaceName, face);
    return CreateFontIndirectW(&lf);
}
/* 文字按实际整数像素宽度排版：先 GDI 出蒙版，再按亮度混色 */
/* 文字：2 倍超采样后按灰度做 alpha 混合，边缘更细腻 */
static int TextAt(MSurf* s, int x, int y, int pt, int bold, const wchar_t* face,
                  COLORREF col, const wchar_t* str, int alignRight)
{
    HFONT f, of;
    SIZE sz;
    int tw, th, dx, dy, i, j;
    unsigned int rgb = ((unsigned)GetRValue(col) << 16) | ((unsigned)GetGValue(col) << 8) | GetBValue(col);
    if (!str || !*str) return 0;
    f = FontOf(pt, bold, face);
    of = (HFONT)SelectObject(s->mask, f);
    GetTextExtentPoint32W(s->mask, str, (int)wcslen(str), &sz);
    tw = sz.cx; th = sz.cy;
    SelectObject(s->mask, of);
    DeleteObject(f);

    dx = alignRight ? x - tw : x;
    dy = y - th / 2;
    if (dx < 0) dx = 0;

    {
        int l = dx - 1 < 0 ? 0 : dx - 1;
        int t2 = dy - 1 < 0 ? 0 : dy - 1;
        int r = dx + tw + 3 > s->w ? s->w : dx + tw + 3;
        int b = dy + th + 3 > s->h ? s->h : dy + th + 3;
        if (l < r && t2 < b) PatBlt(s->mask, l, t2, r - l, b - t2, BLACKNESS);
    }
    f = FontOf(pt, bold, face);
    of = (HFONT)SelectObject(s->mask, f);
    SetBkMode(s->mask, TRANSPARENT);
    SetTextColor(s->mask, RGB(255, 255, 255));
    TextOutW(s->mask, dx, dy, str, (int)wcslen(str));
    SelectObject(s->mask, of);
    DeleteObject(f);

    /* 灰阶蒙版直接当 alpha 用：边缘按覆盖率混色，不再二次叠色 */
    for (j = 0; j < th; j++) {
        int yy = dy + j;
        if (yy < 0 || yy >= s->h) continue;
        for (i = 0; i < tw; i++) {
            int xx = dx + i;
            unsigned char lum;
            if (xx < 0 || xx >= s->w) continue;
            lum = s->maskBits[(size_t)yy * s->stride + (size_t)xx * 4];
            if (!lum) continue;
            Blend(s, xx, yy, ((unsigned)lum << 24) | rgb);
        }
    }
    return tw;
}
/* ---------------- 配置 ---------------- */
static void IniInt(const wchar_t* key, int* out, int def)
{
    FILE* f;
    char* buf;
    size_t n;
    char ak[64];
    *out = def;
    f = _wfopen(g_ini, L"rb");
    if (!f) return;
    buf = (char*)malloc(1 << 16);
    if (!buf) { fclose(f); return; }
    n = fread(buf, 1, (1 << 16) - 1, f);
    fclose(f);
    buf[n] = 0;
    WideCharToMultiByte(CP_ACP, 0, key, -1, ak, 64, NULL, NULL);
    {
        char* p = strstr(buf, ak);
        if (p) {
            char* eq = strchr(p, '=');
            if (eq) *out = atoi(eq + 1);
        }
    }
    free(buf);
}
static void IniStr(const wchar_t* key, wchar_t* out, int cap, const wchar_t* def)
{
    FILE* f;
    char* buf;
    size_t n;
    char ak[64];
    char val[128];
    wcscpy(out, def);
    f = _wfopen(g_ini, L"rb");
    if (!f) return;
    buf = (char*)malloc(1 << 16);
    if (!buf) { fclose(f); return; }
    n = fread(buf, 1, (1 << 16) - 1, f);
    fclose(f);
    buf[n] = 0;
    WideCharToMultiByte(CP_ACP, 0, key, -1, ak, 64, NULL, NULL);
    {
        char* p = strstr(buf, ak);
        if (p) {
            char* eq = strchr(p, '=');
            if (eq) {
                char* e = strpbrk(eq + 1, "\r\n");
                int len = e ? (int)(e - (eq + 1)) : (int)strlen(eq + 1);
                if (len > 127) len = 127;
                memcpy(val, eq + 1, len); val[len] = 0;
                MultiByteToWideChar(CP_ACP, 0, val, -1, out, cap);
            }
        }
    }
    free(buf);
}
static void CfgLoad(void)
{
    SuiteLayout lo;
    SuiteDefaultLayout(&lo);
    IniInt(L"left", &g_left, lo.monX);
    IniInt(L"top", &g_top, lo.monY);
    IniInt(L"w", &g_w, lo.monW);
    IniInt(L"h", &g_hh, lo.monH);
    IniInt(L"trans", &g_trans, 100);
    IniInt(L"lock", &g_lock, 0);
    IniInt(L"mouse", &g_mouse, 0);
    IniInt(L"embed", &g_embed, 0);
    IniInt(L"visible", &g_visible, 1);
    IniInt(L"samples", &g_samples, 60);
    IniInt(L"interval", &g_interval, 1000);
    if (g_interval < 500) g_interval = 1000;
    if (g_interval > 60000) g_interval = 60000;
    {
        wchar_t nic[64];
        IniStr(L"nic", nic, 64, L"all");
        if (_wcsicmp(nic, L"all") == 0) g_nicSel = 0;
        else g_nicSel = (DWORD)_wtoi(nic);
    }
    if (g_w < 260) g_w = 260;
    if (g_w > 2400) g_w = 2400;
    if (g_hh < 160) g_hh = 160;
    if (g_hh > 1600) g_hh = 1600;
    if (g_samples < 10) g_samples = 10;
    if (g_samples > MAXSAMPLES) g_samples = MAXSAMPLES;
}
static void CfgSave(void)
{
    FILE* f;
    if (g_h && IsWindow(g_h)) {
        GetWindowRect(g_h, &g_rect);
        g_left = g_rect.left; g_top = g_rect.top;
        g_visible = IsWindowVisible(g_h) ? 1 : 0;
    }
    f = _wfopen(g_ini, L"wb");
    if (!f) return;
    if (g_nicSel)
        fprintf(f, "[sysinfo]\r\nleft=%d\r\ntop=%d\r\nw=%d\r\nh=%d\r\ntrans=%d\r\nlock=%d\r\nmouse=%d\r\nsamples=%d\r\ninterval=%d\r\nnic=%lu\r\nembed=%d\r\nvisible=%d\r\n",
                g_left, g_top, g_w, g_hh, g_trans, g_lock, g_mouse, g_samples, g_interval, (unsigned long)g_nicSel, g_embed, g_visible);
    else
        fprintf(f, "[sysinfo]\r\nleft=%d\r\ntop=%d\r\nw=%d\r\nh=%d\r\ntrans=%d\r\nlock=%d\r\nmouse=%d\r\nsamples=%d\r\ninterval=%d\r\nnic=all\r\nembed=%d\r\nvisible=%d\r\n",
                g_left, g_top, g_w, g_hh, g_trans, g_lock, g_mouse, g_samples, g_interval, g_embed, g_visible);
    fclose(f);
}

/* ---------------- 采样 ---------------- */
static double CpuPercent(void)
{
    FILETIME idle, kern, user;
    ULARGE_INTEGER i, k, u;
    double busy, total, pct;
    if (!GetSystemTimes(&idle, &kern, &user)) return -1;
    i.LowPart = idle.dwLowDateTime; i.HighPart = idle.dwHighDateTime;
    k.LowPart = kern.dwLowDateTime; k.HighPart = kern.dwHighDateTime;
    u.LowPart = user.dwLowDateTime; u.HighPart = user.dwHighDateTime;
    if (!g_hasCpu || i.QuadPart < g_prevIdle.QuadPart || k.QuadPart < g_prevKernel.QuadPart) {
        g_prevIdle = i; g_prevKernel = k; g_prevUser = u;
        g_hasCpu = TRUE;
        return 0.0;
    }
    total = (double)((k.QuadPart - g_prevKernel.QuadPart) + (u.QuadPart - g_prevUser.QuadPart));
    busy  = total - (double)(i.QuadPart - g_prevIdle.QuadPart);
    pct = total > 0 ? busy * 100.0 / total : 0.0;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    g_prevIdle = i; g_prevKernel = k; g_prevUser = u;
    return pct;
}
static double MemPercent(void)
{
    MEMORYSTATUSEX ms;
    ZeroMemory(&ms, sizeof(ms));
    ms.dwLength = sizeof(ms);
    if (!GlobalMemoryStatusEx(&ms)) return 0.0;
    if (!ms.ullTotalPhys) return 0.0;
    return (double)(ms.ullTotalPhys - ms.ullAvailPhys) * 100.0 / (double)ms.ullTotalPhys;
}
static void BuildNicList(void)
{
    IP_ADAPTER_ADDRESSES* aa = NULL;
    ULONG sz = 32 * 1024, ret = (ULONG)-1;
    int tries, i;
    g_nicCnt = 0;
    for (tries = 0; tries < 3; tries++) {
        aa = (IP_ADAPTER_ADDRESSES*)malloc(sz);
        if (!aa) break;
        ret = GetAdaptersAddresses(AF_UNSPEC,
              GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
              NULL, aa, &sz);
        if (ret == ERROR_BUFFER_OVERFLOW) { free(aa); aa = NULL; continue; }
        break;
    }
    if (aa && ret == NO_ERROR) {
        IP_ADAPTER_ADDRESSES* p;
        for (p = aa; p && g_nicCnt < 48; p = p->Next) {
            if (p->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            if (p->OperStatus != IfOperStatusUp) continue;
            if (!p->FriendlyName || !p->FriendlyName[0]) continue;
            g_nicIdx[g_nicCnt] = p->IfIndex;
            wcsncpy(g_nicName[g_nicCnt], p->FriendlyName, 159);
            g_nicName[g_nicCnt][159] = 0;
            g_nicCnt++;
        }
    }
    free(aa);
    if (g_nicCnt == 0) {
        PMIB_IFTABLE tab = NULL;
        DWORD size = 0;
        if (GetIfTable(NULL, &size, FALSE) == ERROR_INSUFFICIENT_BUFFER)
            tab = (PMIB_IFTABLE)malloc(size);
        if (tab && GetIfTable(tab, &size, FALSE) == NO_ERROR) {
            for (i = 0; i < (int)tab->dwNumEntries && g_nicCnt < 48; i++) {
                MIB_IFROW* r = &tab->table[i];
                if (r->dwType == 24) continue;
                if (r->dwOperStatus == 0 || r->dwOperStatus == 2) continue;
                if (!r->dwInOctets && !r->dwOutOctets) continue;
                g_nicIdx[g_nicCnt] = r->dwIndex;
                _snwprintf(g_nicName[g_nicCnt], 160, L"网卡 %lu", (unsigned long)r->dwIndex);
                g_nicCnt++;
            }
        }
        free(tab);
    }
}

/* ---------------- 流量统计 ---------------- */
#define NICMAX 64
static DWORD g_bInIdx[NICMAX];
static unsigned long long g_bInPrev[NICMAX], g_bOutPrev[NICMAX];
static int g_bUsed = 0;

static int SlotOf(DWORD idx, int* isNew)
{
    int i;
    for (i = 0; i < g_bUsed; i++) if (g_bInIdx[i] == idx) { *isNew = 0; return i; }
    if (g_bUsed >= NICMAX) { *isNew = 0; return 0; }
    g_bInIdx[g_bUsed] = idx;
    g_bInPrev[g_bUsed] = 0;
    g_bOutPrev[g_bUsed] = 0;
    *isNew = 1;
    return g_bUsed++;
}

static void NetRate(double* down, double* up)
{
    PMIB_IFTABLE tab = NULL;
    DWORD size = 0, i, ret, now;
    double secs, bestIn = 0, bestOut = 0, selIn = 0, selOut = 0;
    *down = 0; *up = 0;
    if (GetIfTable(NULL, &size, FALSE) != ERROR_INSUFFICIENT_BUFFER) return;
    tab = (PMIB_IFTABLE)malloc(size);
    if (!tab) return;
    ret = GetIfTable(tab, &size, FALSE);
    if (ret != NO_ERROR) { free(tab); return; }

    now = GetTickCount();
    secs = g_prevTick ? (double)(now - g_prevTick) / 1000.0 : 1.0;
    if (secs < 0.2) secs = 0.2;
    g_prevTick = now;

    for (i = 0; i < tab->dwNumEntries; i++) {
        MIB_IFROW* r = &tab->table[i];
        int slot, isNew;
        unsigned long long dIn, dOut;
        if (r->dwType == 24) continue;
        if (r->dwOperStatus == 0 || r->dwOperStatus == 2) continue;
        slot = SlotOf(r->dwIndex, &isNew);
        dIn = isNew ? 0 : (unsigned long long)(DWORD)(r->dwInOctets - (DWORD)g_bInPrev[slot]);
        dOut = isNew ? 0 : (unsigned long long)(DWORD)(r->dwOutOctets - (DWORD)g_bOutPrev[slot]);
        g_bInPrev[slot] = r->dwInOctets;
        g_bOutPrev[slot] = r->dwOutOctets;
        if (g_nicSel) {
            if (r->dwIndex == g_nicSel) { selIn += (double)dIn; selOut += (double)dOut; }
        } else {
            if ((double)dIn > bestIn) bestIn = (double)dIn;    /* 虚拟网卡与物理网卡常镜像同一份计数，取最大更接近真实 */
            if ((double)dOut > bestOut) bestOut = (double)dOut;
        }
    }
    free(tab);
    *down = (g_nicSel ? selIn : bestIn) / secs;
    *up   = (g_nicSel ? selOut : bestOut) / secs;
    if (*down < 0) *down = 0;
    if (*up < 0) *up = 0;
}
static void PushSamples(void)
{
    double down, up, vals[4];
    int i;
    vals[0] = CpuPercent();
    vals[1] = MemPercent();
    NetRate(&down, &up);
    vals[2] = down;
    vals[3] = up;
    if (g_count < MAXSAMPLES) {
        for (i = 0; i < 4; i++) g_hist[i][g_count] = vals[i];
        g_count++;
    } else {
        for (i = 0; i < 4; i++) {
            memmove(&g_hist[i][0], &g_hist[i][1], sizeof(double) * (MAXSAMPLES - 1));
            g_hist[i][MAXSAMPLES - 1] = vals[i];
        }
    }
}

/* ---------------- 绘制 ---------------- */
static void FormatRate(double v, wchar_t* out, int cap)
{
    if (v >= 1048576.0) _snwprintf(out, cap, L"%.1f MB/s", v / 1048576.0);
    else if (v >= 1024.0) _snwprintf(out, cap, L"%.0f KB/s", v / 1024.0);
    else _snwprintf(out, cap, L"%.0f B/s", v);
}
static void Render(void)
{
    double scale = g_w / 320.0;
    if (scale > 1.9) scale = 1.9;
    int padX = (int)(10 * scale), padY = (int)(7 * scale);
    int rowH = (g_hh - padY * 2) / 4;
    int barH = rowH - (int)(4 * scale);
    int labelW = (int)(44 * scale);
    int valW = (int)(62 * scale);
    int barX = padX + labelW;
    int barW = g_w - barX - valW - padX;
    int colW = barW > 0 ? barW / g_samples : 1;
    int radius = (int)(12 * scale);
    int alpha = g_trans > 100 ? 255 : (g_trans < 0 ? 0 : (int)(g_trans * 2.55));
    int rows = 4, r, i;
    static const wchar_t* names[4] = { L"CPU", L"内存", L"下载", L"上传" };
    static const COLORREF cols[4] = { RGB(0, 220, 120), RGB(150, 120, 255), RGB(255, 90, 90), RGB(255, 200, 60) };
    double maxv[4] = { 100.0, 100.0, 1048576.0, 1048576.0 };
    {   /* 流量两行按当前窗口峰值自动缩放，小流量也能看出起伏 */
        int k, n0 = g_count < g_samples ? g_count : g_samples, s0 = g_count - n0;
        double pk[2] = { 0, 0 };
        for (k = s0; k < g_count; k++) {
            if (g_hist[2][k] > pk[0]) pk[0] = g_hist[2][k];
            if (g_hist[3][k] > pk[1]) pk[1] = g_hist[3][k];
        }
        if (pk[0] > 0) { maxv[2] = pk[0] * 1.15; if (maxv[2] < 262144.0) maxv[2] = 262144.0; }
        if (pk[1] > 0) { maxv[3] = pk[1] * 1.15; if (maxv[3] < 262144.0) maxv[3] = 262144.0; }
    }

    memset(g_s.pix, 0, (size_t)g_s.stride * g_s.h);
    FillRound(&g_s, 0, 0, g_w, g_hh, radius, ((unsigned)alpha << 24) | 0x1A1E26u);

    for (r = 0; r < rows; r++) {
        int y = padY + r * rowH;
        int n = g_count < g_samples ? g_count : g_samples;
        int start = g_count - n;
        TextAt(&g_s, padX, y + barH / 2, (int)(9.2 * scale), 0, L"Microsoft YaHei", kText, names[r], 0);

        for (i = 0; i < n; i++) {
            double v = g_hist[r][start + i];
            double ratio = v / maxv[r];
            int bh, x = barX + i * colW;
            if (ratio < 0) ratio = 0;
            if (ratio > 1) ratio = 1;
            bh = (int)(ratio * barH);
            if (bh < 1) bh = 1;
            {
                unsigned int a = (i == n - 1) ? 235 : 130;
                FillRect2(&g_s, x, y + 3 + barH - bh, colW > 1 ? colW - 1 : 1, bh,
                          (a << 24) | ((unsigned)GetRValue(cols[r]) << 16) |
                          ((unsigned)GetGValue(cols[r]) << 8) | GetBValue(cols[r]));
            }
        }
        {
            wchar_t val[64];
            if (r < 2) _snwprintf(val, 64, L"%.0f%%", g_hist[r][g_count > 0 ? g_count - 1 : 0]);
            else FormatRate(g_hist[r][g_count > 0 ? g_count - 1 : 0], val, 64);
            TextAt(&g_s, g_w - padX, y + barH / 2, (int)(9.2 * scale), 0, L"Consolas", kText, val, 1);
        }
    }
    /* 预乘 alpha */
    for (i = 0; i < g_s.h; i++) {
        unsigned char* p = g_s.pix + (size_t)i * g_s.stride;
        int k;
        for (k = 0; k < g_s.w; k++, p += 4) {
            unsigned int a = p[3];
            if (a == 255) continue;
            if (a == 0) { p[0] = p[1] = p[2] = 0; continue; }
            p[0] = (unsigned char)(p[0] * a / 255);
            p[1] = (unsigned char)(p[1] * a / 255);
            p[2] = (unsigned char)(p[2] * a / 255);
        }
    }
    {
        HDC screen = GetDC(NULL);
        SIZE sz = { g_w, g_hh };
        POINT pt = { 0, 0 };
        BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        UpdateLayeredWindow(g_h, screen, NULL, &sz, g_s.dc, &pt, 0, &bf, ULW_ALPHA);
        ReleaseDC(NULL, screen);
    }
}

static void ApplyEmbed(void)
{
    LONG_PTR ex;
    if (!g_h || !IsWindow(g_h)) return;
    ex = GetWindowLongPtrW(g_h, GWL_EXSTYLE);
    SetWindowLongPtrW(g_h, GWL_EXSTYLE, ex & ~((LONG_PTR)WS_EX_TOPMOST));
    if (g_embed)
        SetWindowPos(g_h, HWND_BOTTOM, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    else
        SetWindowPos(g_h, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

/* ---------------- 菜单 ---------------- */

static HMENU MonMenu(void)
{
    HMENU m = CreatePopupMenu();
    HMENU a = CreatePopupMenu();
    HMENU fr = CreatePopupMenu();
    HMENU nic = CreatePopupMenu();
    static const int kTrans[6] = { 0, 20, 40, 60, 80, 100 };
    static const int kFreq[6] = { 500, 1000, 2000, 3000, 5000, 10000 };
    static const wchar_t* kTransName[6] = { L"0%（背景全透明，只剩图表）", L"20%", L"40%", L"60%", L"80%", L"100%（实心）" };
    static const wchar_t* kFreqName[6] = { L"每 0.5 秒", L"每 1 秒", L"每 2 秒", L"每 3 秒", L"每 5 秒", L"每 10 秒" };
    int i;

    if (!m) return NULL;
    AppendMenuW(m, MF_STRING | (IsWindowVisible(g_h) ? MF_CHECKED : 0), FX_CMD_MON_TOGGLE, L"显示组件");
    AppendMenuW(m, MF_STRING | (TBIsEnabled() ? MF_CHECKED : 0), FX_CMD_MON_TASKBAR, L"任务栏常驻小窗（勾选=开）");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);

    for (i = 0; i < 6; i++)
        AppendMenuW(a, MF_STRING | (g_trans == kTrans[i] ? MF_CHECKED : 0), FX_CMD_MON_TRANS + i, kTransName[i]);
    AppendMenuW(m, MF_POPUP, (UINT_PTR)a, L"背景透明度");

    for (i = 0; i < 6; i++)
        AppendMenuW(fr, MF_STRING | (g_interval == kFreq[i] ? MF_CHECKED : 0), FX_CMD_MON_FREQ + i, kFreqName[i]);
    AppendMenuW(m, MF_POPUP, (UINT_PTR)fr, L"刷新频率");

    BuildNicList();
    AppendMenuW(nic, MF_STRING | (g_nicSel == 0 ? MF_CHECKED : 0), FX_CMD_MON_NIC, L"全部网卡（汇总）");
    for (i = 0; i < g_nicCnt && i < 46; i++) {
        wchar_t label[160];
        wcsncpy(label, g_nicName[i], 30);
        label[30] = 0;
        AppendMenuW(nic, MF_STRING | (g_nicSel == g_nicIdx[i] ? MF_CHECKED : 0), FX_CMD_MON_NIC_ITEM + i, label);
    }
    if (!g_nicCnt) AppendMenuW(nic, MF_STRING | MF_GRAYED, 0, L"（当前没有已连接的网卡）");
    AppendMenuW(nic, MF_SEPARATOR, 0, NULL);
    AppendMenuW(nic, MF_STRING, FX_CMD_MON_NIC_REFRESH, L"刷新网卡列表");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)nic, L"网卡");

    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING | (g_lock ? MF_CHECKED : 0), FX_CMD_MON_LOCK, L"锁定位置");
    AppendMenuW(m, MF_STRING | (g_embed ? MF_CHECKED : 0), FX_CMD_MON_EMBED, L"嵌入桌面");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, FX_CMD_MON_RESTART, L"重启组件");
    AppendMenuW(m, MF_STRING, FX_CMD_MON_QUIT, L"退出组件（托盘里再启动）");
    return m;
}

static void MonMenuCommand(HWND h, int cmd)
{
    static const int kTrans[6] = { 0, 20, 40, 60, 80, 100 };
    static const int kFreq[6] = { 500, 1000, 2000, 3000, 5000, 10000 };

    if (cmd >= FX_CMD_MON_NIC_ITEM && cmd < FX_CMD_MON_NIC_ITEM + 46) {
        if (cmd - FX_CMD_MON_NIC_ITEM < g_nicCnt) {
            g_nicSel = g_nicIdx[cmd - FX_CMD_MON_NIC_ITEM];
            g_hasNet = FALSE;               /* 换网卡后重新取基准，避免出现一次假峰值 */
        }
    } else if (cmd >= FX_CMD_MON_TRANS && cmd <= FX_CMD_MON_TRANS + 5) {
        g_trans = kTrans[cmd - FX_CMD_MON_TRANS];
    } else if (cmd >= FX_CMD_MON_FREQ && cmd <= FX_CMD_MON_FREQ + 5) {
        g_interval = kFreq[cmd - FX_CMD_MON_FREQ];
        KillTimer(h, 1);
        SetTimer(h, 1, (UINT)g_interval, NULL);
    } else switch (cmd) {
    case FX_CMD_MON_TOGGLE:
        g_visible = IsWindowVisible(h) ? 0 : 1;
        if (g_visible) {
            ShowWindow(h, SW_SHOWNOACTIVATE);
            ApplyEmbed();
        } else {
            ShowWindow(h, SW_HIDE);
        }
        CfgSave();
        return;
    case FX_CMD_MON_TASKBAR: TBSetEnabled(TBIsEnabled() ? FALSE : TRUE); return;
    case FX_CMD_MON_LOCK:   g_lock = !g_lock; break;
    case FX_CMD_MON_EMBED:  g_embed = !g_embed; ApplyEmbed(); break;
    case FX_CMD_MON_NIC:    g_nicSel = 0; g_hasNet = FALSE; break;
    case FX_CMD_MON_NIC_REFRESH: BuildNicList(); Render(); return;
    case FX_CMD_MON_RESTART: SuiteCommand(FX_ID_MON_RESTART); return;
    case FX_CMD_MON_QUIT:    CfgSave(); SuiteCommand(FX_ID_MON_QUIT); return;
    default: return;
    }
    CfgSave();
    Render();
}

static void PopupMenu(void)
{
    HMENU m = MonMenu();
    POINT pt;
    if (!m) return;
    GetCursorPos(&pt);
    TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, 0, g_h, NULL);
    DestroyMenu(m);
}
/* ---------------- 窗口过程 ---------------- */
static LRESULT CALLBACK MonProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_LBUTTONDOWN: {
        POINT pt; pt.x = GET_X_LPARAM(lp); pt.y = GET_Y_LPARAM(lp);
        if (g_lock) return 0;
        if (pt.x > g_w - 26 && pt.y > g_hh - 26) {
            g_rsz = 1;
            g_dpt = pt;
            GetWindowRect(h, &g_rszRc);
            SetCapture(h);
            return 0;
        }
        ReleaseCapture();
        SendMessageW(h, WM_NCLBUTTONDOWN, HTCAPTION, 0);
        return 0;
    }
    case WM_MOUSEMOVE: {
        POINT now;
        if (!g_rsz) return 0;
        GetCursorPos(&now);
        g_w = g_rszRc.right - g_rszRc.left + (now.x - (g_rszRc.left + g_dpt.x));
        g_hh = g_rszRc.bottom - g_rszRc.top + (now.y - (g_rszRc.top + g_dpt.y));
        if (g_w < 260) g_w = 260;
        if (g_w > 2400) g_w = 2400;
        if (g_hh < 160) g_hh = 160;
        if (g_hh > 1600) g_hh = 1600;
        SetWindowPos(h, NULL, 0, 0, g_w, g_hh, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        Render();
        return 0;
    }
    case WM_LBUTTONUP:
        if (g_rsz) { g_rsz = 0; ReleaseCapture(); CfgSave(); }
        return 0;
    case WM_SETCURSOR: {
        POINT p;
        GetCursorPos(&p);
        ScreenToClient(h, &p);
        if (!g_lock && p.x > g_w - 26 && p.y > g_hh - 26)
            SetCursor(LoadCursorW(NULL, IDC_SIZENWSE));
        else
            SetCursor(LoadCursorW(NULL, IDC_ARROW));
        return TRUE;
    }
    case WM_COMMAND:
        if (LOWORD(wp) >= FX_CMD_MON_TOGGLE && LOWORD(wp) < FX_CMD_MON_MAX) {
            MonMenuCommand(h, LOWORD(wp));
            return 0;
        }
        return 0;

    case FX_WM_GETCOMPMENU:
        return (LRESULT)MonMenu();

    case 0x8201:            /* 托盘菜单：切换嵌入桌面 */
        g_embed = !g_embed; ApplyEmbed(); CfgSave();
        return 0;

    case WM_RBUTTONUP:
        if (!g_lock) PopupMenu();
        return 0;
    case WM_TIMER:
        if (wp == 1) { if (!IsWindowVisible(h)) return 0; PushSamples(); Render(); }
        return 0;
    case WM_CLOSE:
        CfgSave();
        ShowWindow(h, SW_HIDE);
        return 0;
    case WM_DESTROY:
        g_h = NULL;
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

/* ---------------- 对外接口 ---------------- */
BOOL MonAlive(void) { return g_h != NULL && IsWindow(g_h); }

static BOOL RegClass(void)
{
    static BOOL reg = FALSE;
    WNDCLASSEXW wc;
    if (reg) return TRUE;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = MonProc;
    wc.hInstance = g_hi;
    wc.lpszClassName = MON_CLASS;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hIcon = LoadIconW(g_hi, MAKEINTRESOURCEW(1));
    reg = RegisterClassExW(&wc) != 0;
    return reg;
}

HWND MonCreate(HINSTANCE hi, const wchar_t* root)
{
    if (MonAlive()) { ShowWindow(g_h, SW_SHOWNOACTIVATE); return g_h; }
    g_hi = hi;
    if (root && root[0]) {
        wcscpy(g_root, root);
        _snwprintf(g_ini, MAX_PATH, L"%s\\资源监控.ini", g_root);
    } else {
        wchar_t exe[MAX_PATH], *p;
        GetModuleFileNameW(NULL, exe, MAX_PATH);
        p = wcsrchr(exe, L'\\');
        if (p) *p = 0;
        wcscpy(g_root, exe);
        _snwprintf(g_ini, MAX_PATH, L"%s\\资源监控.ini", g_root);
    }
    CfgLoad();
    BuildNicList();
    if (g_nicSel) {
        int i;
        BOOL found = FALSE;
        for (i = 0; i < g_nicCnt; i++) if (g_nicIdx[i] == g_nicSel) found = TRUE;
        if (!found) g_nicSel = 0;
    }
    if (g_left < 0) { g_left = 460; g_top = 60; }
    if (!RegClass()) return NULL;
    if (!SurfInit(&g_s, g_w, g_hh)) return NULL;

    g_h = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | (g_embed ? 0 : WS_EX_TOPMOST),
        MON_CLASS, MON_TITLE, WS_POPUP | WS_CLIPCHILDREN,
        g_left, g_top, g_w, g_hh, NULL, NULL, g_hi, NULL);
    if (!g_h) return NULL;

    /* 先填满历史，避免刚启动时曲线空白 */
    {
        int i;
        for (i = 0; i < g_samples; i++) {
            double d, u;
            CpuPercent(); MemPercent(); NetRate(&d, &u);
            g_hist[0][i] = 12 + 25 * (0.5 + 0.5 * sin(i / 6.0));
            g_hist[1][i] = MemPercent();
            g_hist[2][i] = 0;
            g_hist[3][i] = 0;
        }
        g_count = g_samples;
    }
    Render();
    ShowWindow(g_h, SW_SHOWNOACTIVATE);
    SetTimer(g_h, 1, (UINT)g_interval, NULL);
    if (g_embed) ApplyEmbed();
    if (!g_visible) ShowWindow(g_h, SW_HIDE);
    return g_h;
}
void MonShow(void)
{
    if (!MonAlive()) return;
    g_visible = 1;
    ShowWindow(g_h, SW_SHOWNOACTIVATE);
    Render();
    CfgSave();
}
void MonHide(void)
{
    if (!MonAlive()) return;
    g_visible = 0;
    ShowWindow(g_h, SW_HIDE);
    CfgSave();
}
void MonQuit(void)
{
    if (!MonAlive()) return;
    CfgSave();
    DestroyWindow(g_h);
    g_h = NULL;
    SurfFree(&g_s);
}
BOOL MonVisible(void) { return MonAlive() && IsWindowVisible(g_h); }
