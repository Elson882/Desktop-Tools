/*
 * 桌面组件套件 · 原生 C 版主程序
 * ---------------------------------------------------------------
 * 纯 Win32 API（user32 / gdi32 / shell32 / advapi32），零第三方依赖。
 * 只做“总控”：托盘图标、多层菜单、组件启停与隐藏、向组件下发命令、
 * 关于/操作说明窗口、开机自启、退出。
 * 四个窗口（月历、便签、性能监视器、任务栏小窗）全部由本进程内的 C 代码实现，单 exe 运行。
 *
 * 构建：build.cmd（gcc -municode -mwindows）
 */

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WINVER 0x0601
#define _WIN32_WINNT 0x0601

#include <windows.h>
#include "suitemenu.h"
#include "taskbar.h"
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <string.h>

#define APP_NAME L"桌面组件套件"
#define APP_VER  L"1.2.15"

/* ---------------- 颜色 ---------------- */
#define CLR_BG     RGB(30, 34, 42)
#define CLR_BG2    RGB(38, 43, 53)
#define CLR_TEXT   RGB(232, 238, 248)
#define CLR_SUB    RGB(150, 160, 178)
#define CLR_CORAL  RGB(255, 122, 90)

/* ---------------- 组件 ---------------- */
enum { C_MON = 0, C_CAL = 1, C_NOTE = 2, C_COUNT = 3 };

typedef struct {
    const wchar_t* title;
    const wchar_t* ini;       /* 配置文件 */
    const wchar_t* inisec;    /* ini 里的节名 */
    HWND   wnd;               /* 本进程内的组件窗口 */
} Comp;

static Comp g_comp[C_COUNT] = {
    { L"性能监视器", L"资源监控.ini", L"sysinfo",  NULL },
    { L"桌面月历",   L"月历.ini",     L"calendar", NULL },
    { L"桌面便签",   L"便签.ini",     L"note",     NULL },
};

/* 菜单命令号 */
enum {
    ID_MON_TOGGLE = 1001, ID_MON_EMBED = 1002, ID_MON_RESTART = 1003, ID_MON_QUIT = 1004,
    ID_CAL_TOGGLE = 1011, ID_CAL_PREV = 1012, ID_CAL_NEXT = 1013, ID_CAL_TODAY = 1014,
    ID_CAL_MEMO = 1015, ID_CAL_ALERT = 1016, ID_CAL_LOCK = 1017, ID_CAL_MOUSE = 1018,
    ID_CAL_EMBED = 1019, ID_CAL_RESTART = 1020, ID_CAL_QUIT = 1021, ID_CAL_NATIVE = 1022,
    ID_NOTE_TOGGLE = 1031, ID_NOTE_RESTART = 1033, ID_NOTE_QUIT = 1034, ID_NOTE_EMBED = 1035,
    ID_ALL_SHOW = 1041, ID_ALL_HIDE = 1042, ID_ALL_RESTART = 1043,
    ID_MEMO_MGR = 1051, ID_MEMO_ALERT = 1052, ID_MEMO_FILE = 1053,
    ID_AUTOSTART = 1061,
    ID_ABOUT = 1071, ID_HELP = 1072, ID_OPENDIR = 1073,
    ID_EXIT = 1081,
    IDC_OPEN_DIR = 2001
};

/* 月历遥控消息（与 桌面月历.ps1 约定） */
#define CAL_MGR     0x8001
#define CAL_ALERT   0x8002
#define CAL_MOUSE   0x8003
#define CAL_LOCK    0x8004
#define CAL_EMBED   0x8005
#define CAL_TODAY   0x8006
#define CAL_PREV    0x8007
#define CAL_NEXT    0x8008
#define CAL_HIDE    0x8009
#define CAL_SHOW    0x800A
#define CAL_QUIT    0x800B

/* ---------------- 全局 ---------------- */
static wchar_t g_root[MAX_PATH];
static HINSTANCE g_hInst;
static HWND  g_hwnd;
static HICON g_icon;
static UINT  MSG_TRAY;
static UINT  MSG_TASKBAR;
static HBRUSH g_brDark;
static HFONT g_fontUI;
static int g_dpi = 96;

/* 前置声明 */
static void TrayAdd(void);
static void TrayRemove(void);

/* 原生月历模块（calendar.c，同一进程内） */
HWND CalCreate(HINSTANCE hi, const wchar_t* root);
void CalShow(void);
void CalHide(void);
void CalQuit(void);
BOOL CalAlive(void);

HWND NoteCreate(HINSTANCE hi, const wchar_t* root);
void NoteShow(void);
void NoteHide(void);
void NoteQuit(void);
BOOL NoteAlive(void);

HWND MonCreate(HINSTANCE hi, const wchar_t* root);
void MonShow(void);
void MonHide(void);
void MonQuit(void);
BOOL MonAlive(void);

/* ================================================================
 * 小工具
 * ================================================================ */
