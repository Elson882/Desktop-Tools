/* 桌面便签（原生 C / Win32）
 * · 与原 PowerShell 版一致：暗黄/深色两套主题、标题条拖动、右下拉伸、
 *   右键菜单（透明度/字号/置顶/锁定）、停笔 3 秒自动存 便签.txt
 * · 背景色 = 主题底色与开窗时桌面均色按 trans 比例混合，文字始终不透明
 * · 并入 桌面组件套件.exe 使用：NoteCreate/NoteShow/NoteHide/NoteQuit/NoteAlive
 */

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <stdio.h>
#include <math.h>
#include <string.h>
#include <windowsx.h>
#include <commctrl.h>
#include "suitemenu.h"
#include "layout.h"

#define NOTE_CLASS  L"FXNoteC"
#define NOTE_TITLE  L"便签"

/* ---------------- 状态 ---------------- */
enum { N_ID_ALPHA0 = 2001, N_ID_ALPHA20, N_ID_ALPHA40, N_ID_ALPHA60, N_ID_ALPHA80, N_ID_ALPHA100,
       N_ID_FONT_UP = 2011, N_ID_FONT_DN,
       N_ID_TOPMOST = 2021, N_ID_LOCK, N_ID_SAVE, N_ID_EXIT, N_ID_EMBED = 2025 };

static HINSTANCE g_hi;
static HWND  g_h, g_edit;
static wchar_t g_root[MAX_PATH], g_ini[MAX_PATH], g_data[MAX_PATH];
static int g_left = 320, g_top = 240, g_w = 430, g_hh = 540;
static const wchar_t* kDefaultNote = L"（这里就是便签正文，直接输入即可）\r\n\r\n· 标题条可拖动窗口，右下角可拉伸\r\n· 右键 / 托盘菜单：背景透明度、字号、锁定位置\r\n· 文字自动保存到同目录 便签.txt（停笔约 3 秒）\r\n· 点标题条上的「钉」可置顶，✕ 退出";
static int g_ver = 0;
static int g_trans = 100, g_font = 15, g_topmost = 0, g_lock = 0, g_theme = 1, g_embed = 0, g_visible = 1;
static int g_fgAuto = 1, g_fgR = 0, g_fgG = 0, g_fgB = 0;

static COLORREF g_bg, g_text, g_dim, g_line, g_sel;
static HBRUSH g_brBg;
static BOOL g_dirty = FALSE;
static wchar_t* g_last = NULL;   /* 上次落盘的内容，用来判断是否有改动 */
static int g_idle = 0;
static wchar_t* g_seen = NULL;  /* 上一次观察到的内容 */
static BOOL g_resizing = FALSE;
static POINT g_dragPt;
static RECT g_dragRect;
static int g_titleH = 36, g_pad = 10;
#define GRIP 18

static const int kTheme[2][5][3] = {
    { {30,36,48}, {232,238,247}, {126,138,158}, {56,68,90}, {50,86,140} },
    { {216,199,145}, {50,44,30}, {126,113,84}, {186,168,116}, {238,213,138} }
};

static void UpdateScrollBar(void);

