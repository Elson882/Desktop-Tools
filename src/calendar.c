/*
 * 桌面月历 · 原生 C 版（GDI 自绘 + 分层窗口）
 * ================================================================
 * 版式 / 配色 / 透明度 / 农历 与原 PowerShell 版保持一致；
 * 保留 0x8001~0x800B 消息协议（与 桌面组件套件.exe 对接）。
 * 已实现：网格绘制（日号/农历/节气/中外节日/休班标记/今日/备忘录描边预留）、
 *         箭头翻月、拖动、右下缩放、锁定、鼠标穿透、嵌入桌面、ini 持久化。
 */
#define UNICODE
#define _UNICODE
#define WINVER 0x0601
#define _WIN32_WINNT 0x0601

#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <math.h>

#include "lunar_table.h"
#include "suitemenu.h"
#include "layout.h"

#define APP_NAME L"桌面月历"

/* ---------------- 配色（ARGB） ---------------- */
#define A(r,g,b) ((unsigned int)(0xFF000000u | ((unsigned int)(r)<<16) | ((unsigned int)(g)<<8) | (unsigned int)(b)))
#define C_BG      A(26,30,38)
#define C_TEXT    A(235,240,250)
#define C_DIM     A(130,140,158)
#define C_LUNAR   A(160,172,194)
#define C_TERM    A(120,205,255)
#define C_FEST    A(255,200,90)
#define C_WEEKEND A(255,135,135)
#define C_TODAYBG A(72,104,160)
#define C_LINE    A(70,78,94)
#define C_DAYNUM  A(105,175,255)
#define C_WORLD   A(198,168,255)
#define C_OFFTAG  A(66,185,138)
#define C_WORKTAG A(232,138,72)

/* 遥控消息 */
#define CAL_MGR    0x8001
#define CAL_ALERT  0x8002
#include <time.h>
#define C_NOTEON   A(255,122,90)
#define C_NOTEDONE A(168,148,138)
#define C_CARD_BG  AC(248,30,34,42)
#define C_CARD_BR  AC(215,96,108,130)
#define C_TITLE    A(255,138,101)
#define C_BODY     A(232,238,248)
#define C_BTN      A(255,122,90)
#define CARD_W     480
#define AC(a,r,g,b) ((unsigned int)(((unsigned)a) << 24) | (((unsigned)r) << 16) | (((unsigned)g) << 8) | (unsigned)b)
static void MgrShow(void);
static void CardShowReminder(void);
static void CardShowError(int year);
static void HoverHide(void);
static void HoverTo(int serial);
static void HoverDraw(int serial);
static void HolStart(void);
static void HolStopNow(void);
static int SerialAtPoint(POINT pt);
static int NoteAnyOn(int serial);
static int NoteUnreadOn(int serial);
static void ApplyLayout(void);
static void LoadHolidays(int year);
static int Ymd2Serial(int y, int m, int d);
static void NotesSave(void);
static void NotePush(int serial, int ack, const wchar_t* text);
static HWND g_crd;
static int g_crdSilenced;
typedef void (*PxFn)(void* ctx, int x, int y, unsigned int argb);
static void StrokeRoundCore(int x0, int y0, int w, int h, double r, double th, unsigned int argb, PxFn fn, void* ctx);
static void PxCal(void* c, int x, int y, unsigned int a);
static void PxSurf(void* c, int x, int y, unsigned int a);
static LRESULT CALLBACK HovProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);
static LRESULT CALLBACK CardProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);
static LRESULT CALLBACK MgrProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);
#define CAL_MOUSE  0x8003
#define CAL_LOCK   0x8004
#define CAL_EMBED  0x8005
#define CAL_TODAY  0x8006
#define CAL_PREV   0x8007
#define CAL_NEXT   0x8008
#define CAL_HIDE   0x8009
#define CAL_SHOW   0x800A
#define CAL_QUIT   0x800B

/* ---------------- 全局 ---------------- */
static wchar_t g_root[MAX_PATH];
static wchar_t g_ini[MAX_PATH];
static HWND g_hwnd;
static const wchar_t* g_fontName = L"Microsoft YaHei";

static unsigned char* g_pix;    /* 顶层 32bpp 底图（top-down） */
static int g_pixW, g_pixH, g_pixStride;
static HDC g_dcMem; static HBITMAP g_hbm; static HGDIOBJ g_hbmOld;

static unsigned char* g_mask;   /* 文字蒙版缓冲 */
static HDC g_maskDc; static HBITMAP g_maskBm; static HGDIOBJ g_maskOld;

static int g_trans = 100, g_transVer = 0, g_lock = 0, g_mouse = 0, g_embed = 0, g_visible = 1;
static int g_cfgW = 380;
static int g_left = -1, g_top = -1;

static int g_y, g_m;
static int g_tY, g_tM, g_tD;
static int g_dragging, g_dragMoved, g_resizing;
static POINT g_pt0; static RECT g_rc0;

static RECT g_zonePrev, g_zoneNext;

typedef struct { int pad, innerW, headerH, weekH, gridTop, gridLeft, cellW, cellH, rows, height, alpha; } Layout;
static Layout g_L;

/* 假期数据 */
typedef struct { int serial; int off; int first; wchar_t name[40]; } Hol;
static Hol g_hol[400];
static int g_holCount, g_holYear = -1;

/* ================================================================
 * 日期工具（天序号原点 1901-01-01）
 * ================================================================ */