static void PathJoin(wchar_t* out, int cch, const wchar_t* dir, const wchar_t* name)
{
    _snwprintf(out, (size_t)cch, L"%s\\%s", dir, name);
    out[cch - 1] = 0;
}

static BOOL FileExists(const wchar_t* path)
{
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static void WriteAnsiFile(const wchar_t* path, const char* text)
{
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD n = 0;
    WriteFile(h, text, (DWORD)strlen(text), &n, NULL);
    CloseHandle(h);
}

static int Scale(int v)
{
    return MulDiv(v, g_dpi, 96);
}

static HFONT MakeFont(int pt, int weight)
{
    LOGFONTW lf;
    ZeroMemory(&lf, sizeof(lf));
    lf.lfHeight = -MulDiv(pt, g_dpi, 72);
    lf.lfWeight = weight;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy(lf.lfFaceName, L"Microsoft YaHei");
    return CreateFontIndirectW(&lf);
}

/* ================================================================
 * 组件状态与控制（四个窗口都在本进程内）
 * ================================================================ */
static BOOL CompRunning(int i)
{
    if (i == C_CAL) return CalAlive();
    if (i == C_NOTE) return NoteAlive();
    if (i == C_MON) return MonAlive();
    return FALSE;
}

static HWND CompWnd(int i)
{
    if (i == C_CAL) {
        if (CalAlive()) {
            if (!g_comp[C_CAL].wnd || !IsWindow(g_comp[C_CAL].wnd))
                g_comp[C_CAL].wnd = CalCreate(g_hInst, g_root);
            return g_comp[C_CAL].wnd;
        }
        return NULL;
    }
    if (i == C_NOTE) {
        if (NoteAlive()) {
            if (!g_comp[C_NOTE].wnd || !IsWindow(g_comp[C_NOTE].wnd))
                g_comp[C_NOTE].wnd = NoteCreate(g_hInst, g_root);
            return g_comp[C_NOTE].wnd;
        }
        return NULL;
    }
    if (i == C_MON) {
        if (MonAlive()) {
            if (!g_comp[C_MON].wnd || !IsWindow(g_comp[C_MON].wnd))
                g_comp[C_MON].wnd = MonCreate(g_hInst, g_root);
            return g_comp[C_MON].wnd;
        }
        return NULL;
    }
    return NULL;
}

static BOOL CompVisible(int i)
{
    HWND h = CompWnd(i);
    return h && IsWindowVisible(h);
}

static BOOL StartComp(int i)
{
    Comp* c = &g_comp[i];
    if (CompRunning(i)) return TRUE;
    if (i == C_CAL)      c->wnd = CalCreate(g_hInst, g_root);
    else if (i == C_NOTE) c->wnd = NoteCreate(g_hInst, g_root);
    else if (i == C_MON)  c->wnd = MonCreate(g_hInst, g_root);
    else return FALSE;
    if (!c->wnd) return FALSE;
    return TRUE;
}

static void StopComp(int i, BOOL quiet)
{
    (void)quiet;
    if (i == C_CAL) {
        if (CalAlive()) CalQuit();
    } else if (i == C_NOTE) {
        NoteQuit();
    } else if (i == C_MON) {
        MonQuit();
    }
    g_comp[i].wnd = NULL;
}

static void HideComp(int i)
{
    if (!CompRunning(i)) return;
    if (i == C_CAL) CalHide();
    else if (i == C_NOTE) NoteHide();
    else if (i == C_MON) MonHide();
}

static void ShowComp(int i)
{
    if (!CompRunning(i)) { StartComp(i); return; }
    if (i == C_CAL) CalShow();
    else if (i == C_NOTE) NoteShow();
    else if (i == C_MON) MonShow();
}

static void RestartComp(int i)
{
    StopComp(i, TRUE);
    Sleep(600);
    StartComp(i);
}

static void ToggleComp(int i)
{
    if (!CompRunning(i)) { StartComp(i); return; }
    if (CompVisible(i)) HideComp(i);
    else ShowComp(i);
}

static void SendCal(int msg)
{
    HWND h;
    if (!CalAlive()) {
        if (!StartComp(C_CAL)) return;
    }
    h = g_comp[C_CAL].wnd;
    if (!h || !IsWindow(h)) h = CalCreate(g_hInst, g_root);
    if (h) PostMessageW(h, msg, 0, 0);
}

static void OpenPath(const wchar_t* path)
{
    if (FileExists(path)) ShellExecuteW(NULL, L"open", path, NULL, NULL, SW_SHOWNORMAL);
    else {
        wchar_t dir[MAX_PATH];
        wcscpy(dir, path);
        {
            wchar_t* p = wcsrchr(dir, L'\\');
            if (p) *p = 0;
        }
        ShellExecuteW(NULL, L"open", dir, NULL, NULL, SW_SHOWNORMAL);
    }
}

/* ================================================================
 * 开机自启（HKCU Run）
 * ================================================================ */
static BOOL AutoStartOn(void)
{
    HKEY hk;
    wchar_t v[MAX_PATH * 2];
    DWORD cb = sizeof(v);
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
            0, KEY_READ, &hk) != 0) return FALSE;
    BOOL on = RegQueryValueExW(hk, APP_NAME, 0, NULL, (LPBYTE)v, &cb) == 0;
    RegCloseKey(hk);
    return on;
}