/* ---------------- ini ---------------- */
static void IniReadInt(const wchar_t* key, int* out, int def)
{
    FILE* f;
    char* buf;
    size_t n;
    char ak2[64];
    f = _wfopen(g_ini, L"rb");
    if (!f) { *out = def; return; }
    buf = (char*)malloc(1 << 16);
    if (!buf) { fclose(f); *out = def; return; }
    n = fread(buf, 1, (1 << 16) - 1, f);
    fclose(f);
    buf[n] = 0;
    WideCharToMultiByte(CP_ACP, 0, key, -1, ak2, 64, NULL, NULL);
    {
        char* p = strstr(buf, ak2);
        if (p) {
            char* eq = strchr(p, '=');
            if (eq) *out = atoi(eq + 1);
            else *out = def;
        } else *out = def;
    }
    free(buf);
}
static void IniReadStr(const wchar_t* key, char* out, int cap, const char* def)
{
    FILE* f;
    char* buf;
    size_t n;
    char ak[64];
    out[0] = 0;
    f = _wfopen(g_ini, L"rb");
    if (!f) { strcpy(out, def); return; }
    buf = (char*)malloc(1 << 16);
    if (!buf) { fclose(f); strcpy(out, def); return; }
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
                if (len >= cap) len = cap - 1;
                memcpy(out, eq + 1, len); out[len] = 0;
            } else strcpy(out, def);
        } else strcpy(out, def);
    }
    free(buf);
}
static void CfgLoad(void)
{
    SuiteLayout lo;
    int hasCfg;
    SuiteDefaultLayout(&lo);
    hasCfg = (GetFileAttributesW(g_ini) != INVALID_FILE_ATTRIBUTES);
    IniReadInt(L"left", &g_left, lo.noteX);
    IniReadInt(L"top", &g_top, lo.noteY);
    IniReadInt(L"w", &g_w, lo.noteW);
    IniReadInt(L"h", &g_hh, lo.noteH);
    IniReadInt(L"trans", &g_trans, 100);
    IniReadInt(L"transver", &g_ver, 0);
    IniReadInt(L"font", &g_font, 15);
    IniReadInt(L"topmost", &g_topmost, 0);
    IniReadInt(L"lock", &g_lock, 0);
    IniReadInt(L"embed", &g_embed, 0);
    IniReadInt(L"visible", &g_visible, 1);
    IniReadInt(L"theme", &g_theme, 1);
    {
        char fg[64];
        IniReadStr(L"fg", fg, 64, "auto");
        if (_stricmp(fg, "auto") == 0) g_fgAuto = 1;
        else {
            int r = 0, g2 = 0, b = 0;
            if (sscanf(fg, "%d,%d,%d", &r, &g2, &b) == 3) {
                g_fgAuto = 0; g_fgR = r; g_fgG = g2; g_fgB = b;
            } else g_fgAuto = 1;
        }
    }
    if (g_ver < 2) {
        g_trans = 100 - g_trans;
        g_trans = ((g_trans + 10) / 20) * 20;
    }
    if (g_trans < 0) g_trans = 0;
    if (g_trans > 100) g_trans = 100;
    if (!hasCfg) { g_trans = 80; g_ver = 2; }   /* 首次启动默认 80% */
    if (g_w < 220) g_w = 220;
    if (g_hh < 160) g_hh = 160;
}
static void CfgSave(void)
{
    FILE* f;
    RECT r;
    char fg[32];
    wchar_t u8[64];
    char* p;
    if (g_h && IsWindow(g_h)) {
        GetWindowRect(g_h, &r);
        g_left = r.left; g_top = r.top;
        g_w = r.right - r.left; g_hh = r.bottom - r.top;
        g_visible = IsWindowVisible(g_h) ? 1 : 0;
    }
    if (g_fgAuto) strcpy(fg, "auto");
    else _snprintf(fg, sizeof(fg), "%d,%d,%d", g_fgR, g_fgG, g_fgB);
    f = _wfopen(g_ini, L"wb");
    if (!f) return;
    fprintf(f, "[note]\r\nleft=%d\r\ntop=%d\r\nw=%d\r\nh=%d\r\ntrans=%d\r\ntransver=2\r\nfont=%d\r\ntopmost=%d\r\nlock=%d\r\ntheme=%d\r\nfg=%s\r\nembed=%d\r\nvisible=%d\r\n",
            g_left, g_top, g_w, g_hh, g_trans, g_font, g_topmost, g_lock, g_theme, fg, g_embed, g_visible);
    fclose(f);
    (void)u8; (void)p;
}