static int IsLeapYear(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
static int DaysInMonth(int y, int m)
{
    static const int d[12] = { 31,28,31,30,31,30,31,31,30,31,30,31 };
    if (m == 2 && IsLeapYear(y)) return 29;
    return d[m - 1];
}
static int Ymd2Serial(int y, int m, int d)
{
    int i, n = 0;
    if (y < 1901) y = 1901;
    for (i = 1901; i < y; i++) n += IsLeapYear(i) ? 366 : 365;
    for (i = 1; i < m; i++) n += DaysInMonth(y, i);
    return n + d - 1;
}
static void Serial2Ymd(int s, int* y, int* m, int* d)
{
    int yy = 1901;
    while (s >= (IsLeapYear(yy) ? 366 : 365)) { s -= IsLeapYear(yy) ? 366 : 365; yy++; }
    *y = yy; *m = 1;
    while (s >= DaysInMonth(yy, *m)) { s -= DaysInMonth(yy, *m); (*m)++; }
    *d = s + 1;
}
/* 0=周日 ... 6=周六（1901-01-01 周二） */
static int WeekdayOf(int s) { return (s + 2) % 7; }

/* ================================================================
 * 农历
 * ================================================================ */
typedef struct { int lyear, lmonth, lday, leap; } LunarDate;

static int LunarIndex(int s)
{
    int lo = 0, hi = LUNAR_YEARS - 1, mid;
    while (lo <= hi) {
        mid = (lo + hi) / 2;
        if (g_lunar[mid].ny <= s) {
            if (mid == LUNAR_YEARS - 1 || g_lunar[mid + 1].ny > s) return mid;
            lo = mid + 1;
        } else hi = mid - 1;
    }
    return -1;
}

static int LunarOf(int s, LunarDate* ld)
{
    int li = LunarIndex(s), left, acc = 0, raw;
    const LunarYear* ly;
    if (li < 0) return 0;
    ly = &g_lunar[li];
    left = s - ly->ny;
    for (raw = 0; raw < ly->nm; raw++) {
        if (left < acc + ly->d[raw]) break;
        acc += ly->d[raw];
    }
    if (raw >= ly->nm) return 0;
    ld->lday = left - acc + 1;
    ld->lyear = 1901 + li;
    ld->leap = (ly->leap > 0 && raw + 1 == ly->leap) ? 1 : 0;
    ld->lmonth = (ly->leap > 0 && raw + 1 > ly->leap) ? raw : raw + 1;
    return 1;
}

static const wchar_t* kLunarDay[31] = {
    L"", L"初一",L"初二",L"初三",L"初四",L"初五",L"初六",L"初七",L"初八",L"初九",L"初十",
    L"十一",L"十二",L"十三",L"十四",L"十五",L"十六",L"十七",L"十八",L"十九",L"二十",
    L"廿一",L"廿二",L"廿三",L"廿四",L"廿五",L"廿六",L"廿七",L"廿八",L"廿九",L"三十"
};
static const wchar_t* kLunarMonth[13] = {
    L"", L"正",L"二",L"三",L"四",L"五",L"六",L"七",L"八",L"九",L"十",L"冬",L"腊"
};

/* 干支 / 生肖（1901 辛丑 牛） */
static const wchar_t* kGan[10] = { L"甲",L"乙",L"丙",L"丁",L"戊",L"己",L"庚",L"辛",L"壬",L"癸" };
static const wchar_t* kZhi[12] = { L"子",L"丑",L"寅",L"卯",L"辰",L"巳",L"午",L"未",L"申",L"酉",L"戌",L"亥" };
static const wchar_t* kZodiac[12] = { L"鼠",L"牛",L"虎",L"兔",L"龙",L"蛇",L"马",L"羊",L"猴",L"鸡",L"狗",L"猪" };

/* ================================================================
 * 二十四节气
 * ================================================================ */
static const int kTermMin[24] = {
    0,21208,42467,63836,85337,107014,128867,150921,173149,195551,218072,240693,
    263343,285989,308563,331033,353350,375494,397447,419210,440795,462224,483532,504758
};
static const wchar_t* kTermName[24] = {
    L"小寒",L"大寒",L"立春",L"雨水",L"惊蛰",L"春分",L"清明",L"谷雨",
    L"立夏",L"小满",L"芒种",L"夏至",L"小暑",L"大暑",L"立秋",L"处暑",
    L"白露",L"秋分",L"寒露",L"霜降",L"立冬",L"小雪",L"大雪",L"冬至"
};

/* 该年第 n 个节气（0=小寒）对应的天序号 */
static int TermSerial(int year, int n)
{
    double base;                       /* 1900-01-06 02:05 北京时间 */
    double days;
    base = -360.0 + (2*3600 + 5*60) / 86400.0;   /* 1900-01-06 02:05 距 1901-01-01 为 -360 天 */
    days = (31556925974.7 * (year - 1900) + (double)kTermMin[n] * 60000.0) / 86400000.0;
    return (int)floor(base + days + 0.5);
}

/* 某天的节气名，没有返回 NULL */
static const wchar_t* JieQiOf(int s, int y)
{
    int n, v;
    for (n = 0; n < 24; n++) {
        v = TermSerial(y, n);
        if (v == s) return kTermName[n];
        if (v > s) break;
    }
    (void)y;
    return NULL;
}

/* ================================================================
 * 节日
 * ================================================================ */
typedef struct { int m, d; const wchar_t* name; } Fest;
static const Fest kSolarFest[] = {
    {1,1,L"元旦"},{2,14,L"情人节"},{3,8,L"妇女节"},{3,12,L"植树节"},
    {4,1,L"愚人节"},{5,1,L"劳动节"},{5,4,L"青年节"},{6,1,L"儿童节"},
    {7,1,L"建党节"},{8,1,L"建军节"},{10,1,L"国庆节"},{12,24,L"平安夜"},{12,25,L"圣诞节"}
};
static const Fest kLunarFest[] = {
    {1,1,L"春节"},{1,15,L"元宵"},{2,2,L"龙抬头"},{5,5,L"端午"},
    {7,7,L"七夕"},{7,15,L"中元"},{8,15,L"中秋"},{9,9,L"重阳"},
    {12,8,L"腊八"},{12,23,L"小年"}
};

/* 复活节（格里高利算法） */
static int EasterSerial(int y)
{
    int a = y % 19, b = y / 100, c = y % 100, d = b / 4, e = b % 4;
    int f = (b + 8) / 25, g = (b - f + 1) / 3;
    int h = (19 * a + b - d - g + 15) % 30;
    int i = c / 4, k = c % 4;
    int l = (32 + 2 * e + 2 * i - h - k) % 7;
    int m = (a + 11 * h + 22 * l) / 451;
    int month = (h + l - 7 * m + 114) / 31;
    int day = ((h + l - 7 * m + 114) % 31) + 1;
    return Ymd2Serial(y, month, day);
}

/* 某月第 nth 个 weekday（0=周日） */
static int NthWeekdaySerial(int y, int m, int weekday, int nth)
{
    int s = Ymd2Serial(y, m, 1), w = WeekdayOf(s);
    int first = s + ((weekday - w + 7) % 7);
    return first + (nth - 1) * 7;
}

static const wchar_t* WorldFestOf(int s, int y, int m, int d)
{
    if (s == EasterSerial(y)) return L"复活节";
    if (m == 5 && s == NthWeekdaySerial(y, 5, 0, 2)) return L"母亲节";
    if (m == 6 && s == NthWeekdaySerial(y, 6, 0, 3)) return L"父亲节";
    if (m == 11 && s == NthWeekdaySerial(y, 11, 4, 4)) return L"感恩节";
    if (m == 10 && s == NthWeekdaySerial(y, 10, 1, 2)) return L"哥伦布日";
    if (m == 2 && s == NthWeekdaySerial(y, 2, 1, 3)) return L"总统日";
    (void)d;
    return NULL;
}

/* ================================================================
 * 假期数据（假期数据\YYYY.json，holiday-cn 结构）
 * ================================================================ */
static void LoadHolidays(int year)
{
    wchar_t path[MAX_PATH]; char* buf;
    FILE* fp;
    int n;
    g_holCount = 0;
    g_holYear = year;
    _snwprintf(path, MAX_PATH, L"%s\\假期数据\\%d.json", g_root, year);
    fp = _wfopen(path, L"rb");
    if (!fp) return;
    buf = (char*)malloc(1 << 20);
    if (!buf) { fclose(fp); return; }
    n = (int)fread(buf, 1, (1 << 20) - 1, fp);
    fclose(fp);
    if (n <= 0) { free(buf); return; }
    buf[n] = 0;

    {
        char* p = buf;
        while ((p = strstr(p, "\"date\"")) != NULL && g_holCount < 400) {
            char* q = strchr(p, '}');
            char date[24] = {0} ; wchar_t name[40] = {0};
            char* dp; char* np; char* op;
            int off = -1, i = 0;
            if (!q) break;
            dp = strstr(p, "\"date\"");
            if (dp && dp < q) {
                dp = strchr(dp, ':');
                if (dp) { dp = strchr(dp, '"'); if (dp) { dp++; while (*dp && *dp != '"' && i < 23) date[i++] = *dp++; } }
            }
            np = strstr(p, "\"name\"");
            if (np && np < q) {
                np = strchr(np, ':');
                if (np) { np = strchr(np, '"'); if (np) { char t[80]; int j = 0; np++;
                    while (*np && *np != '"' && j < 79) t[j++] = *np++;
                    t[j] = 0; MultiByteToWideChar(CP_UTF8, 0, t, -1, name, 40); } }
            }
            op = strstr(p, "\"isOffDay\"");
            if (op && op < q) { op = strchr(op, ':'); if (op) { op++; while (*op==' ') op++; off = (*op=='t') ? 1 : 0; } }
            if (date[0] && off >= 0) {
                int yy, mm, dd;
                if (sscanf(date, "%d-%d-%d", &yy, &mm, &dd) == 3) {
                    g_hol[g_holCount].serial = Ymd2Serial(yy, mm, dd);
                    g_hol[g_holCount].off = off;
                    wcscpy(g_hol[g_holCount].name, name);
                    g_hol[g_holCount].first = 1;
                    g_holCount++;
                }
            }
            p = q + 1;
        }
    }
    /* 首日判定：前一天不是同名的同类假期 */
    for (n = 0; n < g_holCount; n++) {
        int k, prevFound = 0;
        for (k = 0; k < g_holCount; k++) {
            if (g_hol[k].serial == g_hol[n].serial - 1 && g_hol[k].off == g_hol[n].off
                && wcscmp(g_hol[k].name, g_hol[n].name) == 0) { prevFound = 1; break; }
        }
        g_hol[n].first = prevFound ? 0 : 1;
    }
    free(buf);
}

static Hol* FindHoliday(int serial)
{
    int i;
    for (i = 0; i < g_holCount; i++) if (g_hol[i].serial == serial) return &g_hol[i];
    return NULL;
}

/* ================================================================
 * 版式
 * ================================================================ */
static int R(double v) { return (int)floor(v + 0.5); }

static void CalcLayout(int w, int rows)
{
    g_L.pad      = (int)fmax(4, R(w * 0.0135));      /* 四周留白收窄 */
    g_L.innerW   = w - g_L.pad * 2;
    g_L.headerH  = (int)fmax(34, R(w * 0.1180));
    g_L.weekH    = (int)fmax(15, R(w * 0.0405));
    g_L.cellW    = g_L.innerW / 7.0;                  /* 网格铺满可用宽度 */
    g_L.gridLeft = g_L.pad;
    g_L.cellH    = R(g_L.cellW * 0.760);
    g_L.gridTop  = g_L.pad + g_L.headerH + g_L.weekH;
    g_L.rows    = rows;
    g_L.height  = R(g_L.gridTop + rows * g_L.cellH + g_L.pad * 0.8);
    g_L.alpha   = (int)((g_trans < 0 ? 0 : (g_trans > 100 ? 100 : g_trans)) * 2.55);
    /* 分层窗口的鼠标命中按像素 alpha 判断：全透明背景会让点击穿透到桌面，
     * 箭头/日期区域看起来在窗口里，实际收不到 WM_LBUTTONDOWN。
     * 保留 1/255 的输入底，肉眼不可见，但整块窗口都能接收点击。 */
    if (g_L.alpha < 1) g_L.alpha = 1;
}

/* ================================================================
 * 像素工具
 * ================================================================ */
static void Blend(int x, int y, unsigned int argb)
{
    unsigned int sa = (argb >> 24) & 0xFF;
    unsigned char* p;
    if (x < 0 || y < 0 || x >= g_pixW || y >= g_pixH || sa == 0) return;
    p = g_pix + y * g_pixStride + x * 4;
    if (sa >= 255) {
        p[0] = (unsigned char)(argb & 0xFF);
        p[1] = (unsigned char)((argb >> 8) & 0xFF);
        p[2] = (unsigned char)((argb >> 16) & 0xFF);
        p[3] = 255;
        return;
    }
    {
        int da = p[3];
        int a = sa;
        int outA = a + da * (255 - a) / 255;
        int sr = (argb >> 16) & 0xFF, sg = (argb >> 8) & 0xFF, sb = argb & 0xFF;
        int dr = p[2], dg = p[1], db = p[0];
        int r = (sr * a + dr * da * (255 - a) / 255) / (outA ? outA : 1);
        int g = (sg * a + dg * da * (255 - a) / 255) / (outA ? outA : 1);
        int b = (sb * a + db * da * (255 - a) / 255) / (outA ? outA : 1);
        p[0] = (unsigned char)b; p[1] = (unsigned char)g; p[2] = (unsigned char)r; p[3] = (unsigned char)outA;
    }
}

static void ClearBuf(void)
{
    memset(g_pix, 0, (size_t)g_pixStride * g_pixH);
}

/* 圆角矩形填充：圆弧区 4x4 超采样，直边区直接铺，边缘干净不起毛刺 */
static void FillRoundRect(int x, int y, int w, int h, int r, unsigned int argb)
{
    int i, j, si, sj;
    double rr, halfW, halfH, alpha;
    if (w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    rr = (double)r;
    halfW = w / 2.0;
    halfH = h / 2.0;
    alpha = (double)((argb >> 24) & 0xFFu);

    for (j = 0; j < h; j++) {
        /* 中间直边行：整行满覆盖 */
        if (j >= r && j < h - r) {
            for (i = 0; i < w; i++) Blend(x + i, y + j, argb);
            continue;
        }
        for (i = 0; i < w; i++) {
            double cov = 0.0;
            if (i >= r && i < w - r) {
                /* 圆弧之外的中段：上下边缘是水平直线，整像素满覆盖 */
                cov = 1.0;
            } else {
                for (sj = 0; sj < 4; sj++) {
                    for (si = 0; si < 4; si++) {
                        double px = (double)i + (si + 0.5) / 4.0;
                        double py = (double)j + (sj + 0.5) / 4.0;
                        double dx = fabs(px - halfW) - (halfW - rr);
                        double dy2 = fabs(py - halfH) - (halfH - rr);
                        double dist;
                        if (dx < 0) dx = 0;
                        if (dy2 < 0) dy2 = 0;
                        dist = sqrt(dx * dx + dy2 * dy2) - rr;
                        if (dist <= 0) cov += 0.0625;
                    }
                }
            }
            if (cov <= 0) continue;
            if (cov > 1) cov = 1;
            Blend(x + i, y + j, (argb & 0x00FFFFFFu) | ((unsigned int)(alpha * cov) << 24));
        }
    }
}
/* 设置字体 */
static int WinDpi(void)
{
    typedef UINT (WINAPI* PFN_GetDpiForWindow)(HWND);
    PFN_GetDpiForWindow fn = NULL;
    FARPROC raw = GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    UINT dpi = 0;
    if (raw) memcpy(&fn, &raw, sizeof(raw));
    if (fn && g_hwnd) dpi = fn(g_hwnd);
    if (dpi < 72 || dpi > 480) {
        HDC dc = GetDC(NULL);
        dpi = dc ? (UINT)GetDeviceCaps(dc, LOGPIXELSY) : 96;
        if (dc) ReleaseDC(NULL, dc);
    }
    if (dpi < 72 || dpi > 480) dpi = 96;
    return (int)dpi;
}

static HFONT MakeFont(int px, int bold)
{
    if (px < 6) px = 6;
    return CreateFontW(-px, 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, g_fontName);
}

/* 文字绘制：GDI 出灰阶蒙版 → 混色到 g_pix。
   align: 0 左, 1 居中, 2 右；返回绘制宽度 */
static int TextAt(int x, int y, int px, int bold, unsigned int color,
                  const wchar_t* s, int align, int maxW)
{
    HFONT f, of;
    SIZE sz;
    int tw, th, dx, dy, i, j;
    if (!s || !*s) return 0;
    f = MakeFont(px, bold);
    of = (HFONT)SelectObject(g_maskDc, f);
    GetTextExtentPoint32W(g_maskDc, s, (int)wcslen(s), &sz);
    tw = sz.cx; th = sz.cy;
    SelectObject(g_maskDc, of);
    DeleteObject(f);

    if (maxW > 0 && tw > maxW) return tw;   /* 超宽不绘制（由调用方裁剪字号） */

    dx = x; if (align == 1) dx = x - tw / 2; else if (align == 2) dx = x - tw;
    dy = y - th / 2;

    if (dx < -tw || dy < -th || dx > g_pixW || dy > g_pixH) return tw;

    /* 清蒙版区（黑） */
    {
        int cx0 = dx - 1, cy0 = dy - 1, cw = tw + 4, ch = th + 4;
        int cl = cx0 < 0 ? 0 : cx0, ct = cy0 < 0 ? 0 : cy0;
        int cr = cx0 + cw > g_pixW ? g_pixW : cx0 + cw;
        int cb = cy0 + ch > g_pixH ? g_pixH : cy0 + ch;
        if (cl < cr && ct < cb)
            PatBlt(g_maskDc, cl, ct, cr - cl, cb - ct, BLACKNESS);
    }

    f = MakeFont(px, bold);
    of = (HFONT)SelectObject(g_maskDc, f);
    SetBkMode(g_maskDc, TRANSPARENT);
    SetTextColor(g_maskDc, RGB(255, 255, 255));
    TextOutW(g_maskDc, dx, dy, s, (int)wcslen(s));
    SelectObject(g_maskDc, of);
    DeleteObject(f);

    for (j = 0; j < th; j++) {
        int yy = dy + j;
        if (yy < 0 || yy >= g_pixH) continue;
        for (i = 0; i < tw; i++) {
            int xx = dx + i;
            unsigned char lum;
            if (xx < 0 || xx >= g_pixW) continue;
            lum = g_mask[(size_t)yy * g_pixStride + (size_t)xx * 4];  /* B 通道即灰阶 */
            if (!lum) continue;
            Blend(xx, yy, (color & 0x00FFFFFFu) | ((unsigned int)(((color >> 24) & 0xFF) * lum / 255) << 24));
        }
    }
    return tw;
}

/* ================================================================
 * 日期标签
 * ================================================================ */
typedef struct { const wchar_t* text; unsigned int color; } Label;

/* 计算某天的标签（按优先级） */
static void DayLabel(int serial, int yy, int mm, int dd, Hol* h, Label* out)
{
    LunarDate ld; int has;
    const wchar_t* q = NULL;
    static wchar_t buf[64];
    out->text = NULL; out->color = C_LUNAR;

    if (h && h->first && h->name[0]) { out->text = h->name; out->color = C_FEST; return; }

    has = LunarOf(serial, &ld);
    q = JieQiOf(serial, yy);
    if (q) { out->text = q; out->color = C_TERM; return; }

    if (has) {
        int k;
        for (k = 0; k < (int)(sizeof(kLunarFest)/sizeof(kLunarFest[0])); k++) {
            if (ld.leap) continue;
            if (kLunarFest[k].m == ld.lmonth && kLunarFest[k].d == ld.lday) {
                out->text = kLunarFest[k].name; out->color = C_FEST; return;
            }
        }
        /* 除夕：二月前的最后一天（lmonth=12 且为该月最后一天） */
        if (!ld.leap && ld.lmonth == 12) {
            LunarDate nx;
            if (LunarOf(serial + 1, &nx) && nx.lmonth == 1 && nx.lday == 1) {
                out->text = L"除夕"; out->color = C_FEST; return;
            }
        }
    }

    {
        int k;
        for (k = 0; k < (int)(sizeof(kSolarFest)/sizeof(kSolarFest[0])); k++)
            if (kSolarFest[k].m == mm && kSolarFest[k].d == dd) {
                out->text = kSolarFest[k].name; out->color = C_WORLD; return;
            }
    }
    {
        const wchar_t* w = WorldFestOf(serial, yy, mm, dd);
        if (w) { out->text = w; out->color = C_WORLD; return; }
    }
    if (has) {
        if (ld.lday == 1) {
            _snwprintf(buf, 64, L"%s%s月", ld.leap ? L"闰" : L"", kLunarMonth[ld.lmonth]);
            out->text = buf; out->color = C_LUNAR; return;
        }
        out->text = kLunarDay[ld.lday]; out->color = C_LUNAR;
        return;
    }
    out->text = L"";
}

/* ================================================================
 * 绘制
 * ================================================================ */
static int g_rowsNow = 5;

static void Render(void)
{
    int hdrX, hdrY, i, cx, cy, serial, rows, w = g_pixW;
    wchar_t title[64], sub[64];
    int pxHead, pxSmall, pxWeek, pxNum, pxLab, pxArrow, pxTag;
    double alphaBg;
    int gridW;

    rows = g_rowsNow;
    CalcLayout(g_cfgW, rows);

    pxHead  = (int)fmax(10, R(w * 0.06071));
    pxSmall = (int)fmax(8,  R(w * 0.04048));
    pxWeek  = (int)fmax(9,  R(w * 0.04134));
    pxNum   = (int)fmax(9,  R(w * 0.04557));
    pxLab   = (int)fmax(6,  (int)fmin(R(w * 0.02810), g_L.cellW * 0.42));
    pxArrow = (int)fmax(11, R(w * 0.06410));
    pxTag   = (int)fmax(7,  R(g_L.cellH * 0.2204));

    /* 月历按 120 DPI 设计。远程桌面把系统切到 100% 时，窗口和字号会一起
     * 缩到 0.8 倍；这里按 DPI 补回，避免看起来“莫名变小”。 */
    {
        int dpi = WinDpi();
        if (dpi > 0 && dpi < 120) {
            double k = 120.0 / dpi;
            pxHead = (int)(pxHead * k);
            pxSmall = (int)(pxSmall * k);
            pxWeek = (int)(pxWeek * k);
            pxNum = (int)(pxNum * k);
            pxLab = (int)(pxLab * k);
            pxArrow = (int)(pxArrow * k);
            pxTag = (int)(pxTag * k);
        }
    }

    ClearBuf();

    /* 背板 */
    FillRoundRect(0, 0, w, g_L.height, (int)fmax(8, R(w * 0.017)), (C_BG & 0x00FFFFFFu) | ((unsigned int)g_L.alpha << 24));

    /* 头部：‹ 年月 › + 干支（两行）—— 几何与原版一致 */
    {
        int arrowW  = (int)(g_L.headerH * 0.62);
        int cxPrev  = (int)(g_L.gridLeft + g_L.cellW / 2);
        int cxNext  = (int)(g_L.gridLeft + 6 * g_L.cellW + g_L.cellW / 2);
        int glyphTop = g_L.pad + (int)(g_L.headerH * 0.02);
        int glyphH   = (int)(g_L.headerH * 0.56);
        int zoneW    = (int)fmax(arrowW * 1.55, g_L.cellW * 1.02);
        int zoneB    = (int)(g_L.pad + g_L.headerH * 0.90);
        int tx, ty;

        /* 热区撑满表头高度、按列宽加宽（和原版一样好点） */
        g_zonePrev.left = cxPrev - zoneW / 2; g_zonePrev.right = cxPrev + zoneW / 2;
        g_zonePrev.top = 0; g_zonePrev.bottom = zoneB;
        g_zoneNext.left = cxNext - zoneW / 2; g_zoneNext.right = cxNext + zoneW / 2;
        g_zoneNext.top = 0; g_zoneNext.bottom = zoneB;

        g_fontName = L"Segoe UI Symbol";
        TextAt(cxPrev, glyphTop + glyphH / 2, pxArrow, 0, C_DIM, L"\u2039", 1, 0);
        TextAt(cxNext, glyphTop + glyphH / 2, pxArrow, 0, C_DIM, L"\u203A", 1, 0);
        g_fontName = L"Microsoft YaHei";

        /* 年月标题：居中，左右各让出 arrowW 给箭头 */
        _snwprintf(title, 64, L"%d年%d月", g_y, g_m);
        tx = g_L.pad + arrowW + (g_L.innerW - 2 * arrowW) / 2;
        ty = g_L.pad + (int)(g_L.headerH * 0.60) / 2;
        TextAt(tx, ty, pxHead, 1, C_TEXT, title, 1, 0);

        /* 干支 + 生肖（该月 15 日） */
        {
            int gz = (g_y - 1901 + 36) % 60;
            tx = g_L.pad + g_L.innerW / 2;
            ty = g_L.pad + (int)(g_L.headerH * 0.60) + (int)(g_L.headerH * 0.36) / 2;
            _snwprintf(sub, 64, L"%s%s 年 · %s", kGan[gz % 10], kZhi[gz % 12], kZodiac[(g_y - 1901) % 12]);
            TextAt(tx, ty, pxSmall, 0, C_DIM, sub, 1, 0);
        }
    }
    /* 星期栏 */
    {
        static const wchar_t* wk[7] = { L"一",L"二",L"三",L"四",L"五",L"六",L"日" };
        for (i = 0; i < 7; i++) {
            int cxx = g_L.gridLeft + (int)(g_L.cellW * i + g_L.cellW / 2);
            TextAt(cxx, g_L.gridTop - g_L.weekH / 2, pxWeek, 1,
                   (i >= 5) ? C_WEEKEND : C_DIM, wk[i], 1, 0);
        }
    }

    /* 网格 */
    {
        int first = Ymd2Serial(g_y, g_m, 1);
        int offset = (WeekdayOf(first) + 6) % 7;   /* 周一为第一列 */
        int days = DaysInMonth(g_y, g_m);
        serial = first;
        for (i = 0; i < days; i++) {
            int cell = offset + i;
            int r = cell / 7, c = cell % 7;
            int x = g_L.gridLeft + (int)(g_L.cellW * c);
            int y = g_L.gridTop + (int)(g_L.cellH * r);
            int yy, mm, dd;
            Hol* h;
            Label lb;
            int isToday;
            Serial2Ymd(serial, &yy, &mm, &dd);
            h = FindHoliday(serial);
            isToday = (yy == g_tY && mm == g_tM && dd == g_tD);

            if (isToday) {
                /* 与旧版一致：内缩 2/1 px，圆角 4 */
                FillRoundRect(x + 2, y + 1, (int)g_L.cellW - 4, (int)g_L.cellH - 2, 4, C_TODAYBG);
            }
            /* 备忘录角标：未读 3.5px 珊瑚描边，已读 2.5px 淡色描边 */
            if (NoteAnyOn(serial)) {
                int unread = NoteUnreadOn(serial);
                double inset = unread ? 2.0 : 1.5;
                double thk = unread ? 3.5 : 2.5;
                double bw2 = g_L.cellW - inset * 2.0;
                double bh2 = g_L.cellH - inset * 2.0;
                StrokeRoundCore(x + (int)inset, y + (int)inset, (int)bw2, (int)bh2, 5.0, thk,
                                unread ? C_NOTEON : C_NOTEDONE, PxCal, NULL);
            }

            /* 日号 */
            {
                wchar_t num[8];
                unsigned int col;
                _snwprintf(num, 8, L"%d", dd);
                col = isToday ? C_TEXT : ((c >= 5) ? C_WEEKEND : C_DAYNUM);
                TextAt(x + (int)(g_L.cellW / 2.0), y + (int)(g_L.cellH * 0.30), pxNum, 1, col, num, 1, 0);
            }

            /* 标签 */
            DayLabel(serial, yy, mm, dd, h, &lb);
            if (lb.text && lb.text[0]) {
                int plx = pxLab;
                int len = (int)wcslen(lb.text);
                SIZE szL;
                HFONT fL, ofL;
                fL = MakeFont(plx, 0);
                ofL = (HFONT)SelectObject(g_maskDc, fL);
                GetTextExtentPoint32W(g_maskDc, lb.text, len, &szL);
                SelectObject(g_maskDc, ofL);
                DeleteObject(fL);
                /* 4 字以上按格子宽度自适应缩小，避免压到邻格（旧版同规则） */
                if (len >= 4 && szL.cx > g_L.cellW * 0.94) {
                    int fit = (int)floor(g_L.cellW * 0.94 / (len * 1.03));
                    if (fit >= 6 && fit < plx) plx = fit;
                }
                TextAt(x + (int)(g_L.cellW / 2.0), y + (int)(g_L.cellH * 0.805), plx, 0,
                       isToday ? C_TEXT : lb.color, lb.text, 1, 0);
            }

            /* 休 / 班 角标：与旧版同几何（右侧、小圆角 2.5、宽=高×1.30） */
            if (h) {
                double bhD = g_L.cellH * 0.27;
                double bwD = bhD * 1.30;
                int bh = R(bhD), bw = R(bwD);
                int bx = x + g_L.cellW - bw - 3;
                int by = y + (int)(g_L.cellH * 0.06);
                FillRoundRect(bx, by, bw, bh, 3, h->off ? C_OFFTAG : C_WORKTAG);
                TextAt(bx + bw / 2, by + bh / 2, pxTag, 1, A(250,250,252), h->off ? L"休" : L"班", 1, 0);
            }
            serial++;
        }
    }

    gridW = (int)(g_L.cellW * 7);
    (void)gridW; (void)alphaBg; (void)hdrX; (void)hdrY; (void)cx; (void)cy;
}

/* 提交到分层窗口 */
static void Present(void)
{
    HDC screen = GetDC(NULL);
    SIZE sz; POINT pt;
    BLENDFUNCTION bf;
    int i;
    /* 预乘 alpha */
    for (i = 0; i < g_pixH; i++) {
        unsigned char* p = g_pix + (size_t)i * g_pixStride;
        int k;
        for (k = 0; k < g_pixW; k++, p += 4) {
            unsigned int a = p[3];
            if (a == 255) continue;
            if (a == 0) { p[0] = p[1] = p[2] = 0; continue; }
            p[0] = (unsigned char)(p[0] * a / 255);
            p[1] = (unsigned char)(p[1] * a / 255);
            p[2] = (unsigned char)(p[2] * a / 255);
        }
    }
    sz.cx = g_pixW; sz.cy = g_pixH;
    pt.x = 0; pt.y = 0;
    bf.BlendOp = AC_SRC_OVER; bf.BlendFlags = 0; bf.SourceConstantAlpha = 255; bf.AlphaFormat = AC_SRC_ALPHA;
    UpdateLayeredWindow(g_hwnd, screen, NULL, &sz, g_dcMem, &pt, 0, &bf, ULW_ALPHA);
    ReleaseDC(NULL, screen);
}

/* 重建缓冲 */
static void RebuildBuffers(int w, int h)
{
    BITMAPINFO bi;
    void* bits = NULL;

    if (g_hbm) { SelectObject(g_dcMem, g_hbmOld); DeleteObject(g_hbm); g_hbm = NULL; }
    if (g_dcMem) { DeleteDC(g_dcMem); g_dcMem = NULL; }
    if (g_maskBm) { SelectObject(g_maskDc, g_maskOld); DeleteObject(g_maskBm); g_maskBm = NULL; }
    if (g_maskDc) { DeleteDC(g_maskDc); g_maskDc = NULL; }

    g_pixW = w; g_pixH = h;
    g_pixStride = w * 4;

    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    g_dcMem = CreateCompatibleDC(NULL);
    g_hbm = CreateDIBSection(g_dcMem, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    g_hbmOld = SelectObject(g_dcMem, g_hbm);
    g_pix = (unsigned char*)bits;

    g_maskDc = CreateCompatibleDC(NULL);
    g_maskBm = CreateDIBSection(g_maskDc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    g_maskOld = SelectObject(g_maskDc, g_maskBm);
    g_mask = (unsigned char*)bits;
}

/* 按当前月份算行数 */
static int RowsForMonth(int y, int m)
{
    int first = Ymd2Serial(y, m, 1);
    int offset = (WeekdayOf(first) + 6) % 7;
    int rows = (offset + DaysInMonth(y, m) + 6) / 7;
    return rows < 4 ? 4 : rows;
}

/* 刷新整窗 */
static void ApplyLayout(void)
{
    int rows = RowsForMonth(g_y, g_m);
    int w, h;
    g_rowsNow = rows;
    CalcLayout(g_cfgW, rows);
    w = g_cfgW; h = g_L.height;
    if (w != g_pixW || h != g_pixH) RebuildBuffers(w, h);
    Render();
    SetWindowPos(g_hwnd, NULL, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    Present();
    InvalidateRect(g_hwnd, NULL, FALSE);
}

/* ================================================================
 * 配置
 * ================================================================ */
/* ini 读写：自己解析，兼容带 BOM 的 UTF-8（旧版 PS 写的就是带 BOM） */
static void LoadCfg(void)
{
    SuiteLayout lo;
    FILE* fp;
    char buf[4096];
    SuiteDefaultLayout(&lo);
    g_left = lo.calX; g_top = lo.calY; g_cfgW = lo.calW; g_trans = 100; g_transVer = 0; g_lock = 0; g_mouse = 0; g_embed = 0; g_visible = 1;
    fp = _wfopen(g_ini, L"rb");
    if (!fp) return;
    {
        size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
        char* p = buf, *end;
        char* sec = "";
        fclose(fp);
        if (n == 0) return;
        buf[n] = 0;
        if (n >= 3 && (unsigned char)buf[0] == 0xEF && (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF)
            p = buf + 3;
        end = p + strlen(p);
        while (p < end) {
            char* line = p;
            char* eol = strpbrk(p, "\r\n");
            if (!eol) eol = end;
            while (line < eol && (*line == ' ' || *line == '\t')) line++;
            if (*line == '[') {
                char* rb = strchr(line, ']');
                if (rb) { *rb = 0; sec = line + 1; }
            } else if (sec && strcmp(sec, "calendar") == 0) {
                char* eq = strchr(line, '=');
                if (eq && eq < eol) {
                    char k[32], v[32];
                    int kl = (int)(eq - line), vl;
                    char* vs = eq + 1;
                    while (vs < eol && (*vs == ' ' || *vs == '\t')) vs++;
                    vl = (int)(eol - vs);
                    while (vl > 0 && (vs[vl-1] == ' ' || vs[vl-1] == '\t')) vl--;
                    if (kl > 31) kl = 31;
                    if (vl > 31) vl = 31;
                    memcpy(k, line, kl); k[kl] = 0;
                    memcpy(v, vs, vl); v[vl] = 0;
                    if (!strcmp(k, "left")) g_left = atoi(v);
                    else if (!strcmp(k, "top")) g_top = atoi(v);
                    else if (!strcmp(k, "w")) g_cfgW = atoi(v);
                    else if (!strcmp(k, "trans")) g_trans = atoi(v);
                    else if (!strcmp(k, "transver")) g_transVer = atoi(v);
                    else if (!strcmp(k, "lock")) g_lock = atoi(v);
                    else if (!strcmp(k, "mouse")) g_mouse = atoi(v);
                    else if (!strcmp(k, "embed")) g_embed = atoi(v);
                    else if (!strcmp(k, "visible")) g_visible = atoi(v) ? 1 : 0;
                }
            }
            p = eol;
            while (p < end && (*p == '\r' || *p == '\n')) p++;
        }
    }
    if (g_transVer < 2) {          /* 旧版 10=最实、90=最透；新版 0=全透明、100=实心 */
        g_trans = 100 - g_trans;
        g_trans = ((g_trans + 10) / 20) * 20;
    }
    if (g_trans < 0) g_trans = 0;
    if (g_trans > 100) g_trans = 100;
    if (g_cfgW < 240) g_cfgW = 240;
    if (g_cfgW > 2200) g_cfgW = 2200;
}
static void SaveCfg(void)
{
    FILE* fp;
    RECT rc;
    int h;
    GetWindowRect(g_hwnd, &rc);
    h = g_L.height;
    fp = _wfopen(g_ini, L"wb");
    if (!fp) return;
    fprintf(fp, "[calendar]\r\nleft=%d\r\ntop=%d\r\nw=%d\r\nh=%d\r\ntrans=%d\r\ntransver=2\r\nlock=%d\r\nmouse=%d\r\nembed=%d\r\nvisible=%d\r\n",
            (int)rc.left, (int)rc.top, g_cfgW, h, g_trans, g_lock, g_mouse, g_embed, g_visible);
    fclose(fp);
}

/* ================================================================
 * 窗口过程
 * ================================================================ */
static void ApplyExStyle(void)
{
    LONG_PTR ex = GetWindowLongPtrW(g_hwnd, GWL_EXSTYLE);
    ex |= WS_EX_LAYERED | WS_EX_TOOLWINDOW;
    if (g_mouse) ex |= WS_EX_TRANSPARENT;
    else ex &= ~((LONG_PTR)WS_EX_TRANSPARENT);
    SetWindowLongPtrW(g_hwnd, GWL_EXSTYLE, ex);
}

static void PrevMonth(void)
{
    g_m--; if (g_m < 1) { g_m = 12; g_y--; }
    if (g_y < 1902) { g_y = 1902; g_m = 1; }
    if (g_holYear != g_y) LoadHolidays(g_y);
    ApplyLayout();
}
static void NextMonth(void)
{
    g_m++; if (g_m > 12) { g_m = 1; g_y++; }
    if (g_y > 2099) { g_y = 2099; g_m = 12; }
    if (g_holYear != g_y) LoadHolidays(g_y);
    ApplyLayout();
}
static void GotoToday(void)
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    g_tY = st.wYear; g_tM = st.wMonth; g_tD = st.wDay;
    g_y = g_tY; g_m = g_tM;
    if (g_holYear != g_y) LoadHolidays(g_y);
    ApplyLayout();
}

static void DoEmbed(void)
{
    /* 与原版一致：不 SetParent，只清 TOPMOST 后压到 Z 序最底（贴桌面、仍可点击） */
    RECT rc;
    LONG_PTR ex;
    GetWindowRect(g_hwnd, &rc);
    ex = GetWindowLongPtrW(g_hwnd, GWL_EXSTYLE);
    if (g_embed) {
        SetWindowLongPtrW(g_hwnd, GWL_EXSTYLE, ex & ~((LONG_PTR)WS_EX_TOPMOST));
        SetWindowPos(g_hwnd, HWND_BOTTOM, rc.left, rc.top, g_pixW, g_pixH,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_FRAMECHANGED | SWP_NOSENDCHANGING);
    } else {
        SetWindowLongPtrW(g_hwnd, GWL_EXSTYLE, ex | WS_EX_TOPMOST);
        SetWindowPos(g_hwnd, HWND_TOP, rc.left, rc.top, g_pixW, g_pixH,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_FRAMECHANGED | SWP_NOSENDCHANGING);
    }
    Present();
}
/* 组件右键菜单：托盘会来索取同一份，保证两处选项完全一致 */
static HMENU CalMenu(void)
{
    HMENU m = CreatePopupMenu();
    HMENU mt = CreatePopupMenu();
    static const int kTrans[6] = { 0, 20, 40, 60, 80, 100 };
    static const wchar_t* kTransName[6] = { L"0%（背景全透明，只剩文字）", L"20%", L"40%", L"60%", L"80%", L"100%（实心）" };
    int i;
    if (!m) return NULL;

    AppendMenuW(m, MF_STRING | (IsWindowVisible(g_hwnd) ? MF_CHECKED : 0), FX_CMD_CAL_TOGGLE, L"显示组件");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, FX_CMD_CAL_PREV, L"上一月");
    AppendMenuW(m, MF_STRING, FX_CMD_CAL_NEXT, L"下一月");
    AppendMenuW(m, MF_STRING, FX_CMD_CAL_TODAY, L"回到今天");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, FX_CMD_CAL_MGR, L"备忘录管理…");
    AppendMenuW(m, MF_STRING, FX_CMD_CAL_ALERT, L"立即检查提醒…");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING | (g_lock ? MF_CHECKED : 0), FX_CMD_CAL_LOCK, L"锁定位置");
    AppendMenuW(m, MF_STRING | (g_mouse ? MF_CHECKED : 0), FX_CMD_CAL_MOUSE, L"鼠标穿透");
    AppendMenuW(m, MF_STRING | (g_embed ? MF_CHECKED : 0), FX_CMD_CAL_EMBED, L"嵌入桌面");
    for (i = 0; i < 6; i++)
        AppendMenuW(mt, MF_STRING | (g_trans == kTrans[i] ? MF_CHECKED : 0), FX_CMD_CAL_TRANS + i, kTransName[i]);
    AppendMenuW(m, MF_POPUP, (UINT_PTR)mt, L"背景透明度");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, FX_CMD_CAL_RESTART, L"重启组件");
    AppendMenuW(m, MF_STRING, FX_CMD_CAL_QUIT, L"退出组件（托盘里再启动）");
    return m;
}

static void CalMenuCommand(HWND h, int cmd)
{
    static const int kTrans[6] = { 0, 20, 40, 60, 80, 100 };
    if (cmd >= FX_CMD_CAL_TRANS && cmd <= FX_CMD_CAL_TRANS + 5) {
        g_trans = kTrans[cmd - FX_CMD_CAL_TRANS];
        ApplyLayout();
        SaveCfg();
        return;
    }
    switch (cmd) {
    case FX_CMD_CAL_TOGGLE:
        g_visible = IsWindowVisible(h) ? 0 : 1;
        if (g_visible) {
            ShowWindow(h, SW_SHOWNOACTIVATE);
            if (g_embed) DoEmbed();
        } else {
            ShowWindow(h, SW_HIDE);
        }
        SaveCfg();
        break;
    case FX_CMD_CAL_PREV:   PrevMonth(); break;
    case FX_CMD_CAL_NEXT:   NextMonth(); break;
    case FX_CMD_CAL_TODAY:  GotoToday(); break;
    case FX_CMD_CAL_MGR:    MgrShow(); break;
    case FX_CMD_CAL_ALERT:  g_crdSilenced = 0; CardShowReminder(); break;
    case FX_CMD_CAL_LOCK:   g_lock = !g_lock; SaveCfg(); break;
    case FX_CMD_CAL_MOUSE:  g_mouse = !g_mouse; ApplyExStyle(); SaveCfg(); break;
    case FX_CMD_CAL_EMBED:  g_embed = !g_embed; DoEmbed(); SaveCfg(); break;
    case FX_CMD_CAL_RESTART: SuiteCommand(FX_ID_CAL_RESTART); break;
    case FX_CMD_CAL_QUIT:    SaveCfg(); SuiteCommand(FX_ID_CAL_QUIT); break;
    }
}

static LRESULT CALLBACK CalProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        return 0;

    case WM_NCHITTEST:
        return HTCLIENT;

    case WM_ERASEBKGND:
        return 1;

    case WM_SETCURSOR: {
        POINT p;
        GetCursorPos(&p);
        ScreenToClient(h, &p);
        if (!g_lock && p.x > g_pixW - 28 && p.y > g_pixH - 28)
            SetCursor(LoadCursorW(NULL, IDC_SIZENWSE));
        else
            SetCursor(LoadCursorW(NULL, IDC_ARROW));
        return TRUE;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(h, &ps);
        EndPaint(h, &ps);
        return 0;
    }

    case WM_LBUTTONDOWN: {
        POINT pt; pt.x = GET_X_LPARAM(lp); pt.y = GET_Y_LPARAM(lp);
        g_dragMoved = 0;
        if (PtInRect(&g_zonePrev, pt)) { PrevMonth(); return 0; }
        if (PtInRect(&g_zoneNext, pt)) { NextMonth(); return 0; }
        if (g_lock) return 0;
        /* 右下角缩放（嵌入桌面时同样可用） */
        if (pt.x > g_pixW - 28 && pt.y > g_pixH - 28) {
            g_resizing = 1;
            g_pt0 = pt;
            GetWindowRect(h, &g_rc0);
            SetCapture(h);
            return 0;
        }
        g_dragging = 1;
        g_pt0.x = pt.x; g_pt0.y = pt.y;
        GetWindowRect(h, &g_rc0);
        SetCapture(h);
        return 0;
    }

    case WM_MOUSEMOVE: {
        POINT pt; pt.x = GET_X_LPARAM(lp); pt.y = GET_Y_LPARAM(lp);
        if (g_dragging) {
            POINT now; GetCursorPos(&now);
            SetWindowPos(h, NULL, g_rc0.left + (now.x - (g_rc0.left + g_pt0.x)),
                         g_rc0.top + (now.y - (g_rc0.top + g_pt0.y)), 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            g_dragMoved = 1;
            return 0;
        }
        if (g_resizing) {
            POINT now; GetCursorPos(&now);
            int nw = g_rc0.right - g_rc0.left + (now.x - (g_rc0.left + g_pt0.x));
            if (nw < 240) nw = 240;
            if (nw > 2200) nw = 2200;
            g_cfgW = nw;
            ApplyLayout();
            return 0;
        }
        if (!g_mouse) {
            TRACKMOUSEEVENT tme;
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = h;
            TrackMouseEvent(&tme);
            HoverTo(SerialAtPoint(pt));
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        HoverHide();
        return 0;

    case WM_LBUTTONUP:
        if (g_dragging) { g_dragging = 0; ReleaseCapture(); if (g_dragMoved) SaveCfg(); }
        if (g_resizing) { g_resizing = 0; ReleaseCapture(); SaveCfg(); }
        return 0;

    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;

    case WM_TIMER:
        if (wp == 1) {
            SYSTEMTIME st; GetLocalTime(&st);
            if (st.wDay != g_tD || st.wMonth != g_tM || st.wYear != g_tY) GotoToday();
            if (g_embed) SetWindowPos(h, HWND_BOTTOM, 0,0,0,0, SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOSENDCHANGING);
        }
        if (wp == 2 && !g_crdSilenced && !(g_crd && IsWindowVisible(g_crd))) CardShowReminder();
        return 0;

    case WM_RBUTTONUP: {
        HMENU m = CalMenu();
        POINT pt;
        if (!m) return 0;
        GetCursorPos(&pt);
        SetForegroundWindow(h);
        TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_LEFTALIGN, pt.x, pt.y, 0, h, NULL);
        DestroyMenu(m);
        return 0;
    }

    case WM_COMMAND:
        if (LOWORD(wp) >= FX_CMD_CAL_TOGGLE && LOWORD(wp) < FX_CMD_CAL_MAX) {
            CalMenuCommand(h, LOWORD(wp));
            return 0;
        }
        switch (LOWORD(wp)) {
        case 1: GotoToday(); break;
        case 2: g_lock = !g_lock; SaveCfg(); break;
        case 3: g_mouse = !g_mouse; ApplyExStyle(); SaveCfg(); break;
        case 9: SaveCfg(); DestroyWindow(h); break;
        }
        return 0;

    case FX_WM_GETCOMPMENU:
        return (LRESULT)CalMenu();

    case 0x8001: case 0x8002: case 0x8003: case 0x8004: case 0x8005: case 0x8006:
    case 0x8007: case 0x8008: case 0x8009: case 0x800A: case 0x800B:
        /* 组件遥控（套件直接 PostMessage(msg=0x8000+码)） */
        switch (msg) {
        case CAL_PREV: PrevMonth(); break;
        case CAL_NEXT: NextMonth(); break;
        case CAL_TODAY: GotoToday(); break;
        case CAL_MOUSE: g_mouse = !g_mouse; ApplyExStyle(); break;
        case CAL_LOCK: g_lock = !g_lock; break;
        case CAL_EMBED: g_embed = !g_embed; DoEmbed(); break;
        case CAL_HIDE: g_visible = 0; ShowWindow(h, SW_HIDE); SaveCfg(); break;
        case CAL_SHOW: g_visible = 1; ShowWindow(h, SW_SHOWNOACTIVATE); if (g_embed) DoEmbed(); SaveCfg(); break;
        case CAL_QUIT: SaveCfg(); DestroyWindow(h); break;
        case CAL_MGR:
            MgrShow();
            break;
        case CAL_ALERT:
            g_crdSilenced = 0;
            CardShowReminder();
            break;
        }
        return 0;

    case 0x8101:
        if ((int)wp == g_holYear || g_holYear < 1900) {
            LoadHolidays(g_holYear > 0 ? g_holYear : g_y);
            ApplyLayout();
        }
        return 0;

    case 0x8102:
        CardShowError((int)wp);
        return 0;

    case WM_CLOSE:
        SaveCfg();
        DestroyWindow(h);
        return 0;

    case WM_DESTROY:
        KillTimer(h, 1);
        KillTimer(h, 2);
        HolStopNow();
        g_hwnd = NULL;
#ifndef IN_SUITE
        PostQuitMessage(0);
#endif
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

/* ================================================================
 * 备忘录：数据
 * 文件格式（与原版一致）：一行一条  YYYY-MM-DD|0/1|内容
 * 内容里的反斜杠写成 \\ ，换行写成 \n
 * ================================================================ */
typedef struct { int serial; int ack; wchar_t* text; } Note;
static Note* g_notes = NULL;
static int g_nCnt = 0, g_nCap = 0;
static wchar_t g_notesPath[MAX_PATH];

static void NoteFree(void)
{
    int i;
    for (i = 0; i < g_nCnt; i++) free(g_notes[i].text);
    free(g_notes);
    g_notes = NULL; g_nCnt = g_nCap = 0;
}
static void NoteEnsure(int need)
{
    if (need <= g_nCap) return;
    g_nCap = need < 16 ? 16 : need * 2;
    g_notes = (Note*)realloc(g_notes, sizeof(Note) * g_nCap);
}
static void NotePush(int serial, int ack, const wchar_t* text)
{
    NoteEnsure(g_nCnt + 1);
    g_notes[g_nCnt].serial = serial;
    g_notes[g_nCnt].ack = ack;
    g_notes[g_nCnt].text = _wcsdup(text ? text : L"");
    g_nCnt++;
}

/* \\ -> 占位符；\n -> 换行；占位符 -> \\ */
static void NoteUnescape(const wchar_t* s, wchar_t* out, int cap)
{
    int i = 0, o = 0;
    while (s[i] && o < cap - 1) {
        if (s[i] == L'\\' && s[i + 1] == L'\\') { out[o++] = L'\x01'; i += 2; }
        else if (s[i] == L'\\' && s[i + 1] == L'n') { out[o++] = L'\n'; i += 2; }
        else { out[o++] = s[i++]; }
    }
    out[o] = 0;
    for (i = 0; i < o; i++) if (out[i] == L'\x01') out[i] = L'\\';
}
static void NoteEscape(const wchar_t* s, wchar_t* out, int cap)
{
    int i = 0, o = 0;
    while (s[i] && o < cap - 2) {
        if (s[i] == L'\\') { out[o++] = L'\\'; out[o++] = L'\\'; i++; }
        else if (s[i] == L'\n') { out[o++] = L'\\'; out[o++] = L'n'; i++; }
        else if (s[i] == L'\r') { i++; }
        else { out[o++] = s[i++]; }
    }
    out[o] = 0;
}

static void NotesLoad(void)
{
    FILE* fp;
    char* buf;
    size_t n;
    NoteFree();
    _snwprintf(g_notesPath, MAX_PATH, L"%s\\备忘录.txt", g_root);
    fp = _wfopen(g_notesPath, L"rb");
    if (!fp) return;
    buf = (char*)malloc(1 << 20);
    if (!buf) { fclose(fp); return; }
    n = fread(buf, 1, (1 << 20) - 1, fp);
    fclose(fp);
    if (!n) { free(buf); return; }
    buf[n] = 0;
    {
        char* p = buf;
        if (n >= 3 && (unsigned char)buf[0] == 0xEF) p = buf + 3;   /* 容忍 BOM */
        while (*p) {
            char* eol = strpbrk(p, "\r\n");
            int len;
            if (!eol) eol = p + strlen(p);
            len = (int)(eol - p);
            if (len > 0) {
                char* b1 = NULL, *b2 = NULL, *q;
                for (q = p; q < eol; q++) {
                    if (*q == '|') { if (!b1) b1 = q; else if (!b2) { b2 = q; break; } }
                }
                if (b1) {
                    char ds[16];
                    int dl = (int)(b1 - p), yy = 0, mm = 0, dd = 0;
                    if (dl > 0 && dl < 15) {
                        int ack = 0;
                        memcpy(ds, p, dl); ds[dl] = 0;
                        if (sscanf(ds, "%d-%d-%d", &yy, &mm, &dd) == 3) {
                            if (b2) ack = (*(b1 + 1) == '1') ? 1 : 0;
                            {
                                char* ts = b2 ? b2 + 1 : eol;
                                wchar_t wt[4096], wu[4096];
                                int cap = (int)(eol - ts);
                                if (cap > 0) {
                                    int wn = MultiByteToWideChar(CP_UTF8, 0, ts, cap, wt, 4095);
                                    if (wn < 0) wn = 0;
                                    wt[wn] = 0;
                                    NoteUnescape(wt, wu, 4096);
                                    NotePush(Ymd2Serial(yy, mm, dd), ack, wu);
                                } else NotePush(Ymd2Serial(yy, mm, dd), ack, L"");
                            }
                        }
                    }
                }
            }
            p = eol;
            while (*p == '\r' || *p == '\n') p++;
        }
    }
    free(buf);
}

static void NotesSave(void)
{
    FILE* fp;
    int i;
    _snwprintf(g_notesPath, MAX_PATH, L"%s\\备忘录.txt", g_root);
    fp = _wfopen(g_notesPath, L"wb");
    if (!fp) return;
    for (i = 0; i < g_nCnt; i++) {
        int y, m, d;
        char dline[16], cbuf[8192];
        wchar_t esc[2048];
        char* c;
        Serial2Ymd(g_notes[i].serial, &y, &m, &d);
        _snprintf(dline, sizeof(dline), "%04d-%02d-%02d", y, m, d);
        NoteEscape(g_notes[i].text, esc, 2048);
        WideCharToMultiByte(CP_UTF8, 0, esc, -1, cbuf, sizeof(cbuf) - 1, NULL, NULL);
        fwrite(dline, 1, strlen(dline), fp);
        fputc('|', fp);
        fputc(g_notes[i].ack ? '1' : '0', fp);
        fputc('|', fp);
        c = cbuf;
        fwrite(c, 1, strlen(c), fp);
        fputc('\n', fp);
    }
    fclose(fp);
}

static int NoteAnyOn(int serial)
{
    int i;
    for (i = 0; i < g_nCnt; i++) if (g_notes[i].serial == serial) return 1;
    return 0;
}
static int NoteUnreadOn(int serial)
{
    int i;
    for (i = 0; i < g_nCnt; i++) if (g_notes[i].serial == serial && !g_notes[i].ack) return 1;
    return 0;
}

/* ================================================================
 * 通用 32bpp 表面（给悬浮窗 / 提醒卡 / 管理窗口复用）
 * ================================================================ */
typedef struct {
    unsigned char* pix;
    int w, h, stride;
    HDC dc;
    HBITMAP bm;
    HGDIOBJ old;
} Surf;

static int SurfInit(Surf* s, int w, int h)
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
    s->w = w; s->h = h; s->stride = w * 4;
    s->dc = CreateCompatibleDC(NULL);
    s->bm = CreateDIBSection(s->dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    s->old = SelectObject(s->dc, s->bm);
    s->pix = (unsigned char*)bits;
    return s->pix != NULL;
}
static void SurfFree(Surf* s)
{
    if (s->bm) { SelectObject(s->dc, s->old); DeleteObject(s->bm); s->bm = NULL; }
    if (s->dc) { DeleteDC(s->dc); s->dc = NULL; }
    s->pix = NULL;
}
static void SurfClear(Surf* s)
{
    memset(s->pix, 0, (size_t)s->stride * s->h);
}
static void SBlend(Surf* s, int x, int y, unsigned int argb)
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
        int dr = p[2], dg = p[1], db = p[0];
        p[2] = (unsigned char)((sr * a + dr * da * (255 - a) / 255) / (outA ? outA : 1));
        p[1] = (unsigned char)((sg * a + dg * da * (255 - a) / 255) / (outA ? outA : 1));
        p[0] = (unsigned char)((sb * a + db * da * (255 - a) / 255) / (outA ? outA : 1));
        p[3] = (unsigned char)outA;
    }
}
static void SFillRound(Surf* s, int x, int y, int w, int h, int r, unsigned int argb)
{
    int i, j, si, sj;
    double rr, halfW, halfH, alpha;
    if (w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    rr = (double)r; halfW = w / 2.0; halfH = h / 2.0;
    alpha = (double)((argb >> 24) & 0xFFu);
    for (j = 0; j < h; j++) {
        if (j >= r && j < h - r) {
            for (i = 0; i < w; i++) SBlend(s, x + i, y + j, argb);
            continue;
        }
        for (i = 0; i < w; i++) {
            double cov = 0.0;
            if (i >= r && i < w - r) cov = 1.0;
            else {
                for (sj = 0; sj < 4; sj++) for (si = 0; si < 4; si++) {
                    double px = (double)i + (si + 0.5) / 4.0;
                    double py = (double)j + (sj + 0.5) / 4.0;
                    double dx = fabs(px - halfW) - (halfW - rr);
                    double dy = fabs(py - halfH) - (halfH - rr);
                    double dist;
                    if (dx < 0) dx = 0;
                    if (dy < 0) dy = 0;
                    dist = sqrt(dx * dx + dy * dy) - rr;
                    if (dist <= 0) cov += 0.0625;
                }
            }
            if (cov <= 0) continue;
            if (cov > 1) cov = 1;
            SBlend(s, x + i, y + j, (argb & 0x00FFFFFFu) | ((unsigned int)(alpha * cov) << 24));
        }
    }
}
static void SRect(Surf* s, int x, int y, int w, int h, unsigned int argb)
{
    int i, j;
    for (j = 0; j < h; j++) for (i = 0; i < w; i++) SBlend(s, x + i, y + j, argb);
}
/* 文字：GDI 出灰阶蒙版 -> 混色到表面 */
static void SPresent(Surf* s, HWND hwnd)
{
    HDC screen = GetDC(NULL);
    SIZE sz; POINT pt; BLENDFUNCTION bf;
    int i;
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
    sz.cx = s->w; sz.cy = s->h;
    pt.x = 0; pt.y = 0;
    bf.BlendOp = AC_SRC_OVER; bf.BlendFlags = 0; bf.SourceConstantAlpha = 255; bf.AlphaFormat = AC_SRC_ALPHA;
    UpdateLayeredWindow(hwnd, screen, NULL, &sz, s->dc, &pt, 0, &bf, ULW_ALPHA);
    ReleaseDC(NULL, screen);
}
/* ================================================================
 * 备忘录界面：角标 / 悬浮卡 / 分页提醒卡 / 管理窗口
 * ================================================================ */
#define C_NOTEON   A(255,122,90)
#define C_NOTEDONE A(168,148,138)
#define C_CARD_BG  AC(248,30,34,42)
#define C_CARD_BR  AC(215,96,108,130)
#define C_TITLE    A(255,138,101)
#define C_BODY     A(232,238,248)
#define C_BTN      A(255,122,90)
#define CARD_W     480

/* 文字：2 倍超采样 + 灰度 alpha，边缘细腻，且自带蒙版不依赖月历缓冲 */
static int SText2(Surf* s, int x, int y, int px, int bold, unsigned int color,
                  const wchar_t* str, int align)
{
    HDC tdc;
    HBITMAP tbm;
    void* bits = NULL;
    BITMAPINFO bi;
    HFONT f, f2, of;
    SIZE sz, sz2;
    int tw, th, tw2, th2, drawW, drawH, dx, dy, i, j, W2, H2;
    if (!str || !*str) return 0;

    f = MakeFont(px, bold);
    of = (HFONT)SelectObject(s->dc, f);
    GetTextExtentPoint32W(s->dc, str, (int)wcslen(str), &sz);
    tw = sz.cx; th = sz.cy;

    /* 2 倍图的实际宽度可能比 1x 测量值略宽，按 2x 尺寸取输出宽高，
     * 否则最后一个汉字的最右一两列会被截掉（如“星期四”的“四”）。 */
    f2 = MakeFont(px * 2, bold);
    SelectObject(s->dc, f2);
    GetTextExtentPoint32W(s->dc, str, (int)wcslen(str), &sz2);
    SelectObject(s->dc, of);
    DeleteObject(f);
    tw2 = sz2.cx; th2 = sz2.cy;
    drawW = (tw2 + 1) / 2;
    drawH = (th2 + 1) / 2;

    W2 = tw2 + 8; H2 = th2 + 8;
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = W2;
    bi.bmiHeader.biHeight = -H2;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    tdc = CreateCompatibleDC(NULL);
    tbm = CreateDIBSection(tdc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!tbm || !bits) { if (tbm) DeleteObject(tbm); DeleteDC(tdc); DeleteObject(f2); return 0; }
    {
        HGDIOBJ ob = SelectObject(tdc, tbm);
        RECT all = { 0, 0, W2, H2 };
        FillRect(tdc, &all, (HBRUSH)GetStockObject(BLACK_BRUSH));
        of = (HFONT)SelectObject(tdc, f2);
        SetBkMode(tdc, TRANSPARENT);
        SetTextColor(tdc, RGB(255, 255, 255));
        TextOutW(tdc, 4, 4, str, (int)wcslen(str));
        SelectObject(tdc, of);
        DeleteObject(f2);
        SelectObject(tdc, ob);
    }

    dx = x; if (align == 1) dx = x - drawW / 2; else if (align == 2) dx = x - drawW;
    dy = y - drawH / 2;

    for (j = 0; j < drawH; j++) {
        int yy = dy + j;
        if (yy < 0 || yy >= s->h) continue;
        for (i = 0; i < drawW; i++) {
            int xx = dx + i;
            unsigned char* p0;
            unsigned int lum;
            if (xx < 0 || xx >= s->w) continue;
            p0 = (unsigned char*)bits + (size_t)(4 + j * 2) * W2 * 4 + (size_t)(4 + i * 2) * 4;
            lum = (p0[0] + p0[4] + p0[(size_t)W2 * 4] + p0[(size_t)W2 * 4 + 4]) / 4;
            if (!lum) continue;
            SBlend(s, xx, yy, (color & 0x00FFFFFFu) |
                             ((unsigned int)(((color >> 24) & 0xFF) * lum / 255) << 24));
        }
    }
    SelectObject(tdc, GetStockObject(BLACK_BRUSH));
    DeleteObject(tbm);
    DeleteDC(tdc);
    return tw;
}

/* 圆角矩形描边（4×4 超采样），通用核心 */
typedef void (*PxFn)(void* ctx, int x, int y, unsigned int argb);
static void PxCal(void* c, int x, int y, unsigned int a) { (void)c; Blend(x, y, a); }
static void PxSurf(void* c, int x, int y, unsigned int a) { SBlend((Surf*)c, x, y, a); }

static void StrokeRoundCore(int x0, int y0, int w, int h, double r, double th,
                            unsigned int argb, PxFn fn, void* ctx)
{
    int i, j, si, sj;
    double halfW, halfH, base;
    if (w <= 2 || h <= 2) return;
    if (r > w / 2.0) r = w / 2.0;
    if (r > h / 2.0) r = h / 2.0;
    if (th < 0.6) th = 0.6;
    halfW = w / 2.0; halfH = h / 2.0;
    base = (double)((argb >> 24) & 0xFFu);
    for (j = -1; j <= h; j++) {
        for (i = -1; i <= w; i++) {
            int cnt = 0;
            for (sj = 0; sj < 4; sj++) for (si = 0; si < 4; si++) {
                double px = (double)i + (si + 0.5) / 4.0;
                double py = (double)j + (sj + 0.5) / 4.0;
                double dx = fabs(px - halfW) - (halfW - r);
                double dy = fabs(py - halfH) - (halfH - r);
                double d;
                if (dx < 0) dx = 0;
                if (dy < 0) dy = 0;
                d = sqrt(dx * dx + dy * dy) - r;
                if (fabs(d) <= th / 2.0 + 0.02) cnt++;
            }
            if (!cnt) continue;
            fn(ctx, x0 + i, y0 + j, (argb & 0x00FFFFFFu) |
               ((unsigned int)(base * cnt / 16.0) << 24));
        }
    }
}
static void SStroke(Surf* s, int x, int y, int w, int h, double r, double th, unsigned int argb)
{
    StrokeRoundCore(x, y, w, h, r, th, argb, PxSurf, s);
}

/* 按字数折行（中文按等宽近似），'\n' 视为强制换行 */
static int WrapText(const wchar_t* src, int per, wchar_t out[][200], int maxLines)
{
    int n = 0, col = 0;
    const wchar_t* p = src;
    if (per < 4) per = 4;
    while (p && *p && n < maxLines) {
        if (*p == L'\r') { p++; continue; }
        if (*p == L'\n') { out[n][col] = 0; n++; col = 0; p++; continue; }
        if (col >= per) { out[n][col] = 0; n++; col = 0; if (n >= maxLines) break; }
        out[n][col++] = *p++;
    }
    if (n < maxLines) { out[n][col] = 0; n++; }
    return n;
}

/* 某天有几条、未读几条 */
static HWND g_hov;
static Surf g_hovS;
static int g_hovSerial = -1, g_hovH = 0;
static int g_hovInit = 0;

static void HoverHide(void)
{
    if (g_hov && IsWindowVisible(g_hov)) ShowWindow(g_hov, SW_HIDE);
    g_hovSerial = -1;
}

static void HoverDraw(int serial)
{
    wchar_t title[64];
    wchar_t lines[12][200];
    int nl = 0, i, h, w = 300;
    int y2, m2, d2;
    SYSTEMTIME st;

    for (i = 0; i < g_nCnt && nl < 9; i++) {
        if (g_notes[i].serial != serial) continue;
        {
            wchar_t tmp[12][200];
            int k, part = WrapText(g_notes[i].text, 18, tmp, 3);
            for (k = 0; k < part && nl < 9; k++) {
                if (k == 0) {
                    wchar_t mark[8];
                    wcscpy(mark, g_notes[i].ack ? L"· " : L"● ");
                    _snwprintf(lines[nl], 200, L"%s%s", mark, tmp[k]);
                } else _snwprintf(lines[nl], 200, L"  %s", tmp[k]);
                nl++;
            }
        }
    }
    if (!nl) { HoverHide(); return; }

    Serial2Ymd(serial, &y2, &m2, &d2);
    GetLocalTime(&st);
    {
        static const wchar_t* wk[7] = { L"日", L"一", L"二", L"三", L"四", L"五", L"六" };
        _snwprintf(title, 64, L"%d月%d日 星期%s", m2, d2, wk[WeekdayOf(serial)]);
    }

    h = 12 + 22 + 4 + nl * 18 + 12;
    g_hovH = h;
    if (!g_hovInit) {
        WNDCLASSEXW wc;
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = HovProc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = L"FXCalHoverC";
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        RegisterClassExW(&wc);
        g_hovInit = 1;
    }
    if (!g_hov) {
        g_hov = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE,
            L"FXCalHoverC", L"", WS_POPUP, 0, 0, w, h, NULL, NULL, GetModuleHandleW(NULL), NULL);
    }
    if (g_hovS.pix) SurfFree(&g_hovS);
    if (!SurfInit(&g_hovS, w, h)) return;
    SurfClear(&g_hovS);

    SFillRound(&g_hovS, 0, 0, w, h, 10, AC(242,32,36,44));
    SStroke(&g_hovS, 0, 0, w, h, 10, 1.0, C_CARD_BR);
    SText2(&g_hovS, 12, 12 + 11, 15, 1, C_TITLE, title, 0);
    for (i = 0; i < nl; i++) {
        int yy = 12 + 22 + 4 + i * 18 + 9;
        SText2(&g_hovS, 12, yy, 13, 0, C_BODY, lines[i], 0);
    }
    {
        POINT pt;
        RECT wa;
        int x, y3;
        GetCursorPos(&pt);
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        x = pt.x + 18;
        y3 = pt.y + 14;
        if (x + w > wa.right) x = pt.x - w - 12;
        if (x < wa.left) x = wa.left;
        if (y3 + h > wa.bottom) y3 = wa.bottom - h - 4;
        if (y3 < wa.top) y3 = wa.top;
        SetWindowPos(g_hov, HWND_TOPMOST, x, y3, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    SPresent(&g_hovS, g_hov);
    g_hovSerial = serial;
}

static void HoverRefresh(void)
{
    if (g_hovSerial > 0) HoverDraw(g_hovSerial);
}

static int SerialAtPoint(POINT pt)
{
    int c, r, first, days, offset, idx;
    if (g_L.cellW <= 0 || g_L.cellH <= 0) return 0;
    if (pt.x < g_L.gridLeft || pt.y < g_L.gridTop) return 0;
    c = (int)((pt.x - g_L.gridLeft) / g_L.cellW);
    r = (int)((pt.y - g_L.gridTop) / g_L.cellH);
    if (c < 0 || c > 6 || r < 0 || r >= g_rowsNow) return 0;
    first = Ymd2Serial(g_y, g_m, 1);
    days = DaysInMonth(g_y, g_m);
    offset = (WeekdayOf(first) + 6) % 7;
    idx = r * 7 + c - offset;
    if (idx < 0 || idx >= days) return 0;
    return first + idx;
}

static void HoverTo(int serial)
{
    if (serial <= 0) { HoverHide(); return; }
    if (serial == g_hovSerial) return;
    HoverDraw(serial);
}
static LRESULT CALLBACK HovProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);
static LRESULT CALLBACK CardProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);
static LRESULT CALLBACK MgrProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);
static void MgrShow(void);
static void CardShowReminder(void);
static void CardShowError(int year);
static int g_pendCnt = 0;
static int g_pend[2048];