static void SetAutoStart(BOOL on)
{
    HKEY hk;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
            0, KEY_SET_VALUE, &hk) != 0) {
        MessageBoxW(g_hwnd, L"没有权限修改开机自启（注册表 HKCU\\...\\Run）。",
                    APP_NAME, MB_ICONWARNING);
        return;
    }
    if (on) {
        wchar_t path[MAX_PATH], val[MAX_PATH + 4];
        GetModuleFileNameW(NULL, path, MAX_PATH);
        _snwprintf(val, MAX_PATH + 4, L"\"%s\"", path);
        RegSetValueExW(hk, APP_NAME, 0, REG_SZ, (const BYTE*)val,
                       (DWORD)((wcslen(val) + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(hk, APP_NAME);
    }
    RegCloseKey(hk);
}

/* ================================================================
 * 关于 / 操作说明 窗口
 * ================================================================ */
static const wchar_t* AboutText(void)
{
    static wchar_t buf[4096];
    int i;
    _snwprintf(buf, 4096,
        L"%s   v%s\r\n"
        L"原生 C 版（纯 Win32 API）：一个 exe、一个进程，含三个桌面组件和一个任务栏小窗。\r\n\r\n"
        L"  · 性能监视器：CPU / 内存 / 上下行网速，曲线历史，刷新频率与网卡可调（默认全部汇总，多网卡可选单块）\r\n"
        L"  · 桌面月历：农历、节气、中外节日、休假与补班，可记备忘录\r\n"
        L"  · 桌面便签：便签纸样式，字号与透明度可调\r\n"
        L"  · 任务栏小窗：贴在通知区左侧，常驻显示 CPU / 内存 / 上下行（可关）\r\n\r\n"
        L"当前状态：\r\n",
        APP_NAME, APP_VER);
    for (i = 0; i < C_COUNT; i++) {
        wchar_t line[256];
        if (CompRunning(i))
            _snwprintf(line, 256, L"  · %s   运行中（本进程内）\r\n", g_comp[i].title);
        else
            _snwprintf(line, 256, L"  · %s   未运行\r\n", g_comp[i].title);
        wcscat(buf, line);
    }
    {
        wchar_t tail[1400];
        _snwprintf(tail, 1400,
            L"\r\n数据目录：%s\r\n\r\n"
            L"全部窗口在本进程内，单 exe 运行；无后台服务、无遥测、无广告。\r\n"
            L"唯一联网行为：本地缺少节假日数据时（当年，以及 10 月之后的下一年），\r\n"
            L"从 GitHub 的 holiday-cn 项目下载对应的 JSON（只发一个 GET，不携带任何本机信息），\r\n"
            L"其余功能完全离线。\r\n"
            L"注册表只碰两处：开机自启的 HKCU Run 键；任务栏小窗读取系统浅色/深色主题。\r\n"
            L"窗口位置、尺寸、透明度记在各自的 .ini 里，连同文件夹一起搬走即可。",
            g_root);
        wcscat(buf, tail);
    }
    return buf;
}

static const wchar_t* HelpText(void)
{
    return L"托盘图标在哪\r\n"
           L"  屏幕右下角任务栏通知区。被折叠时就点任务栏的 ^ 展开，把图标拖出来即可常显。\r\n"
           L"  左键单击或右键单击图标，都会弹出菜单。\r\n\r\n"
           L"菜单结构（右键图标）\r\n"
           L"  所有菜单跟随系统浅色 / 深色设置；月历、便签、性能监视器三个主窗口固定深色。\r\n"
           L"  桌面月历 / 性能监视器 / 桌面便签 / 备忘录 / 关于\r\n"
           L"       · 三个组件的子菜单，与在组件窗口上右键弹出的菜单是同一份内容：\r\n"
           L"         首项「显示组件」打勾 = 正在显示，取消勾选 = 关闭它（隐藏窗口）\r\n"
           L"         其余项：锁定、鼠标穿透、嵌入桌面、背景透明度、刷新频率、网卡、\r\n"
           L"         字号、置顶、翻月、备忘录管理、立即提醒、保存、重启组件、退出组件\r\n"
           L"       · 「退出组件」会真正销毁窗口，之后子菜单只剩「启动组件」\r\n"
           L"  备忘录 ▸ 备忘录管理…、立即检查提醒…、打开备忘录文件\r\n"
           L"  开机自启：勾选后随 Windows 启动（写 HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Run）\r\n"
           L"  关于 ▸ 桌面组件套件…（本窗口）、操作说明、打开程序目录\r\n"
           L"  退出全部（含各组件）\r\n\r\n"
           L"显示状态会被记住\r\n"
           L"  在「显示组件」上打勾/取消，会写进各自的 ini（月历.ini / 资源监控.ini / 便签.ini 的 visible）。\r\n"
           L"  下次启动按上次的状态恢复：关掉的组件不会再自己冒出来，重新勾选即可显示。\r\n\r\n"
           L"第一次启动的布局\r\n"
           L"  没有 ini 时，按当前显示器的工作区自动算：便签贴最右边，右侧留约 3.5% 防裁切；\r\n"
           L"  月历在便签左上方，性能监视器在左下方并水平居中于月历；窗口宽高按屏幕比例缩放。\r\n"
           L"  窗口位置一旦写进 ini，下次就按 ini 恢复，不再重新计算。\r\n\r\n"
           L"几个常用操作\r\n"
           L"  · 想改月历透明度/位置：在月历上右键，或托盘 → 桌面月历 → 背景透明度\r\n"
           L"  · 想换便签字号：在便签上右键 → 字号，或改 便签.ini 的 font\r\n"
           L"  · 备忘录：月历菜单里的「备忘录管理…」可新增、编辑、标记未读\r\n"
           L"  · 点托盘里的「退出全部」，三个组件会一起退出\r\n\r\n"
           L"便签怎么用\r\n"
           L"  · 标题条按住可拖动；右下角 18px 以内拖动可拉伸窗口。\r\n"
           L"  · 直接在正文区输入。停笔约 3 秒自动保存到同目录 便签.txt；\r\n"
           L"    点菜单「保存」、退出组件、重启组件时也会立刻落盘。\r\n"
           L"  · 保存前会把上一版留成 便签.txt.bak，正文写坏时可以直接换回。\r\n"
           L"  · 右键菜单：背景透明度（0/20/40/60/80/100%，首次默认 80%）、字号 +1/-1（8–40）、\r\n"
           L"    窗口置顶、锁定位置、嵌入桌面、保存、重启组件、退出组件。\r\n"
           L"  · 标题条右侧的「钉」=置顶开关，「✕」=退出组件；托盘菜单里再点「显示组件」可拉回来。\r\n"
           L"  · 内容装得下不显示竖向滚动条，超出窗口高度才出现；\r\n"
           L"    便签.txt 为空（0 字节）时，正文区显示默认示例文字，输入任何字符后按原样保存。\r\n\r\n"
           L"备忘录怎么存、怎么提醒\r\n"
           L"  · 数据在 exe 同目录的 备忘录.txt，UTF-8，一行一条：日期|已读|内容。\r\n"
           L"    日期写成 YYYY-MM-DD；已读 0=未读、1=已读；内容里的换行写成 \\n。\r\n"
           L"  · 月历上，有备忘录的日期画描边：未读是珊瑚色粗描边，已读是淡色细描边；\r\n"
           L"    鼠标停在日期上会出悬浮卡，列出当天条目。\r\n"
           L"  · 提醒规则：未读且日期 ≤ 明天 的条目进入待提醒；组件每 20 秒检查一次，\r\n"
           L"    有待提醒就弹右下角分页提醒卡。\r\n"
           L"  · 提醒卡「关闭」只收起当前页，不改已读状态，下次启动仍会提醒；\r\n"
           L"    「已阅读」把该条写成已读并立即保存；右上角 ✕ 整组收起，本次运行不再自动弹。\r\n"
           L"  · 管理窗口：选日期、写内容、保存；列表里可新增、删除、标记未读；\r\n"
           L"    所有修改立即写回 备忘录.txt。\r\n\r\n"
           L"假期、补班数据怎么来\r\n"
           L"  · 数据源是 GitHub 的 NateScarlet/holiday-cn，按年取：\r\n"
           L"    https://raw.githubusercontent.com/NateScarlet/holiday-cn/master/YYYY.json\r\n"
           L"  · 下一年的安排一般到 10 月底、11 月才公布，后台线程按年份分开处理：\r\n"
           L"    当年：本地没有就每 2 小时试一次；已有但超过 60 天，重新下载一次。\r\n"
           L"    下一年：10 月 1 日之前不请求、不提示；10 月以后才开始查，每 12 小时一次。\r\n"
           L"  · 只有「今年的数据该有却没有」才弹一次右下角提示，同一天不重复；\r\n"
           L"    刷新旧数据失败、或下一年还没公布，都完全静默，不会打扰。\r\n"
           L"  · 下载先写 假期数据\\_dl_YYYY.json，文件里能读到 \"date\" 才替换正式文件；\r\n"
           L"    网络断开或当年安排还没公布时不会编造数据。\r\n"
           L"  · 解析每条 date、name、isOffDay：isOffDay=true 画「休」，false 画「班」；\r\n"
           L"    连续同名同类型假期的第一天显示假期名，后续日期只画角标。\r\n";
}

typedef struct {
    const wchar_t* body;
    BOOL showDir;
    HWND edit;
    HWND btnClose;
    HWND btnDir;
    HFONT font;
    HFONT fontBtn;
} InfoCtx;

static LRESULT CALLBACK InfoProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    InfoCtx* c = (InfoCtx*)GetWindowLongPtrW(h, GWLP_USERDATA);

    switch (m) {
    case WM_CREATE: {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)l;
        RECT rc;
        int cw, ch;
        c = (InfoCtx*)cs->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)c);
        GetClientRect(h, &rc);
        cw = rc.right;
        ch = rc.bottom;
        c->font = NULL;
        c->fontBtn = NULL;

        c->edit = CreateWindowExW(0, L"EDIT", c->body,
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
            Scale(14), Scale(14), cw - Scale(28), ch - Scale(76),
            h, (HMENU)100, g_hInst, NULL);


        c->btnClose = CreateWindowExW(0, L"BUTTON", L"关闭",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP,
            0, 0, Scale(110), Scale(32), h, (HMENU)IDOK, g_hInst, NULL);


        c->btnDir = CreateWindowExW(0, L"BUTTON", L"打开程序目录",
            WS_CHILD | (c->showDir ? WS_VISIBLE : 0) | BS_PUSHBUTTON | WS_TABSTOP,
            0, 0, Scale(150), Scale(32), h, (HMENU)IDC_OPEN_DIR, g_hInst, NULL);

        return 0;
    }

    case WM_SIZE: {
        int cw = LOWORD(l), ch = HIWORD(l);
        if (!c) return 0;
        MoveWindow(c->edit, Scale(14), Scale(14), cw - Scale(28), ch - Scale(76), TRUE);
        MoveWindow(c->btnClose, cw - Scale(14) - Scale(110), ch - Scale(14) - Scale(32),
                   Scale(110), Scale(32), TRUE);
        MoveWindow(c->btnDir, cw - Scale(28) - Scale(110) - Scale(150), ch - Scale(14) - Scale(32),
                   Scale(150), Scale(32), TRUE);
        return 0;
    }

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT: {
        HDC dc = (HDC)w;
        SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
        SetBkColor(dc, GetSysColor(COLOR_WINDOW));
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    }

    case WM_COMMAND:
        if (LOWORD(w) == IDOK) { DestroyWindow(h); return 0; }
        if (LOWORD(w) == IDC_OPEN_DIR) {
            ShellExecuteW(NULL, L"open", g_root, NULL, NULL, SW_SHOWNORMAL);
            return 0;
        }
        break;

    case WM_CLOSE:
        DestroyWindow(h);
        return 0;

    case WM_DESTROY:
        if (c) {
            if (c->font) DeleteObject(c->font);
            if (c->fontBtn) DeleteObject(c->fontBtn);
            free(c);
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        }
        return 0;

    case WM_ERASEBKGND: {
        HDC dc = (HDC)w;
        RECT rc;
        GetClientRect(h, &rc);
        FillRect(dc, &rc, GetSysColorBrush(COLOR_BTNFACE));
        return 1;
    }
    }
    return DefWindowProcW(h, m, w, l);
}