/* ---------------- 颜色 ---------------- */
static COLORREF Mix(COLORREF a, COLORREF b, double t)
{
    int r = (int)(GetRValue(a) * (1 - t) + GetRValue(b) * t);
    int g = (int)(GetGValue(a) * (1 - t) + GetGValue(b) * t);
    int bl = (int)(GetBValue(a) * (1 - t) + GetBValue(b) * t);
    return RGB(r, g, bl);
}
static void Colors(void)
{
    const int* th = kTheme[g_theme ? 1 : 0][0];
    const int* tx = kTheme[g_theme ? 1 : 0][1];
    const int* dm = kTheme[g_theme ? 1 : 0][2];
    const int* ln = kTheme[g_theme ? 1 : 0][3];
    const int* sl = kTheme[g_theme ? 1 : 0][4];
    COLORREF bg = RGB(th[0], th[1], th[2]);
    g_text = g_fgAuto ? RGB(tx[0], tx[1], tx[2]) : RGB(g_fgR, g_fgG, g_fgB);
    g_dim  = RGB(dm[0], dm[1], dm[2]);
    g_line = RGB(ln[0], ln[1], ln[2]);
    g_sel  = RGB(sl[0], sl[1], sl[2]);

    /* 背景与桌面均色混合（trans 越大越贴近桌面） */
    {
        HDC dc = GetDC(NULL);
        int i, j, cnt = 0, sr = 0, sg = 0, sb = 0;
        COLORREF desk;
        for (j = 0; j < 5; j++) for (i = 0; i < 7; i++) {
            COLORREF c = GetPixel(dc, g_left + 20 + (g_w - 40) * i / 6, g_top + 40 + (g_hh - 80) * j / 4);
            if (c == CLR_INVALID) continue;
            sr += GetRValue(c); sg += GetGValue(c); sb += GetBValue(c); cnt++;
        }
        ReleaseDC(NULL, dc);
        desk = cnt ? RGB(sr / cnt, sg / cnt, sb / cnt) : RGB(0, 0, 0);
        g_bg = Mix(bg, desk, 1.0 - (g_trans < 0 ? 0 : (g_trans > 100 ? 100 : g_trans)) / 100.0);
    }
    if (g_brBg) DeleteObject(g_brBg);
    g_brBg = CreateSolidBrush(g_bg);
}

/* ---------------- 字体 ---------------- */
static int NDpi(void)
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
    if (dpi < 120) dpi = 120;
    return (int)dpi;
}

static HFONT NFont(int pt, int bold)
{
    LOGFONTW lf;
    int px;
    ZeroMemory(&lf, sizeof(lf));
    px = MulDiv(pt, NDpi(), 72);
    if (px < 8) px = 8;
    lf.lfHeight = -px;
    lf.lfWeight = bold ? FW_BOLD : FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = ANTIALIASED_QUALITY;
    wcscpy(lf.lfFaceName, L"Microsoft YaHei");
    return CreateFontIndirectW(&lf);
}
static void ApplyEditFont(void)
{
    HFONT f = NFont(g_font, 0);
    SendMessageW(g_edit, WM_SETFONT, (WPARAM)f, TRUE);
}