/* 到期未读：serial 小于等于明天的未确认备忘录 */
static void CollectPending(void)
{
    int i, today;
    today = Ymd2Serial(g_tY, g_tM, g_tD) + 1;   /* 日期 <= 明天 就提醒 */
    g_pendCnt = 0;
    for (i = 0; i < g_nCnt && g_pendCnt < 2048; i++)
        if (!g_notes[i].ack && g_notes[i].serial <= today) g_pend[g_pendCnt++] = i;
}

static void CardDateText(int serial, wchar_t* out, int n)
{
    static const wchar_t* wk[7] = { L"日", L"一", L"二", L"三", L"四", L"五", L"六" };
    int y, m, d;
    Serial2Ymd(serial, &y, &m, &d);
    _snwprintf(out, n, L"%d年%d月%d日 星期%s", y, m, d, wk[WeekdayOf(serial)]);
}
static void CardBuildReminder(void);
/* ---------------- 分页提醒卡 / 报错卡 ---------------- */
static Surf g_crdS;
static int g_crdW = CARD_W, g_crdH = 0;
static int g_crdMode = 0;                 /* 0=备忘录提醒  1=报错 */
static wchar_t g_crdTitle[80], g_crdHead[80];
static wchar_t g_crdLines[8][200];
static int g_crdN = 0;
static int g_crdPage = 0, g_crdPages = 0;
static int g_crdItem = -1;
static RECT g_rBtnClose, g_rBtnRead, g_rBtnX;
static int g_crdDrag = 0;
static POINT g_crdPt0;
static RECT g_crdRc0;
static int g_crdInit = 0;