static void ShowInfo(const wchar_t* title, const wchar_t* body, int w, int h, BOOL showDir)
{
    InfoCtx* c = (InfoCtx*)calloc(1, sizeof(InfoCtx));
    HWND win;
    if (!c) return;
    c->body = body;
    c->showDir = showDir;
    win = CreateWindowExW(WS_EX_DLGMODALFRAME,
        L"FXInfoWndC", title,
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, Scale(w), Scale(h),
        g_hwnd, NULL, g_hInst, c);
    if (!win) { free(c); return; }
    ShowWindow(win, SW_SHOWNORMAL);
    SetForegroundWindow(win);
}

/* ================================================================
 * 菜单
 * ================================================================ */
static void DoCommand(int id)
{
    wchar_t path[MAX_PATH];

    switch (id) {
    case ID_MON_TOGGLE:   ToggleComp(C_MON); break;
    case ID_MON_RESTART:  RestartComp(C_MON); break;
    case ID_MON_QUIT:     StopComp(C_MON, FALSE); break;
    case ID_MON_EMBED: { HWND hw = CompWnd(C_MON); if (hw && IsWindow(hw)) SendMessageW(hw, 0x8201, 0, 0); } break;

    case ID_CAL_TOGGLE:   ToggleComp(C_CAL); break;
    case ID_CAL_PREV:     SendCal(CAL_PREV); break;
    case ID_CAL_NEXT:     SendCal(CAL_NEXT); break;
    case ID_CAL_TODAY:    SendCal(CAL_TODAY); break;
    case ID_CAL_MEMO:     SendCal(CAL_MGR); break;
    case ID_CAL_ALERT:    SendCal(CAL_ALERT); break;
    case ID_CAL_LOCK:     SendCal(CAL_LOCK); break;
    case ID_CAL_MOUSE:    SendCal(CAL_MOUSE); break;
    case ID_CAL_EMBED:    SendCal(CAL_EMBED); break;
    case ID_CAL_RESTART:  RestartComp(C_CAL); break;
    case ID_CAL_QUIT:     StopComp(C_CAL, FALSE); break;
    case ID_CAL_NATIVE:
        /* 原生月历现在是主程序内的一个模块，直接显示 */
        if (!CalAlive()) StartComp(C_CAL);
        CalShow();
        break;

    case ID_NOTE_TOGGLE:  ToggleComp(C_NOTE); break;
    case ID_NOTE_RESTART: RestartComp(C_NOTE); break;
    case ID_NOTE_QUIT:    StopComp(C_NOTE, FALSE); break;
    case ID_NOTE_EMBED: { HWND hw = CompWnd(C_NOTE); if (hw && IsWindow(hw)) SendMessageW(hw, 0x8301, 0, 0); } break;

    case ID_ALL_SHOW:     { int i; for (i = 0; i < C_COUNT; i++) ShowComp(i); } break;
    case ID_ALL_HIDE:     { int i; for (i = 0; i < C_COUNT; i++) HideComp(i); } break;
    case ID_ALL_RESTART:  { int i; for (i = 0; i < C_COUNT; i++) RestartComp(i); } break;

    case ID_MEMO_MGR:     SendCal(CAL_MGR); break;
    case ID_MEMO_ALERT:   SendCal(CAL_ALERT); break;
    case ID_MEMO_FILE:
        PathJoin(path, MAX_PATH, g_root, L"备忘录.txt");
        if (!FileExists(path)) WriteAnsiFile(path, "");
        OpenPath(path);
        break;

    case ID_AUTOSTART:    SetAutoStart(AutoStartOn() ? FALSE : TRUE); break;

    case ID_ABOUT:        ShowInfo(L"关于 桌面组件套件", AboutText(), 640, 560, TRUE); break;
    case ID_HELP:         ShowInfo(L"操作说明", HelpText(), 660, 620, TRUE); break;
    case ID_OPENDIR:      ShellExecuteW(NULL, L"open", g_root, NULL, NULL, SW_SHOWNORMAL); break;

    case ID_EXIT: {
        int i;
        for (i = 0; i < C_COUNT; i++) StopComp(i, FALSE);
        TrayRemove();
        PostQuitMessage(0);
        break;
    }
    }
}