/* ---------------- 数据 ---------------- */
static void LoadText(void)
{
    FILE* f;
    char* buf;
    size_t n;
    wchar_t* wbuf;
    int cch;
    f = _wfopen(g_data, L"rb");
    if (!f) {
        SetWindowTextW(g_edit, kDefaultNote);
        free(g_last); g_last = _wcsdup(kDefaultNote);
        free(g_seen); g_seen = _wcsdup(kDefaultNote);
        g_dirty = FALSE; g_idle = 0;
        UpdateScrollBar();
        return;
    }
    buf = (char*)malloc(1 << 20);
    if (!buf) { fclose(f); return; }
    memset(buf, 0, 1 << 20);
    n = fread(buf, 1, (1 << 20) - 1, f);
    fclose(f);
    buf[n] = 0;
    if (n == 0) {                  /* 清空后回到默认示例文字 */
        SetWindowTextW(g_edit, kDefaultNote);
        free(g_last); g_last = _wcsdup(kDefaultNote);
        free(g_seen); g_seen = _wcsdup(kDefaultNote);
        g_dirty = FALSE; g_idle = 0;
        free(buf);
        UpdateScrollBar();
        return;
    }
    if (n >= 3 && (unsigned char)buf[0] == 0xEF && (unsigned char)buf[1] == 0xBB &&
        (unsigned char)buf[2] == 0xBF) {
        memmove(buf, buf + 3, n - 3);
        n -= 3;
    }
    cch = MultiByteToWideChar(CP_UTF8, 0, buf, (int)n, NULL, 0);
    if (cch <= 0) { free(buf); return; }
    wbuf = (wchar_t*)calloc((size_t)cch + 1, sizeof(wchar_t));
    if (!wbuf) { free(buf); return; }
    MultiByteToWideChar(CP_UTF8, 0, buf, (int)n, wbuf, cch);
    wbuf[cch] = 0;
    SetWindowTextW(g_edit, wbuf);
    free(g_last);
    g_last = _wcsdup(wbuf);
    free(g_seen);
    g_seen = _wcsdup(wbuf);
    g_dirty = FALSE; g_idle = 0;
    free(wbuf); free(buf);
}static wchar_t g_buf[65536];
static void GetEditText(void)
{
    g_buf[0] = 0;
    if (g_edit) SendMessageW(g_edit, WM_GETTEXT, (WPARAM)65536, (LPARAM)g_buf);
}
static void SaveText(void)
{
    FILE* f;
    char* u8;
    int need;

    GetEditText();
    need = (int)wcslen(g_buf) * 4 + 8;
    u8 = (char*)malloc(need);
    if (!u8) return;
    WideCharToMultiByte(CP_UTF8, 0, g_buf, -1, u8, need, NULL, NULL);
    {   /* 落盘前先留一份上一版，避免异常内容把正文覆盖掉 */
        wchar_t bak[MAX_PATH];
        _snwprintf(bak, MAX_PATH, L"%s.bak", g_data);
        CopyFileW(g_data, bak, FALSE);
    }
    f = _wfopen(g_data, L"wb");
    if (f) { fwrite(u8, 1, strlen(u8), f); fclose(f); }
    
    free(g_last);
    g_last = _wcsdup(g_buf);
    free(u8);
    g_dirty = FALSE; g_idle = 0;
}/* 强制把控件内容刷到文本缓冲（编辑中直接读控件即可） */

/* ---------------- 子控件 ---------------- */
static void LayoutEdit(void)
{
    if (!g_edit) return;
    MoveWindow(g_edit, g_pad, g_titleH, g_w - g_pad * 2, g_hh - g_titleH - g_pad, TRUE);
    UpdateScrollBar();
}

/* 内容装得下就不显示竖向滚动条；装不下才出现 */
static void UpdateScrollBar(void)
{
    HDC dc;
    HFONT fnt, old;
    RECT cr, calc;
    int visH, need;
    if (!g_edit) return;
    GetClientRect(g_edit, &cr);
    visH = cr.bottom - 2;
    if (visH < 10) return;
    GetEditText();
    calc.left = 0; calc.top = 0; calc.right = cr.right - 2; calc.bottom = 0;
    dc = GetDC(g_edit);
    fnt = (HFONT)SendMessageW(g_edit, WM_GETFONT, 0, 0);
    old = (HFONT)SelectObject(dc, fnt ? fnt : GetStockObject(DEFAULT_GUI_FONT));
    DrawTextW(dc, g_buf, -1, &calc, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old);
    ReleaseDC(g_edit, dc);
    need = (calc.bottom > visH) ? 1 : 0;
    ShowScrollBar(g_edit, SB_VERT, need);
}

