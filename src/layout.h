#ifndef SUITE_LAYOUT_H
#define SUITE_LAYOUT_H

#include <windows.h>

typedef struct {
    int noteX, noteY, noteW, noteH;
    int calX, calY, calW;
    int monX, monY, monW, monH;
} SuiteLayout;

/* 按当前鼠标所在显示器的工作区，算第一次启动的默认布局。
 * 参考 3440×1380（3440×1440 屏幕扣掉 60px 任务栏）的现场布局，
 * 其它分辨率按比例缩放，并对窗口最小尺寸做下限保护。 */
void SuiteDefaultLayout(SuiteLayout* out);

#endif
