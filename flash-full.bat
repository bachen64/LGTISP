@echo off
chcp 65001 >nul
setlocal
cd /d "%~dp0"

rem ============================================================
rem  一次烧完：application + optiboot（不需要 SD 卡）
rem  用法：双击，或  flash-full.bat COM5
rem  前提：编程器上的 RST-5V 跳帽必须已短接
rem  编码：UTF-8 无 BOM（配合下面的 chcp 65001）
rem ============================================================

set "PORT=%~1"
if "%PORT%"=="" set "PORT=COM3"

set "PIO=C:\Users\ben-an\.platformio\penv\Scripts\pio.exe"
set "AVRDUDE=C:\Users\ben-an\.platformio\packages\tool-avrdude\avrdude.exe"
set "CONF=C:\Users\ben-an\.platformio\packages\tool-avrdude\avrdude.conf"
set "FULL=.pio\build\LGTISP\firmware_full.hex"

echo.
echo [0/3] 目标板接线：5V / GND / D4-SWC / D7-SWD / D5-RESET，跳帽短接
echo.

echo [1/3] 编译 application ...
"%PIO%" run -e LGTISP
if errorlevel 1 goto fail

echo [2/3] 合并 application + optiboot ...
python "tools\make_image.py"
if errorlevel 1 goto fail

echo [3/3] 用编程器烧 %PORT% ...
"%AVRDUDE%" -C "%CONF%" -c arduino -P %PORT% -b 115200 -p m328p -D -U "flash:w:%FULL%:i"
if errorlevel 1 goto fail

echo.
echo OK - 目标板上现在同时有 optiboot 和 application。
pause
exit /b 0

:fail
echo.
echo FAILED - 见上面的输出。
pause
exit /b 1