/* ---------------- 绘制 ---------------- */
static void Paint(HDC dc, RECT* rc)
{
    HBRUSH b = CreateSolidBrush(g_bg);
    FillRect(dc, rc, b);
    DeleteObject(b);

    /* 标题条底色（略深一档） */
    {
        RECT tr = { 0, 0, g_w, g_titleH };
        HBRUSH tb = CreateSolidBrush(Mix(g_bg, RGB(0, 0, 0), 0.10));
        FillRect(dc, &tr, tb);
        DeleteObject(tb);
    }
    /* 标题 */
    {
        HFONT f = NFont(11, 1), of;
        RECT tr = { 14, 0, g_w - 96, g_titleH };
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, g_text);
        of = (HFONT)SelectObject(dc, f);
        DrawTextW(dc, NOTE_TITLE, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dc, of);
        DeleteObject(f);
    }
    /* 钉 + 关闭 */
    {
        int x;
        HFONT f = NFont(11, 0), of;
        SetBkMode(dc, TRANSPARENT);
        of = (HFONT)SelectObject(dc, f);
        /* 钉 */
        x = g_w - 72;
        {
            RECT pr = { x, 6, x + 30, g_titleH - 6 };
            if (g_topmost) {
                HBRUSH hb = CreateSolidBrush(RGB(255, 122, 90));
                RECT rr = { x + 2, 8, x + 28, g_titleH - 8 };
                FillRect(dc, &rr, hb);
                DeleteObject(hb);
                SetTextColor(dc, RGB(255, 255, 255));
            } else SetTextColor(dc, g_dim);
            DrawTextW(dc, L"钉", -1, &pr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        /* 关闭 */
        SetTextColor(dc, g_dim);
        {
            RECT xr = { g_w - 34, 6, g_w - 8, g_titleH - 6 };
            DrawTextW(dc, L"✕", -1, &xr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        SelectObject(dc, of);
        DeleteObject(f);
    }
    /* 右下角抓握点 */
    {
        HPEN p = CreatePen(PS_SOLID, 1, g_dim), op;
        int i;
        op = (HPEN)SelectObject(dc, p);
        for (i = 0; i < 3; i++) {
            MoveToEx(dc, g_w - 4 - i * 4, g_hh - 4, NULL);
            LineTo(dc, g_w - 4, g_hh - 4 - i * 4);
        }
        SelectObject(dc, op);
        DeleteObject(p);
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
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    else
        SetWindowPos(g_h, g_topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    /* 调整 Z 序后强制重画，避免刚启动时窗口已显示但内容还是空白 */
    RedrawWindow(g_h, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
}

/* ---------------- 菜单 ---------------- */
static HMENU NoteMenu(void)
{
    HMENU m = CreatePopupMenu();
    HMENU a = CreatePopupMenu();
    HMENU f = CreatePopupMenu();
    static const int kTrans[6] = { 0, 20, 40, 60, 80, 100 };
    static const wchar_t* kTransName[6] = { L"0%（背景全透明，只剩文字）", L"20%", L"40%", L"60%", L"80%", L"100%（实心）" };
    int i;

    if (!m) return NULL;
    AppendMenuW(m, MF_STRING | (IsWindowVisible(g_h) ? MF_CHECKED : 0), FX_CMD_NOTE_TOGGLE, L"显示组件");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);

    for (i = 0; i < 6; i++)
        AppendMenuW(a, MF_STRING | (g_trans == kTrans[i] ? MF_CHECKED : 0), FX_CMD_NOTE_TRANS + i, kTransName[i]);
    AppendMenuW(m, MF_POPUP, (UINT_PTR)a, L"背景透明度");

    AppendMenuW(f, MF_STRING, FX_CMD_NOTE_FONT_UP, L"字号 +1");
    AppendMenuW(f, MF_STRING, FX_CMD_NOTE_FONT_DN, L"字号 -1");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)f, L"字号");

    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING | (g_topmost ? MF_CHECKED : 0), FX_CMD_NOTE_TOPMOST, L"窗口置顶");
    AppendMenuW(m, MF_STRING | (g_lock ? MF_CHECKED : 0), FX_CMD_NOTE_LOCK, L"锁定位置");
    AppendMenuW(m, MF_STRING | (g_embed ? MF_CHECKED : 0), FX_CMD_NOTE_EMBED, L"嵌入桌面");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, FX_CMD_NOTE_SAVE, L"保存");
    AppendMenuW(m, MF_STRING, FX_CMD_NOTE_RESTART, L"重启组件");
    AppendMenuW(m, MF_STRING, FX_CMD_NOTE_QUIT, L"退出组件（托盘里再启动）");
    return m;
}

static void NoteMenuCommand(HWND h, int cmd)
{
    static const int kTrans[6] = { 0, 20, 40, 60, 80, 100 };
    if (cmd >= FX_CMD_NOTE_TRANS && cmd <= FX_CMD_NOTE_TRANS + 5) {
        g_trans = kTrans[cmd - FX_CMD_NOTE_TRANS];
    } else switch (cmd) {
    case FX_CMD_NOTE_TOGGLE:
        g_visible = IsWindowVisible(h) ? 0 : 1;
        if (g_visible) {
            ShowWindow(h, SW_SHOWNOACTIVATE);
            UpdateWindow(h);
        } else {
            ShowWindow(h, SW_HIDE);
        }
        CfgSave();
        return;
    case FX_CMD_NOTE_FONT_UP: if (g_font < 40) g_font++; ApplyEditFont(); break;
    case FX_CMD_NOTE_FONT_DN: if (g_font > 8) g_font--; ApplyEditFont(); break;
    case FX_CMD_NOTE_TOPMOST:
        g_topmost = !g_topmost;
        SetWindowPos(h, g_topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        break;
    case FX_CMD_NOTE_LOCK: g_lock = !g_lock; break;
    case FX_CMD_NOTE_EMBED:
        g_embed = !g_embed;
        if (g_embed) g_topmost = 0;
        ApplyEmbed();
        break;
    case FX_CMD_NOTE_SAVE: SaveText(); CfgSave(); return;
    case FX_CMD_NOTE_RESTART: SaveText(); CfgSave(); SuiteCommand(FX_ID_NOTE_RESTART); return;
    case FX_CMD_NOTE_QUIT:    SaveText(); CfgSave(); SuiteCommand(FX_ID_NOTE_QUIT); return;
    default: return;
    }
    Colors();
    InvalidateRect(h, NULL, TRUE);
    CfgSave();
}

static void PopupMenu(void)
{
    HMENU m = NoteMenu();
    POINT pt;
    if (!m) return;
    GetCursorPos(&pt);
    TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, 0, g_h, NULL);
    DestroyMenu(m);
}

/* 内嵌编辑框把右键转给便签本体：正文区也能弹出菜单 */
static LRESULT CALLBACK EditCtxProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref)
{
    (void)h; (void)w; (void)l; (void)id; (void)ref;
    if (m == WM_RBUTTONUP || m == WM_CONTEXTMENU) {
        if (!g_lock) PopupMenu();
        return 0;
    }
    return DefSubclassProc(h, m, w, l);
}

