@echo off
rem  build.cmd -- one-click Hotel Mario N64 ROM build.
rem
rem  1. put your Hotel Mario (Europe) CD-i disc image, a raw .bin, in  gamedata\
rem  2. run this file
rem  3. the ROM appears in  output\HotelMario.z64
rem
rem  The first run downloads the N64 compiler (about 100 MB) and the capstone Python package into build\.
rem  Extra options are passed straight through, e.g.:
rem     build.cmd --disc "D:\Discs\Hotel Mario.bin"
setlocal
cd /d "%~dp0"

set "PY=python"
where python >nul 2>&1 || set "PY=py -3"

%PY% tools\pack_rom.py %*
set "RC=%ERRORLEVEL%"

echo.
if not "%RC%"=="0" (
    echo Build FAILED ^(exit %RC%^).
) else (
    echo Done. Check output\ for your ROM.
)
pause
exit /b %RC%
