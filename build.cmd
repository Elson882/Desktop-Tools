@echo off
setlocal
set W64=%~dp0..\_tools\w64devkit\bin
if not exist "%W64%\gcc.exe" (
    echo [X] w64devkit not found: %W64%
    echo     put gcc + windres under _tools\w64devkit
    exit /b 1
)

echo [1/2] compiling resources ...
pushd "%~dp0res"
if not exist "%~dp0bin" mkdir "%~dp0bin"
"%W64%\windres.exe" --codepage=65001 -O coff -o app.o app.rc
if errorlevel 1 ( popd & echo [X] rc failed & exit /b 1 )
popd

echo [2/2] compiling suite (calendar + note + monitor + memo in one exe) ...
"%W64%\gcc.exe" -municode -O2 -s -mwindows -DIN_SUITE -finput-charset=UTF-8 -fexec-charset=UTF-8 ^
  -o "%~dp0bin\桌面组件套件.exe" ^
  "%~dp0src\main.c" "%~dp0src\calendar.c" "%~dp0src\note.c" "%~dp0src\monitor.c" "%~dp0src\taskbar.c" "%~dp0src\layout.c" "%~dp0res\app.o" ^
  -luser32 -lgdi32 -lshell32 -lshlwapi -ladvapi32 -lkernel32 -liphlpapi -lurlmon -lole32 -lws2_32 -lcomctl32 -static-libgcc
if errorlevel 1 ( echo [X] build failed & exit /b 1 )

echo.
echo done: %~dp0bin\桌面组件套件.exe
for %%I in ("%~dp0bin\桌面组件套件.exe") do echo size: %%~zI bytes
endlocal