/* ================================================================
 * 托盘
 * ================================================================ */
static NOTIFYICONDATAW g_nid;

static void TrayAdd(void)
{
    ZeroMemory(&g_nid, sizeof(g_nid));
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = MSG_TRAY;
    g_nid.hIcon = g_icon;
    wcscpy(g_nid.szTip, L"桌面组件套件 · 单击或右键打开菜单");
    Shell_NotifyIconW(NIM_ADD, &g_nid);
}

static void TrayRemove(void)
{
    NOTIFYICONDATAW n;
    ZeroMemory(&n, sizeof(n));
    n.cbSize = sizeof(n);
    n.hWnd = g_hwnd;
    n.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &n);
}

/* 组件的子菜单由组件自己构建，托盘只是“借来”挂上：
   两处永远是同一份选项、同一份勾选状态 */
static HMENU CompSubMenu(int i)
{
    HWND h = CompWnd(i);
    HMENU sub = NULL;
    if (h && IsWindow(h))
        sub = (HMENU)SendMessageW(h, FX_WM_GETCOMPMENU, 0, 0);
    if (sub) return sub;

    /* 组件被“退出组件”之后：只留一个启动入口 */
    sub = CreatePopupMenu();
    if (sub) {
        static const int ids[C_COUNT] = { ID_MON_TOGGLE, ID_CAL_TOGGLE, ID_NOTE_TOGGLE };
        AppendMenuW(sub, MF_STRING, ids[i], L"启动组件");
    }
    return sub;
}

