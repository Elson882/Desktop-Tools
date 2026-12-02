#include <windows.h>
#include <math.h>
#include "layout.h"

static int Clamp(int v, int lo, int hi)
{
    if (hi < lo) return lo;
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int R(double v)
{
    return (int)floor(v + 0.5);
}

static void PrimaryWorkArea(RECT* rc)
{
    POINT pt = { 0, 0 };
    HMONITOR mon;
    MONITORINFO mi;

    if (GetCursorPos(&pt)) {
        mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    } else {
        mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    }
    ZeroMemory(&mi, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        *rc = mi.rcWork;
        return;
    }
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, rc, 0)) {
        rc->left = 0;
        rc->top = 0;
        rc->right = GetSystemMetrics(SM_CXSCREEN);
        rc->bottom = GetSystemMetrics(SM_CYSCREEN);
    }
}

/* 月历在 6 行月份时的最大高度；计算与 calendar.c 的 CalcLayout 保持一致，
 * 这样上方的月历无论 5 行还是 6 行都不会压到下面的性能监视器。 */
static int CalendarMaxHeight(int w)
{
    int pad, innerW, headerH, weekH, cellH;
    double cellW;

    pad = (int)fmax(4, R(w * 0.0135));
    innerW = w - pad * 2;
    headerH = (int)fmax(34, R(w * 0.1180));
    weekH = (int)fmax(15, R(w * 0.0405));
    cellW = innerW / 7.0;
    cellH = R(cellW * 0.760);
    return R(pad + headerH + weekH + 6 * cellH + pad * 0.8);
}

void SuiteDefaultLayout(SuiteLayout* o)
{
    RECT wa;
    int W, H;
    int noteW, noteH, marginR, noteY;
    int calW, calY, gapX, monW, monH, gapY;
    double sx, sy;

    if (!o) return;
    ZeroMemory(o, sizeof(*o));
    PrimaryWorkArea(&wa);
    W = wa.right - wa.left;
    H = wa.bottom - wa.top;
    if (W < 640 || H < 480) {
        wa.left = 0; wa.top = 0;
        W = GetSystemMetrics(SM_CXSCREEN);
        H = GetSystemMetrics(SM_CYSCREEN);
    }

    /* 以 2222 现场（3440×1380 工作区）为基准做比例缩放 */
    sx = (double)W / 3440.0;
    sy = (double)H / 1380.0;

    noteW   = Clamp(R(311 * sx), 250, 380);       /* 细长便签 */
    noteH   = Clamp(R(901 * sy), 420, H - 20);    /* 约 65% 屏高 */
    marginR = Clamp(R(122 * sx), 16, 160);        /* 右侧留白，防裁切 */
    noteY   = Clamp(R(40 * sy), 12, 64);

    calW    = Clamp(R(703 * sx), 460, 900);       /* 月历在上 */
    calY    = Clamp(R(18 * sy), 8, 48);
    gapX    = Clamp(R(13 * sx), 6, 24);           /* 月历/便签间距 */
    monW    = Clamp(R(620 * sx), 400, 800);       /* 监视器在下 */
    monH    = Clamp(R(380 * sy), 240, 520);
    gapY    = Clamp(R(17 * sy), 8, 28);            /* 月历/监视器间距 */

    o->noteW = noteW;
    o->noteH = noteH;
    o->noteY = wa.top + noteY;
    o->noteX = wa.right - noteW - marginR;

    o->calW = calW;
    o->calY = wa.top + calY;
    o->calX = o->noteX - gapX - calW;
    if (o->calX < wa.left + 8) o->calX = wa.left + 8;

    o->monW = monW;
    o->monH = monH;
    o->monX = o->calX + (calW - monW) / 2;        /* 在月历下方居中 */
    o->monY = o->calY + CalendarMaxHeight(calW) + gapY;
    if (o->monY + o->monH > wa.bottom - 8) {
        o->monH = wa.bottom - 8 - o->monY;
        if (o->monH < 160) o->monH = 160;
    }
}