static LRESULT CALLBACK HovProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    (void)wp; (void)lp;
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcW(h, msg, wp, lp);
}

static void CardBuildReminder(void)
{
    int item, i;
    wchar_t tmp[8][200];
    CollectPending();
    if (!g_pendCnt) { if (g_crd) ShowWindow(g_crd, SW_HIDE); return; }
    if (g_crdPage >= g_pendCnt) g_crdPage = 0;
    g_crdMode = 0;
    g_crdPages = g_pendCnt;
    item = g_pend[g_crdPage];
    g_crdItem = item;
    _snwprintf(g_crdTitle, 80, L"备忘录提醒 · 共 %d 条", g_pendCnt);
    CardDateText(g_notes[item].serial, g_crdHead, 80);
    g_crdN = WrapText(g_notes[item].text, 24, tmp, 5);
    for (i = 0; i < g_crdN; i++) wcscpy(g_crdLines[i], tmp[i]);
}

static void CardDraw(void)
{
    int pad = 19, nl = g_crdN, i;      /* 整体按 1.2 倍放大 */
    int btnY, h, lh = 24;

    btnY = 101 + nl * lh + 12;
    h = btnY + 41 + pad;
    g_crdH = h;

    if (!g_crdInit) {
        WNDCLASSEXW wc;
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = CardProc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = L"FXCalCardC";
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        RegisterClassExW(&wc);
        g_crdInit = 1;
    }
    if (!g_crd) {
        g_crd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
            L"FXCalCardC", L"", WS_POPUP, 0, 0, g_crdW, h, NULL, NULL, GetModuleHandleW(NULL), NULL);
    }
    if (g_crdS.pix) SurfFree(&g_crdS);
    if (!SurfInit(&g_crdS, g_crdW, h)) return;
    SurfClear(&g_crdS);

    SFillRound(&g_crdS, 0, 0, g_crdW, h, 12, C_CARD_BG);
    SStroke(&g_crdS, 0, 0, g_crdW, h, 12, 1.0, C_CARD_BR);

    SText2(&g_crdS, pad, 31, 20, 1, C_TITLE, g_crdTitle, 0);
    SRect(&g_crdS, pad, 53, g_crdW - pad * 2, 1, AC(120,96,108,130));
    SText2(&g_crdS, pad, 74, 16, 0, A(255,176,130), g_crdHead, 0);
    for (i = 0; i < nl; i++)
        SText2(&g_crdS, pad, 101 + i * lh, 17, 0, C_BODY, g_crdLines[i], 0);

    /* 右上 X */
    g_rBtnX.left = g_crdW - 12 - 31; g_rBtnX.top = 12;
    g_rBtnX.right = g_rBtnX.left + 31; g_rBtnX.bottom = g_rBtnX.top + 31;
    SFillRound(&g_crdS, g_rBtnX.left, g_rBtnX.top, 31, 31, 8, AC(16,58,66,78));
    SText2(&g_crdS, g_rBtnX.left + 16, g_rBtnX.top + 16, 17, 0, AC(200,170,180,198), L"×", 1);

    /* 按钮 */
    if (g_crdMode == 0) {
        g_rBtnRead.right = g_crdW - pad; g_rBtnRead.left = g_rBtnRead.right - 115;
        g_rBtnRead.top = btnY; g_rBtnRead.bottom = btnY + 41;
        g_rBtnClose.right = g_rBtnRead.left - 12; g_rBtnClose.left = g_rBtnClose.right - 101;
        g_rBtnClose.top = btnY; g_rBtnClose.bottom = btnY + 41;
        SFillRound(&g_crdS, g_rBtnClose.left, g_rBtnClose.top, 101, 41, 10, AC(16,74,86,102));
        SStroke(&g_crdS, g_rBtnClose.left, g_rBtnClose.top, 101, 41, 10, 1.0, AC(160,120,132,156));
        SText2(&g_crdS, g_rBtnClose.left + 50, g_rBtnClose.top + 20, 17, 0, C_BODY, L"关闭", 1);
        SFillRound(&g_crdS, g_rBtnRead.left, g_rBtnRead.top, 115, 41, 10, C_BTN);
        SText2(&g_crdS, g_rBtnRead.left + 57, g_rBtnRead.top + 20, 17, 1, A(30,34,42), L"已阅读", 1);
        {
            wchar_t pg[64];
            _snwprintf(pg, 64, L"第 %d / %d 页", g_crdPage + 1, g_crdPages);
            SText2(&g_crdS, pad, h - 19, 14, 0, AC(170,160,172,194), pg, 0);
        }
    } else {
        g_rBtnClose.right = g_crdW - pad; g_rBtnClose.left = g_rBtnClose.right - 101;
        g_rBtnClose.top = btnY; g_rBtnClose.bottom = btnY + 41;
        g_rBtnRead.left = g_rBtnRead.right = g_rBtnRead.top = g_rBtnRead.bottom = -1;
        SFillRound(&g_crdS, g_rBtnClose.left, g_rBtnClose.top, 101, 41, 10, C_BTN);
        SText2(&g_crdS, g_rBtnClose.left + 50, g_rBtnClose.top + 20, 17, 1, A(30,34,42), L"知道了", 1);
    }

    {
        RECT wa;
        int x, y;
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        x = wa.right - g_crdW - 24;
        y = wa.bottom - h - 24;
        SetWindowPos(g_crd, HWND_TOPMOST, x, y, g_crdW, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    SPresent(&g_crdS, g_crd);
}
static void CardShowReminder(void)
{
    CardBuildReminder();
    if (!g_pendCnt) return;
    g_crdSilenced = 0;
    CardDraw();
}

static void CardShowError(int year)
{
    wchar_t buf[128];
    CollectPending();
    g_crdMode = 1;
    g_crdPage = 0; g_crdPages = 1; g_crdItem = -1;
    wcscpy(g_crdTitle, L"今年假期数据还没取到");
    _snwprintf(buf, 128, L"%d 年的放假安排 · 本地还没有这份数据", year);
    wcscpy(g_crdHead, buf);
    wcscpy(g_crdLines[0], L"联网后会自动重试，取到就补全假期标注。");
    wcscpy(g_crdLines[1], L"这段时间的「休 / 班」角标可能不完整。");
    g_crdN = 2;
    CardDraw();
}

static void CardNext(void)
{
    if (g_crdPage + 1 < g_crdPages) { g_crdPage++; CardBuildReminder(); CardDraw(); }
    else { if (g_crd) ShowWindow(g_crd, SW_HIDE); g_crdSilenced = 1; }
}

static LRESULT CALLBACK CardProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_LBUTTONDOWN: {
        POINT pt; pt.x = GET_X_LPARAM(lp); pt.y = GET_Y_LPARAM(lp);
        if (PtInRect(&g_rBtnX, pt)) {          /* 右上 X：整组收起 */
            ShowWindow(h, SW_HIDE);
            g_crdSilenced = 1;
            return 0;
        }
        if (PtInRect(&g_rBtnClose, pt)) {
            if (g_crdMode == 0) {              /* 关闭：只跳这一页，不改已读状态 */
                CardNext();
            } else {                           /* 报错卡只有一个按钮 */
                ShowWindow(h, SW_HIDE);
                g_crdSilenced = 1;
            }
            return 0;
        }
        if (g_crdMode == 0 && PtInRect(&g_rBtnRead, pt)) {
            if (g_crdItem >= 0 && g_crdItem < g_nCnt) {
                g_notes[g_crdItem].ack = 1;
                NotesSave();
                ApplyLayout();
            }
            CardNext();
            return 0;
        }
        g_crdDrag = 1;
        g_crdPt0 = pt;
        GetWindowRect(h, &g_crdRc0);
        SetCapture(h);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (g_crdDrag) {
            POINT now; GetCursorPos(&now);
            SetWindowPos(h, NULL, g_crdRc0.left + (now.x - (g_crdRc0.left + g_crdPt0.x)),
                         g_crdRc0.top + (now.y - (g_crdRc0.top + g_crdPt0.y)), 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (g_crdDrag) { g_crdDrag = 0; ReleaseCapture(); }
        return 0;
    case WM_RBUTTONUP:
        ShowWindow(h, SW_HIDE);
        g_crdSilenced = 1;
        return 0;
    case WM_NCHITTEST:
        return HTCLIENT;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

/* ---------------- 备忘录管理窗口（原生控件，配色跟随系统） ---------------- */
#define MGR_W 520
#define MGR_H 566
#define MGR_ID_DATE   1001
#define MGR_ID_TEXT   1002
#define MGR_ID_LIST   1003
#define MGR_ID_SAVE   200
#define MGR_ID_NEW    201
#define MGR_ID_DEL    202
#define MGR_ID_UNREAD 203

static HWND g_mgr;
static HWND g_edD, g_edT, g_lv;
static HFONT g_mgrFont;
static int g_mgrSel = -1, g_mgrInit = 0;

static void MgrRefill(void);
static void MgrLoad(int idx);

static int MgrDateSerial(void)
{
    SYSTEMTIME st;
    if (!g_edD) return -1;
    if (SendMessageW(g_edD, DTM_GETSYSTEMTIME, 0, (LPARAM)&st) != GDT_VALID) return -1;
    if (st.wYear < 1900 || st.wYear > 2100) return -1;
    return Ymd2Serial((int)st.wYear, (int)st.wMonth, (int)st.wDay);
}

static void MgrSetDate(int serial)
{
    SYSTEMTIME st;
    int y, m, d;
    if (!g_edD) return;
    Serial2Ymd(serial, &y, &m, &d);
    ZeroMemory(&st, sizeof(st));
    st.wYear = (WORD)y; st.wMonth = (WORD)m; st.wDay = (WORD)d;
    SendMessageW(g_edD, DTM_SETSYSTEMTIME, GDT_VALID, (LPARAM)&st);
}

static void MgrGetText(wchar_t* out, int cap)
{
    if (!g_edT) { out[0] = 0; return; }
    SendMessageW(g_edT, WM_GETTEXT, (WPARAM)cap, (LPARAM)out);
    out[cap - 1] = 0;
}

static void NoteSort(void)
{
    int i, j;
    for (i = 0; i < g_nCnt; i++) {
        for (j = i + 1; j < g_nCnt; j++) {
            if (g_notes[j].serial < g_notes[i].serial) {
                Note t = g_notes[i]; g_notes[i] = g_notes[j]; g_notes[j] = t;
            }
        }
    }
}

static void MgrRefill(void)
{
    int i;
    if (!g_lv) return;
    SendMessageW(g_lv, WM_SETREDRAW, 0, 0);
    ListView_DeleteAllItems(g_lv);
    for (i = 0; i < g_nCnt; i++) {
        wchar_t date[32], state[16], one[600];
        const wchar_t* s = g_notes[i].text;
        int k, y, m, d, n = 0;
        LVITEMW it;
        Serial2Ymd(g_notes[i].serial, &y, &m, &d);
        _snwprintf(date, 32, L"%04d-%02d-%02d", y, m, d);
        while (s[n] && s[n] != L'\n' && s[n] != L'\r' && n < 599) { one[n] = s[n]; n++; }
        one[n] = 0;
        for (k = 0; k < n; k++) if (one[k] == L'\t') one[k] = L' ';
        wcscpy(state, g_notes[i].ack ? L"已读" : L"未读");
        ZeroMemory(&it, sizeof(it));
        it.mask = LVIF_TEXT; it.iItem = i; it.iSubItem = 0; it.pszText = date;
        SendMessageW(g_lv, LVM_INSERTITEMW, 0, (LPARAM)&it);
        ListView_SetItemText(g_lv, i, 1, state);
        ListView_SetItemText(g_lv, i, 2, one);
    }
    SendMessageW(g_lv, WM_SETREDRAW, 1, 0);
    InvalidateRect(g_lv, NULL, TRUE);
    if (g_mgrSel >= 0 && g_mgrSel < g_nCnt) {
        ListView_SetItemState(g_lv, g_mgrSel, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(g_lv, g_mgrSel, FALSE);
    }
}

static void MgrLoad(int idx)
{
    g_mgrSel = idx;
    if (idx >= 0 && idx < g_nCnt) {
        MgrSetDate(g_notes[idx].serial);
        SetWindowTextW(g_edT, g_notes[idx].text);
    }
    if (g_lv && idx >= 0 && idx < g_nCnt) {
        ListView_SetItemState(g_lv, idx, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    }
}

static void MgrAfterChange(void)
{
    NoteSort();
    NotesSave();
    ApplyLayout();
    HoverRefresh();
    if (g_hwnd) InvalidateRect(g_hwnd, NULL, FALSE);
    MgrRefill();
}

static void MgrAction(int id)
{
    if (id == MGR_ID_SAVE) {
        int serial = MgrDateSerial();
        wchar_t txt[4096];
        if (serial < 0) {
            MessageBoxW(g_mgr, L"请先选择日期。", L"备忘录", MB_OK | MB_ICONWARNING);
            return;
        }
        MgrGetText(txt, 4000);
        if (!txt[0]) {
            MessageBoxW(g_mgr, L"内容不能为空。", L"备忘录", MB_OK | MB_ICONWARNING);
            return;
        }
        if (g_mgrSel >= 0 && g_mgrSel < g_nCnt) {
            g_notes[g_mgrSel].serial = serial;
            free(g_notes[g_mgrSel].text);
            g_notes[g_mgrSel].text = _wcsdup(txt);
        } else {
            NotePush(serial, 0, txt);
        }
        g_mgrSel = -1;
        MgrAfterChange();
        SetWindowTextW(g_edT, L"");
    } else if (id == MGR_ID_NEW) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        g_mgrSel = -1;
        MgrSetDate(Ymd2Serial(st.wYear, st.wMonth, st.wDay));
        SetWindowTextW(g_edT, L"");
        ListView_SetItemState(g_lv, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
        if (g_edT) SetFocus(g_edT);
    } else if (id == MGR_ID_DEL) {
        if (g_mgrSel >= 0 && g_mgrSel < g_nCnt) {
            int i;
            free(g_notes[g_mgrSel].text);
            for (i = g_mgrSel; i < g_nCnt - 1; i++) g_notes[i] = g_notes[i + 1];
            g_nCnt--;
            g_mgrSel = -1;
            SetWindowTextW(g_edT, L"");
            MgrAfterChange();
        }
    } else if (id == MGR_ID_UNREAD) {
        if (g_mgrSel >= 0 && g_mgrSel < g_nCnt) {
            g_notes[g_mgrSel].ack = 0;
            MgrAfterChange();
        }
    }
}

static LRESULT CALLBACK MgrProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case MGR_ID_SAVE: MgrAction(MGR_ID_SAVE); return 0;
        case MGR_ID_NEW: MgrAction(MGR_ID_NEW); return 0;
        case MGR_ID_DEL: MgrAction(MGR_ID_DEL); return 0;
        case MGR_ID_UNREAD: MgrAction(MGR_ID_UNREAD); return 0;
        }
        break;
    case WM_NOTIFY: {
        LPNMHDR nh = (LPNMHDR)lp;
        if (nh->idFrom == MGR_ID_LIST) {
            if (nh->code == NM_CLICK || nh->code == NM_DBLCLK) {
                int idx = ((LPNMITEMACTIVATE)lp)->iItem;
                if (idx >= 0 && idx < g_nCnt) MgrLoad(idx);
                return 0;
            }
            if (nh->code == NM_CUSTOMDRAW) {
                LPNMLVCUSTOMDRAW cd = (LPNMLVCUSTOMDRAW)lp;
                if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
                if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                    int idx = (int)cd->nmcd.dwItemSpec;
                    if (idx >= 0 && idx < g_nCnt && !g_notes[idx].ack) {
                        cd->clrText = RGB(198, 74, 56);
                        return CDRF_NEWFONT;
                    }
                }
                return CDRF_DODEFAULT;
            }
        }
        break;
    }
    case WM_CLOSE:
        ShowWindow(h, SW_HIDE);
        return 0;
    case WM_DESTROY:
        g_mgr = NULL; g_edD = g_edT = g_lv = NULL;
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static void MgrCreate(void)
{
    WNDCLASSEXW wc;
    HWND lab;
    if (g_mgr) return;
    if (!g_mgrInit) {
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = MgrProc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"FXCalMgrC";
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        RegisterClassExW(&wc);
        g_mgrInit = 1;
    }
    g_mgr = CreateWindowExW(0, L"FXCalMgrC", L"备忘录",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, MGR_W, MGR_H,
        NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (!g_mgr) return;
    if (!g_mgrFont) g_mgrFont = MakeFont(14, 0);

    lab = CreateWindowExW(0, L"STATIC", L"日期", WS_CHILD | WS_VISIBLE, 16, 20, 40, 22, g_mgr, NULL, GetModuleHandleW(NULL), NULL);
    SendMessageW(lab, WM_SETFONT, (WPARAM)g_mgrFont, TRUE);
    g_edD = CreateWindowExW(0, DATETIMEPICK_CLASSW, L"",
        WS_CHILD | WS_VISIBLE | DTS_SHORTDATEFORMAT,
        60, 16, 160, 26, g_mgr, (HMENU)MGR_ID_DATE, GetModuleHandleW(NULL), NULL);
    SendMessageW(g_edD, WM_SETFONT, (WPARAM)g_mgrFont, TRUE);

    lab = CreateWindowExW(0, L"STATIC", L"内容", WS_CHILD | WS_VISIBLE, 16, 56, 40, 22, g_mgr, NULL, GetModuleHandleW(NULL), NULL);
    SendMessageW(lab, WM_SETFONT, (WPARAM)g_mgrFont, TRUE);
    g_edT = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL,
        16, 76, 488, 118, g_mgr, (HMENU)MGR_ID_TEXT, GetModuleHandleW(NULL), NULL);
    SendMessageW(g_edT, WM_SETFONT, (WPARAM)g_mgrFont, TRUE);

    {
        struct { int id; const wchar_t* t; int x, w2; } bs[4] = {
            { MGR_ID_SAVE, L"保存", 16, 88 },
            { MGR_ID_NEW, L"新增", 112, 88 },
            { MGR_ID_DEL, L"删除选中", 208, 104 },
            { MGR_ID_UNREAD, L"标记未读", 320, 104 }
        };
        int i;
        for (i = 0; i < 4; i++) {
            HWND b = CreateWindowExW(0, L"BUTTON", bs[i].t,
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                bs[i].x, 206, bs[i].w2, 30, g_mgr, (HMENU)(UINT_PTR)bs[i].id, GetModuleHandleW(NULL), NULL);
            SendMessageW(b, WM_SETFONT, (WPARAM)g_mgrFont, TRUE);
        }
    }
    g_lv = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
        WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER,
        16, 250, 488, MGR_H - 292, g_mgr, (HMENU)MGR_ID_LIST, GetModuleHandleW(NULL), NULL);
    SendMessageW(g_lv, WM_SETFONT, (WPARAM)g_mgrFont, TRUE);
    ListView_SetExtendedListViewStyle(g_lv, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_GRIDLINES);
    {
        LVCOLUMNW c;
        ZeroMemory(&c, sizeof(c));
        c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        c.cx = 100; c.pszText = L"日期"; c.iSubItem = 0;
        SendMessageW(g_lv, LVM_INSERTCOLUMNW, 0, (LPARAM)&c);
        c.cx = 66; c.pszText = L"状态"; c.iSubItem = 1;
        SendMessageW(g_lv, LVM_INSERTCOLUMNW, 1, (LPARAM)&c);
        c.cx = 300; c.pszText = L"内容"; c.iSubItem = 2;
        SendMessageW(g_lv, LVM_INSERTCOLUMNW, 2, (LPARAM)&c);
    }
}

static void MgrShow(void)
{
    RECT wa;
    int w, h;
    if (!g_mgr) MgrCreate();
    if (!g_mgr) return;
    GetWindowRect(g_mgr, &wa);
    w = wa.right - wa.left;
    h = wa.bottom - wa.top;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    SetWindowPos(g_mgr, HWND_TOP, wa.left + (wa.right - wa.left - w) / 2,
                 wa.top + (wa.bottom - wa.top - h) / 2, w, h, SWP_NOACTIVATE);
    g_mgrSel = -1;
    SetWindowTextW(g_edT, L"");
    if (g_nCnt > 0) MgrLoad(0); else {
        SYSTEMTIME st;
        GetLocalTime(&st);
        MgrSetDate(Ymd2Serial(st.wYear, st.wMonth, st.wDay));
    }
    MgrRefill();
    ShowWindow(g_mgr, SW_SHOW);
    SetForegroundWindow(g_mgr);
    SetFocus(g_edT);
}/* ================================================================
 * 假期数据自动更新
 *   有本地文件：每 60 天检查一次；
 *   没有本地文件：每 2 小时检查一次；
 *   每次检查内失败就停 10 秒再试，最多 10 次；
 *   10 次全失败 → 右下角报错卡。
 * ================================================================ */
#include <urlmon.h>

static volatile LONG g_holStop = 0;
static HANDLE g_holThread = NULL;
static long long g_holLastTry[4] = { 0, 0, 0, 0 };
static int g_holSeenYear[4] = { 0, 0, 0, 0 };
static int g_holErrKey[4] = { 0, 0, 0, 0 };   /* 当年数据的报错卡，一天最多弹一次 */

static long long NowSec(void) { return (long long)time(NULL); }

static long long FileAgeSec(const wchar_t* path)
{
    WIN32_FILE_ATTRIBUTE_DATA d;
    ULARGE_INTEGER u;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &d)) return -1;
    u.LowPart = d.ftLastWriteTime.dwLowDateTime;
    u.HighPart = d.ftLastWriteTime.dwHighDateTime;
    return NowSec() - ((long long)(u.QuadPart / 10000000LL) - 11644473600LL);
}

static int HolWait(long long sec)
{
    long long i;
    for (i = 0; i < sec; i++) {
        if (g_holStop) return 1;
        Sleep(1000);
    }
    return g_holStop ? 1 : 0;
}

static int HolDownload(int year)
{
    wchar_t url[512], tmp[MAX_PATH], dir[MAX_PATH], dst[MAX_PATH];
    HANDLE fp;
    char buf[4096];
    size_t n;
    int ok = 0;

    _snwprintf(dir, MAX_PATH, L"%s\\假期数据", g_root);
    CreateDirectoryW(dir, NULL);
    _snwprintf(url, 512, L"https://raw.githubusercontent.com/NateScarlet/holiday-cn/master/%d.json", year);
    _snwprintf(tmp, MAX_PATH, L"%s\\_dl_%d.json", dir, year);
    DeleteFileW(tmp);
    if (URLDownloadToFileW(NULL, url, tmp, 0, NULL) != S_OK) {
        DeleteFileW(tmp);
        return 0;
    }
    fp = _wfopen(tmp, L"rb");
    if (!fp) { DeleteFileW(tmp); return 0; }
    n = fread(buf, 1, sizeof(buf) - 1, fp);
    fclose(fp);
    if (n > 100) {
        buf[n] = 0;
        ok = strstr(buf, "\"date\"") != NULL;
    }
    if (!ok) { DeleteFileW(tmp); return 0; }

    _snwprintf(dst, MAX_PATH, L"%s\\%d.json", dir, year);
    DeleteFileW(dst);
    if (!MoveFileW(tmp, dst)) { DeleteFileW(tmp); return 0; }
    return 1;
}

static DWORD WINAPI HolThreadProc(LPVOID p)
{
    (void)p;
    while (!g_holStop) {
        SYSTEMTIME st;
        int yy, slot;
        GetLocalTime(&st);
        for (yy = st.wYear; yy <= st.wYear + 1; yy++) {
            wchar_t path[MAX_PATH];
            long long age, now;
            int missing, gate, future, firstTry, tries;
            slot = yy - st.wYear;
            if (slot < 0 || slot > 3) continue;
            future = (yy > st.wYear);
            _snwprintf(path, MAX_PATH, L"%s\\假期数据\\%d.json", g_root, yy);
            age = FileAgeSec(path);
            missing = (age < 0);
            /* 下一年的安排一般到 10 月底、11 月才公布：此前既不请求，也不提示，
               免得每年上半年一直报“下载失败” */
            if (future && missing && st.wMonth < 10) continue;
            now = NowSec();
            gate = missing ? (future ? 12 * 3600 : 7200) : (60 * 86400);
            if (g_holSeenYear[slot] && g_holLastTry[slot] && (now - g_holLastTry[slot] < gate)) continue;
            if (!missing && age < 60LL * 86400) continue;
            firstTry = g_holSeenYear[slot] ? 0 : 1;
            tries = firstTry ? 10 : 3;
            g_holSeenYear[slot] = 1;
            g_holLastTry[slot] = now;
            {
                int t, ok = 0;
                for (t = 0; t < tries; t++) {
                    if (g_holStop) break;
                    if (HolDownload(yy)) { ok = 1; break; }
                    if (t < tries - 1) { if (HolWait(firstTry ? 10 : 5)) break; }
                }
                if (ok) {
                    if (g_hwnd) PostMessageW(g_hwnd, 0x8101, (WPARAM)yy, 0);
                } else if (!future && missing) {
                    /* 只有“今年该有却没有”才提示；刷新年内旧数据失败不打扰用户 */
                    SYSTEMTIME nst;
                    int key;
                    GetLocalTime(&nst);
                    key = nst.wYear * 10000 + nst.wMonth * 100 + nst.wDay;
                    if (g_holErrKey[slot] != key) {
                        g_holErrKey[slot] = key;
                        if (g_hwnd) PostMessageW(g_hwnd, 0x8102, (WPARAM)yy, 0);
                    }
                }
            }
        }
        if (HolWait(60)) break;
    }
    return 0;
}

static void HolStart(void)
{
    if (g_holThread) return;
    g_holStop = 0;
    g_holThread = CreateThread(NULL, 0, HolThreadProc, NULL, 0, NULL);
}

static void HolStopNow(void)
{
    g_holStop = 1;
    if (g_holThread) { WaitForSingleObject(g_holThread, 3000); CloseHandle(g_holThread); g_holThread = NULL; }
}

/* ================================================================
 * 入口
 * ================================================================ */
static void ReadRoot(void)
{
    wchar_t exe[MAX_PATH];
    wchar_t* p;
    GetModuleFileNameW(NULL, exe, MAX_PATH);
    p = wcsrchr(exe, L'\\');
    if (p) *p = 0;
    wcscpy(g_root, exe);
    _snwprintf(g_ini, MAX_PATH, L"%s\\月历.ini", g_root);
}

/* ---------- 独立运行入口（C版单独编译时用） ---------- */
#ifndef IN_SUITE
int WINAPI wWinMain(HINSTANCE hi, HINSTANCE hp, LPWSTR cmd, int show)
{
    WNDCLASSEXW wc;
    MSG msg;
    HANDLE mtx;
    SYSTEMTIME st;
    (void)hp; (void)cmd; (void)show;

    mtx = CreateMutexW(NULL, TRUE, L"FXCalendarC_Single");
    if (mtx && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND old = FindWindowW(L"FXCalendarC", NULL);
        if (old) { ShowWindow(old, SW_SHOWNOACTIVATE); SetForegroundWindow(old); }
        return 0;
    }

    ReadRoot();
    LoadCfg();

    GetLocalTime(&st);
    g_tY = st.wYear; g_tM = st.wMonth; g_tD = st.wDay;
    g_y = g_tY; g_m = g_tM;
    LoadHolidays(g_y);
    NotesLoad();

    if (__argc > 2 && _wcsicmp(__wargv[1], L"/month") == 0) {
        g_y = _wtoi(__wargv[2]);
        if (__argc > 3) g_m = _wtoi(__wargv[3]);
        if (g_holYear != g_y) LoadHolidays(g_y);
    }

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = CalProc;
    wc.hInstance = hi;
    wc.lpszClassName = L"FXCalendarC";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(1));
    RegisterClassExW(&wc);

    g_rowsNow = RowsForMonth(g_y, g_m);
    CalcLayout(g_cfgW, g_rowsNow);
    RebuildBuffers(g_cfgW, g_L.height);
    if (g_left < 0) { g_left = 40; g_top = 60; }

    g_hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        L"FXCalendarC", APP_NAME, WS_POPUP | WS_CLIPCHILDREN,
        g_left, g_top, g_cfgW, g_L.height, NULL, NULL, hi, NULL);
    if (!g_hwnd) return 1;

    ApplyExStyle();
    Render();
    Present();
    ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
    if (g_embed) DoEmbed();
    if (!g_visible) ShowWindow(g_hwnd, SW_HIDE);
    SetTimer(g_hwnd, 1, 30000, NULL);
    SetTimer(g_hwnd, 2, 20000, NULL);

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (mtx) CloseHandle(mtx);
    return 0;
}
#else
/* ---------- 并入 桌面组件套件.exe：由 main.c 直接调用 ---------- */
BOOL CalAlive(void) { return g_hwnd != NULL && IsWindow(g_hwnd); }