static HMENU BuildNativeMenu(void)
{
    HMENU root = CreatePopupMenu();
    HMENU memo = CreatePopupMenu();
    HMENU about = CreatePopupMenu();
    HMENU sub;

    if (!root) return NULL;

    /* 1. 三个组件：菜单内容与组件右键菜单完全一致 */
    sub = CompSubMenu(C_CAL);
    if (sub) AppendMenuW(root, MF_POPUP, (UINT_PTR)sub, L"桌面月历");
    sub = CompSubMenu(C_MON);
    if (sub) AppendMenuW(root, MF_POPUP, (UINT_PTR)sub, L"性能监视器");
    sub = CompSubMenu(C_NOTE);
    if (sub) AppendMenuW(root, MF_POPUP, (UINT_PTR)sub, L"桌面便签");

    /* 2. 备忘录 */
    AppendMenuW(memo, MF_STRING, ID_MEMO_MGR, L"备忘录管理…");
    AppendMenuW(memo, MF_STRING, ID_MEMO_ALERT, L"立即检查提醒…");
    AppendMenuW(memo, MF_SEPARATOR, 0, NULL);
    AppendMenuW(memo, MF_STRING, ID_MEMO_FILE, L"打开备忘录文件");
    AppendMenuW(root, MF_POPUP, (UINT_PTR)memo, L"备忘录");

    /* 3. 关于 */
    AppendMenuW(about, MF_STRING, ID_ABOUT, L"桌面组件套件…");
    AppendMenuW(about, MF_STRING, ID_HELP, L"操作说明（各组件菜单在哪里）");
    AppendMenuW(about, MF_SEPARATOR, 0, NULL);
    AppendMenuW(about, MF_STRING, ID_OPENDIR, L"打开程序目录");
    AppendMenuW(root, MF_POPUP, (UINT_PTR)about, L"关于");

    AppendMenuW(root, MF_SEPARATOR, 0, NULL);
    AppendMenuW(root, MF_STRING | (AutoStartOn() ? MF_CHECKED : 0), ID_AUTOSTART, L"开机自启");
    AppendMenuW(root, MF_SEPARATOR, 0, NULL);
    AppendMenuW(root, MF_STRING, ID_EXIT, L"退出全部（含各组件）");
    return root;
}
static void ShowTrayMenu(void)
{
    HMENU m;
    POINT pt;
    int cmd;
    m = BuildNativeMenu();
    if (!m) return;
    GetCursorPos(&pt);
    SetForegroundWindow(g_hwnd);
    cmd = (int)TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN,
                              pt.x, pt.y, 0, g_hwnd, NULL);
    DestroyMenu(m);
    if (!cmd) return;

    /* 7xxx 是组件自己的菜单命令，交回对应组件执行 */
    if (cmd >= FX_CMD_CAL_TOGGLE && cmd < FX_CMD_CAL_MAX) {
        HWND h = CompWnd(C_CAL);
        if (h) SendMessageW(h, WM_COMMAND, cmd, 0);
        return;
    }
    if (cmd >= FX_CMD_MON_TOGGLE && cmd < FX_CMD_MON_MAX) {
        HWND h = CompWnd(C_MON);
        if (h) SendMessageW(h, WM_COMMAND, cmd, 0);
        return;
    }
    if (cmd >= FX_CMD_NOTE_TOGGLE && cmd < FX_CMD_NOTE_MAX) {
        HWND h = CompWnd(C_NOTE);
        if (h) SendMessageW(h, WM_COMMAND, cmd, 0);
        return;
    }
    DoCommand(cmd);
}

