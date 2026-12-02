/*
 * 套件内菜单共用约定
 * ---------------------------------------------------------------
 * 组件窗口自己构建右键菜单（状态最新），托盘向组件索取同一份 HMENU，
 * 因此“托盘菜单”和“组件右键菜单”永远是同一套选项。
 */
#ifndef SUITEMENU_H
#define SUITEMENU_H

#include <windows.h>

/* 托盘 -> 组件：请求一份当前状态的右键菜单，返回 HMENU（调用方负责 DestroyMenu） */
#define FX_WM_GETCOMPMENU (WM_APP + 96)   /* 0x8060 */

/* 组件 -> 主程序：让主程序执行命令（重启/退出等，避免在组件自己的 WM_COMMAND 里销毁自己） */
void SuiteCommand(int id);

/* 命令号段：7000-7199 月历 / 7200-7399 监视器 / 7400-7599 便签 */
#define FX_CMD_CAL_TOGGLE      7001
#define FX_CMD_CAL_PREV        7002
#define FX_CMD_CAL_NEXT        7003
#define FX_CMD_CAL_TODAY       7004
#define FX_CMD_CAL_MGR         7005
#define FX_CMD_CAL_ALERT       7006
#define FX_CMD_CAL_LOCK        7007
#define FX_CMD_CAL_MOUSE       7008
#define FX_CMD_CAL_EMBED       7009
#define FX_CMD_CAL_TRANS       7010   /* +0..5 */
#define FX_CMD_CAL_RESTART     7016
#define FX_CMD_CAL_QUIT        7017

#define FX_CMD_MON_TOGGLE      7201
#define FX_CMD_MON_LOCK        7202
#define FX_CMD_MON_EMBED       7203
#define FX_CMD_MON_TASKBAR     7204
#define FX_CMD_MON_TRANS       7210   /* +0..5 */
#define FX_CMD_MON_FREQ        7220   /* +0..5 */
#define FX_CMD_MON_NIC         7230   /* 全部网卡（汇总） */
#define FX_CMD_MON_NIC_ITEM    7231   /* +0..45 单个网卡，不能与“全部”共用 ID */
#define FX_CMD_MON_NIC_REFRESH 7280
#define FX_CMD_MON_RESTART     7281
#define FX_CMD_MON_QUIT        7282

#define FX_CMD_NOTE_TOGGLE     7401
#define FX_CMD_NOTE_FONT_UP    7402
#define FX_CMD_NOTE_FONT_DN    7403
#define FX_CMD_NOTE_TRANS      7410   /* +0..5 */
#define FX_CMD_NOTE_TOPMOST    7420
#define FX_CMD_NOTE_LOCK       7421
#define FX_CMD_NOTE_EMBED      7422
#define FX_CMD_NOTE_SAVE       7430
#define FX_CMD_NOTE_RESTART    7431
#define FX_CMD_NOTE_QUIT       7432

#define FX_CMD_CAL_MAX         7200
#define FX_CMD_MON_MAX         7400
#define FX_CMD_NOTE_MAX        7600

/* 主程序命令号（组件菜单里的重启/退出转给它） */
#define FX_ID_CAL_RESTART      1020
#define FX_ID_CAL_QUIT         1021
#define FX_ID_MON_RESTART      1003
#define FX_ID_MON_QUIT         1004
#define FX_ID_NOTE_RESTART     1033
#define FX_ID_NOTE_QUIT        1034

#endif