/* ---------------- 窗口过程 ---------------- */
static LRESULT CALLBACK NoteProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        g_h = h;
        g_edit = CreateWindowExW(0, L"EDIT", NULL,
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_NOHIDESEL | ES_WANTRETURN,
            g_pad, g_titleH, g_w - g_pad * 2, g_hh - g_titleH - g_pad,
            h, (HMENU)1, g_hi, NULL);
        SetWindowSubclass(g_edit, EditCtxProc, 1, 0);
        ApplyEditFont();
        LoadText();
        SetTimer(h, 1, 1000, NULL);
        return 0;

    case WM_DISPLAYCHANGE:
        if (g_visible) {
            ApplyEmbed();
            ShowWindow(h, SW_SHOWNOACTIVATE);
            RedrawWindow(h, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
        }
        return 0;

    case WM_SIZE:
        LayoutEdit();
        UpdateScrollBar();
        {
            HRGN rgn = CreateRoundRectRgn(0, 0, g_w + 1, g_hh + 1, 16, 16);
            SetWindowRgn(h, rgn, TRUE);   /* 系统接管 rgn 所有权 */
        }
        InvalidateRect(h, NULL, TRUE);
        return 0;

    case WM_PAINT:
        {
            PAINTSTRUCT ps;
            RECT rc;
            HDC dc = BeginPaint(h, &ps);
            GetClientRect(h, &rc);
            Paint(dc, &rc);
            EndPaint(h, &ps);
        }
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC:
        {
            HDC dc = (HDC)wp;
            SetTextColor(dc, g_text);
            SetBkColor(dc, g_bg);
            return (LRESULT)g_brBg;
        }

    case WM_COMMAND:
        if (LOWORD(wp) >= FX_CMD_NOTE_TOGGLE && LOWORD(wp) < FX_CMD_NOTE_MAX) {
            NoteMenuCommand(h, LOWORD(wp));
            return 0;
        }
        if (LOWORD(wp) == 1 && HIWORD(wp) == EN_CHANGE) { g_dirty = TRUE; UpdateScrollBar(); }
        return 0;

    case FX_WM_GETCOMPMENU:
        return (LRESULT)NoteMenu();

    case WM_TIMER:
        if (wp == 2) {
            KillTimer(h, 2);
            if (g_visible) {
                ApplyEmbed();
                ShowWindow(h, SW_SHOWNOACTIVATE);
                RedrawWindow(h, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
            }
            return 0;
        }
        if (wp == 1) {
            int changed = 0;
            GetEditText();
            UpdateScrollBar();
            if (!g_seen || wcscmp(g_buf, g_seen) != 0) {
                free(g_seen);
                g_seen = _wcsdup(g_buf);
                changed = 1;
            }
            if (changed) { g_dirty = TRUE; g_idle = 0; }
            else if (g_dirty) g_idle++;
            if (g_dirty && g_idle >= 3) SaveText();
        }
        return 0;
    case WM_LBUTTONDOWN:
        {
            POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            if (g_lock) return 0;
            /* 右下拉伸 */
            if (p.x >= g_w - GRIP && p.y >= g_hh - GRIP) {
                g_resizing = TRUE;
                g_dragPt = p;
                GetWindowRect(h, &g_dragRect);
                SetCapture(h);
                return 0;
            }
            if (p.y < g_titleH) {
                /* 关闭 */
                if (p.x >= g_w - 34) {
                    KillTimer(h, 1);
                    SaveText(); CfgSave();
                    ShowWindow(h, SW_HIDE);
                    return 0;
                }
                /* 置顶 */
                if (p.x >= g_w - 72 && p.x <= g_w - 42) {
                    g_topmost = !g_topmost;
                    SetWindowPos(h, g_topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                    CfgSave();
                    InvalidateRect(h, NULL, TRUE);
                    return 0;
                }
                /* 拖动 */
                ReleaseCapture();
                SendMessageW(h, WM_NCLBUTTONDOWN, HTCAPTION, 0);
                return 0;
            }
        }
        return 0;

    case WM_MOUSEMOVE:
        if (g_resizing && (wp & MK_LBUTTON)) {
            POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            int nw = g_dragRect.right - g_dragRect.left + (p.x - g_dragPt.x);
            int nh = g_dragRect.bottom - g_dragRect.top + (p.y - g_dragPt.y);
            if (nw < 240) nw = 240;
            if (nh < 180) nh = 180;
            g_w = nw; g_hh = nh;
            SetWindowPos(h, NULL, 0, 0, nw, nh, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            LayoutEdit();
            return 0;
        }
        if (!g_lock && GET_X_LPARAM(lp) >= g_w - GRIP && GET_Y_LPARAM(lp) >= g_hh - GRIP)
            SetCursor(LoadCursorW(NULL, IDC_SIZENWSE));
        return 0;

    case WM_LBUTTONUP:
        if (g_resizing) {
            g_resizing = FALSE;
            ReleaseCapture();
            CfgSave();
            InvalidateRect(h, NULL, TRUE);
        }
        return 0;

    case WM_SETCURSOR:
        {
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(h, &p);
            if (!g_lock && p.x >= g_w - GRIP && p.y >= g_hh - GRIP) {
                SetCursor(LoadCursorW(NULL, IDC_SIZENWSE));
                return TRUE;
            }
        }
        break;

    case WM_RBUTTONUP:
        if (!g_lock) { PopupMenu(); InvalidateRect(h, NULL, TRUE); }
        return 0;

    case WM_MOVE:
        return 0;

    case 0x8301:            /* 托盘菜单：切换嵌入桌面 */
        g_embed = !g_embed; if (g_embed) g_topmost = 0;
        ApplyEmbed(); CfgSave();
        return 0;

    case WM_CLOSE:
        SaveText(); CfgSave();
        ShowWindow(h, SW_HIDE);
        return 0;

    case WM_DESTROY:
        g_h = NULL;
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

/* ---------------- 对外接口 ---------------- */
BOOL NoteAlive(void) { return g_h != NULL && IsWindow(g_h); }

static BOOL RegisterNoteClass(void)
{
    static BOOL reg = FALSE;
    WNDCLASSEXW wc;
    if (reg) return TRUE;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = NoteProc;
    wc.hInstance = g_hi;
    wc.lpszClassName = NOTE_CLASS;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hIcon = LoadIconW(g_hi, MAKEINTRESOURCEW(1));
    if (!RegisterClassExW(&wc)) return FALSE;
    reg = TRUE;
    return TRUE;
}

HWND NoteCreate(HINSTANCE hi, const wchar_t* root)
{
    SYSTEMTIME st;
    (void)st;

    if (NoteAlive()) { ShowWindow(g_h, SW_SHOWNOACTIVATE); return g_h; }

    g_hi = hi;
    if (root && root[0]) {
        wcscpy(g_root, root);
        _snwprintf(g_ini, MAX_PATH, L"%s\\便签.ini", g_root);
        _snwprintf(g_data, MAX_PATH, L"%s\\便签.txt", g_root);
    } else {
        wchar_t exe[MAX_PATH];
        wchar_t* p;
        GetModuleFileNameW(NULL, exe, MAX_PATH);
        p = wcsrchr(exe, L'\\');
        if (p) *p = 0;
        wcscpy(g_root, exe);
        _snwprintf(g_ini, MAX_PATH, L"%s\\便签.ini", g_root);
        _snwprintf(g_data, MAX_PATH, L"%s\\便签.txt", g_root);
    }
    CfgLoad();
    Colors();

    if (!RegisterNoteClass()) return NULL;

    g_h = CreateWindowExW(WS_EX_TOOLWINDOW | ((g_topmost && !g_embed) ? WS_EX_TOPMOST : 0),
        NOTE_CLASS, NOTE_TITLE, WS_POPUP | WS_CLIPCHILDREN,
        g_left, g_top, g_w, g_hh, NULL, NULL, g_hi, NULL);
    if (!g_h) return NULL;

    LayoutEdit();
    ApplyEditFont();
    {
        HRGN rgn = CreateRoundRectRgn(0, 0, g_w + 1, g_hh + 1, 16, 16);
        SetWindowRgn(g_h, rgn, TRUE);
    }
    /* 先摆好 Z 序再显示：否则窗口先画一遍、再被压到桌面层，看起来就是“不显示，点一下才出来” */
    if (g_embed) ApplyEmbed();
    if (g_visible) {
        ShowWindow(g_h, SW_SHOWNOACTIVATE);
        RedrawWindow(g_h, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
        SetTimer(g_h, 2, 600, NULL);   /* 等桌面完成初始化后再摆一次 Z 序并重画 */
    } else {
        ShowWindow(g_h, SW_HIDE);
    }
    return g_h;
}

void NoteShow(void)
{
    if (!NoteAlive()) return;
    g_visible = 1;
    ShowWindow(g_h, SW_SHOWNOACTIVATE);
    if (g_embed) ApplyEmbed();
    RedrawWindow(g_h, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    CfgSave();
}
void NoteHide(void)
{
    if (!NoteAlive()) return;
    g_visible = 0;
    SaveText();
    ShowWindow(g_h, SW_HIDE);
    CfgSave();
}
void NoteQuit(void)
{
    if (!NoteAlive()) return;
    SaveText(); CfgSave();
    DestroyWindow(g_h);
    g_h = NULL;
}
BOOL NoteVisible(void) { return NoteAlive() && IsWindowVisible(g_h); }
void NoteSaveNow(void) { if (NoteAlive() && g_dirty) SaveText(); }