/* 组件菜单里的“重启/退出”转成主程序命令，避免组件在自己的消息里销毁自己 */
void SuiteCommand(int id)
{
    if (g_hwnd) PostMessageW(g_hwnd, WM_APP + 97, (WPARAM)id, 0);
}

static void ApplyMenuTheme(void);

static LRESULT CALLBACK MainProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_COMMAND:
        DoCommand(LOWORD(w));
        return 0;
    case WM_APP + 97:
        DoCommand((int)w);
        return 0;
    case WM_SETTINGCHANGE:
        if (l && !wcscmp((const wchar_t*)l, L"ImmersiveColorSet"))
            ApplyMenuTheme();
        return 0;
    }

    if (m == MSG_TRAY) {
        if (l == WM_LBUTTONUP || l == WM_RBUTTONUP || l == WM_CONTEXTMENU)
            ShowTrayMenu();
        return 0;
    }
    if (m == MSG_TASKBAR) {
        TrayAdd();
        TBOnTaskbarCreated();
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

/* ================================================================
 * 入口
 * ================================================================ */
static void ResolveRoot(void)
{
    wchar_t p[MAX_PATH];
    wchar_t* s;
    GetModuleFileNameW(NULL, p, MAX_PATH);
    s = wcsrchr(p, L'\\');
    if (s) *s = 0;
    wcscpy(g_root, p);
}

static void EnableDpi(void)
{
    typedef HRESULT (WINAPI* PFN_SetCtx)(PVOID);
    FARPROC raw = GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext");
    PFN_SetCtx fn = NULL;
    if (raw) memcpy(&fn, &raw, sizeof(raw));
    if (fn) {
        if (fn((PVOID)-4) == S_OK) { /* PER_MONITOR_AWARE_V2 */
            HDC dc = GetDC(NULL);
            g_dpi = GetDeviceCaps(dc, LOGPIXELSY);
            ReleaseDC(NULL, dc);
            return;
        }
    }
    SetProcessDPIAware();
    {
        HDC dc = GetDC(NULL);
        g_dpi = GetDeviceCaps(dc, LOGPIXELSY);
        ReleaseDC(NULL, dc);
    }
}

static int SystemLight(void)
{
    DWORD v = 1, cb = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &v, &cb) == ERROR_SUCCESS)
        return v ? 1 : 0;
    return 1;
}