HWND CalCreate(HINSTANCE hi, const wchar_t* root)
{
    WNDCLASSEXW wc;
    SYSTEMTIME st;

    if (CalAlive()) { ShowWindow(g_hwnd, SW_SHOWNOACTIVATE); return g_hwnd; }

    if (root && root[0]) {
        wcscpy(g_root, root);
        _snwprintf(g_ini, MAX_PATH, L"%s\\月历.ini", g_root);
    } else ReadRoot();
    LoadCfg();
    GetLocalTime(&st);
    g_tY = st.wYear; g_tM = st.wMonth; g_tD = st.wDay;
    g_y = g_tY; g_m = g_tM;
    LoadHolidays(g_y);
    NotesLoad();

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = CalProc;
    wc.hInstance = hi;
    wc.lpszClassName = L"FXCalendarC";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(1));
    { static BOOL reg = FALSE; if (!reg) { RegisterClassExW(&wc); reg = TRUE; } }

    g_rowsNow = RowsForMonth(g_y, g_m);
    CalcLayout(g_cfgW, g_rowsNow);
    RebuildBuffers(g_cfgW, g_L.height);
    if (g_left < 0) { g_left = 40; g_top = 60; }

    g_hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        L"FXCalendarC", APP_NAME, WS_POPUP | WS_CLIPCHILDREN,
        g_left, g_top, g_cfgW, g_L.height, NULL, NULL, hi, NULL);
    if (!g_hwnd) return NULL;

    ApplyExStyle();
    Render();
    Present();
    ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
    if (g_embed) DoEmbed();
    if (!g_visible) ShowWindow(g_hwnd, SW_HIDE);
    SetTimer(g_hwnd, 1, 30000, NULL);
    SetTimer(g_hwnd, 2, 20000, NULL);
    HolStart();
    return g_hwnd;
}
void CalShow(void)
{
    if (!CalAlive()) return;
    g_visible = 1;
    ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
    if (g_embed) DoEmbed();
    SaveCfg();
}
void CalHide(void)
{
    if (!CalAlive()) return;
    g_visible = 0;
    ShowWindow(g_hwnd, SW_HIDE);
    SaveCfg();
}
void CalQuit(void) { if (CalAlive()) PostMessageW(g_hwnd, CAL_QUIT, 0, 0); }
BOOL CalVisible(void) { return CalAlive() && IsWindowVisible(g_hwnd); }
#endif
