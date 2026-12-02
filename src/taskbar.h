/*
 * 任务栏常驻性能小窗（参考 TrafficMonitor 的用法）
 * ---------------------------------------------------------------
 * 在任务栏通知区左侧贴一块透明小窗，显示 CPU / 内存 / 上行 / 下行。
 * 纯 GDI + 分层窗口，不抢焦点、不占标题栏；任务栏隐藏或全屏程序时自动让位。
 */
#ifndef TASKBAR_H
#define TASKBAR_H

#include <windows.h>

void TBInit(HINSTANCE hi, const wchar_t* root);
void TBQuit(void);
void TBOnTaskbarCreated(void);

BOOL TBIsEnabled(void);
void TBSetEnabled(BOOL on);

#endif