static void ApplyMenuTheme(void)
{
    typedef int  (WINAPI* PFN_SetPreferredAppMode)(int);
    typedef void (WINAPI* PFN_FlushMenuThemes)(void);
    HMODULE ux = LoadLibraryW(L"uxtheme.dll");
    PFN_SetPreferredAppMode setMode = NULL;
    PFN_FlushMenuThemes flushMenus = NULL;
    FARPROC raw;
    if (!ux) return;
    raw = GetProcAddress(ux, MAKEINTRESOURCEA(135));   /* SetPreferredAppMode */
    if (raw) memcpy(&setMode, &raw, sizeof(raw));
    raw = GetProcAddress(ux, MAKEINTRESOURCEA(136));   /* FlushMenuThemes */
    if (raw) memcpy(&flushMenus, &raw, sizeof(raw));
    /* AllowDark 在部分 Windows 版本只给浅色菜单，改用显式 ForceLight/ForceDark，
     * 保证菜单颜色与系统设置一致。 */
    if (setMode) setMode(SystemLight() ? 3 : 2);
    if (flushMenus) flushMenus();
}

INT WINAPI wWinMain(HINSTANCE hInst, HINSTANCE hPrev, LPWSTR lpCmd, int nShow)
{
    HANDLE mtx;
    WNDCLASSEXW wc;
    MSG msg;


    (void)hPrev; (void)nShow;
    g_hInst = hInst;

    EnableDpi();
    ApplyMenuTheme();
    ResolveRoot();

    /* 单实例 */
    mtx = CreateMutexW(NULL, TRUE, L"FXDesktopSuite_C_Single");
    if (mtx == NULL || GetLastError() == ERROR_ALREADY_EXISTS) {
        MessageBoxW(NULL, L"桌面组件套件已经在运行了。\n请到右下角任务栏图标处操作。",
                    APP_NAME, MB_ICONINFORMATION);
        return 0;
    }

    MSG_TRAY   = RegisterWindowMessageW(L"FXSuiteCTrayMsg");
    MSG_TASKBAR = RegisterWindowMessageW(L"TaskbarCreated");
    if (!MSG_TRAY) MSG_TRAY = WM_APP + 1;

    g_brDark = CreateSolidBrush(CLR_BG);
    g_fontUI = MakeFont(10, FW_NORMAL);

    /* 图标从资源取 */
    g_icon = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                               GetSystemMetrics(SM_CXSMICON),
                               GetSystemMetrics(SM_CYSMICON), LR_SHARED);

    /* 托盘宿主窗口 */
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = MainProc;
    wc.hInstance = hInst;
    wc.lpszClassName = L"FXSuiteMainC";
    wc.hIcon = g_icon;
    RegisterClassExW(&wc);

    /* 关于 / 操作说明窗口类 */
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = InfoProc;
    wc.hInstance = hInst;
    wc.lpszClassName = L"FXInfoWndC";
    wc.hIcon = g_icon;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    RegisterClassExW(&wc);

    g_hwnd = CreateWindowExW(0, L"FXSuiteMainC", APP_NAME, WS_POPUP,
                             0, 0, 0, 0, NULL, NULL, hInst, NULL);
    if (!g_hwnd) return 1;

    TrayAdd();
    TBInit(hInst, g_root);

    /* 调试/自检入口（正常双击不带这些参数，行为完全不变） */
    if (lpCmd && *lpCmd) {
        if (wcsstr(lpCmd, L"/about"))
            ShowInfo(L"关于 桌面组件套件", AboutText(), 640, 560, TRUE);
        else if (wcsstr(lpCmd, L"/help"))
            ShowInfo(L"操作说明", HelpText(), 660, 620, TRUE);
        else if (wcsstr(lpCmd, L"/menu")) {
            SetCursorPos(900, 300);
            Sleep(900);
            ShowTrayMenu();
        }
    } else {
        /* 正常启动：原生模块在主线程建窗（消息由主循环派发），其余组件后台拉起 */
        StartComp(C_CAL);
        StartComp(C_NOTE);
        StartComp(C_MON);
    }

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (msg.message == WM_SETTINGCHANGE && msg.lParam &&
            !wcscmp((const wchar_t*)msg.lParam, L"ImmersiveColorSet"))
            ApplyMenuTheme();
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    TBQuit();
    TrayRemove();
    if (g_icon) DestroyIcon(g_icon);
    if (g_brDark) DeleteObject(g_brDark);
    if (g_fontUI) DeleteObject(g_fontUI);
    if (mtx) { ReleaseMutex(mtx); CloseHandle(mtx); }
    return 0;
}







