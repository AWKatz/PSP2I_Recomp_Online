@echo off
rem Build PSP2i for Windows (with online play, and the server; there is no offline build). Everything needed to play ends up
rem in build\PSP2i_Windows\; put your EBOOT.BIN, game .iso and NPJH50332\ save folder in its root.
rem
rem   build_port.bat           compile (what you want most of the time)
rem   build_port.bat regen     first build the recompiler and generate build\gen from EBOOT.BIN
rem                            (needed after changing the recompiler; the first build, and a changed
rem                            port\hooks.txt, fixes.txt or switches.txt, regenerate by themselves)
rem
rem Needs Visual Studio (C++ workload, which includes CMake) or CMake on the PATH.
rem Nothing here copies into build\dist or prod; see build_finalbuild.bat / build_prod.bat.
setlocal
set "ROOT=%~dp0"
cd /d "%ROOT%"

rem Temp files inside build\ (C: can run out of space).
if not exist "%ROOT%build\tmp" mkdir "%ROOT%build\tmp"
set "TEMP=%ROOT%build\tmp"
set "TMP=%ROOT%build\tmp"

rem ---- CMake: on the PATH, else the one inside Visual Studio (any edition or version) ----
set "CMAKE="
where cmake >nul 2>nul
if not errorlevel 1 set "CMAKE=cmake"
if defined CMAKE goto have_cmake
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto no_cmake
for /f "usebackq delims=" %%P in (`"%VSWHERE%" -latest -products * -property installationPath`) do set "VSDIR=%%P"
if not defined VSDIR goto no_cmake
set "CMAKE=%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if not exist "%CMAKE%" goto no_cmake
:have_cmake
echo Using CMake: %CMAKE%

rem ---- options ----
set "REGEN="
set "OUT=build\windows"
set "OPTS=-DENABLE_MMO_NET=ON -DBUILD_DEDICATED_SERVER=ON"
set "TARGETS=psp2i psp2i_server"
for %%A in (%*) do if /i "%%~A"=="regen" set "REGEN=1"
if not defined REGEN if not exist "build\gen\recomp_funcs.c" set "REGEN=1"
rem The game code is generated again when its inputs changed: a copy of each, as last used, is kept in
rem build\gen (a hook added to port\hooks.txt does nothing until then; build_macos.sh does the same by date).
if not defined REGEN for %%F in (hooks fixes switches) do (
    if not exist "build\gen\%%F.txt.used" (set "REGEN=2") else (fc /b "port\%%F.txt" "build\gen\%%F.txt.used" >nul 2>nul || set "REGEN=2")
)
if "%REGEN%"=="2" if exist "build\gen\recomp_funcs.c" echo == port\hooks.txt, fixes.txt or switches.txt changed: generating the game code again ==
if not defined REGEN goto build

rem ---- the game code, generated from EBOOT.BIN ----
set "EBOOT=%ROOT%EBOOT.BIN"
if not exist "%EBOOT%" if exist "%ROOT%build\dist\EBOOT.BIN" set "EBOOT=%ROOT%build\dist\EBOOT.BIN"
if not exist "%EBOOT%" goto no_eboot
echo == Building the recompiler ==
"%CMAKE%" -S psprecomp -B build\recomp
if errorlevel 1 goto failed
"%CMAKE%" --build build\recomp --config Release --target allegrexrecomp
if errorlevel 1 goto failed
set "RECOMP=build\recomp\tools\allegrexrecomp\Release\allegrexrecomp.exe"
if not exist "%RECOMP%" set "RECOMP=build\recomp\tools\allegrexrecomp\allegrexrecomp.exe"
if not exist "%RECOMP%" goto no_recomp
echo == Generating build\gen from %EBOOT% ==
if not exist "build\gen" mkdir "build\gen"
"%RECOMP%" emit "%EBOOT%" build\gen recomp --hooks port\hooks.txt --fixes port\fixes.txt --switches port\switches.txt
if errorlevel 1 goto failed
for %%F in (hooks fixes switches) do copy /y "port\%%F.txt" "build\gen\%%F.txt.used" >nul

:build
echo == Building the game (%OUT%) ==
"%CMAKE%" -S port -B %OUT% %OPTS%
if errorlevel 1 goto failed
"%CMAKE%" --build %OUT% --config Release --parallel --target %TARGETS%
if errorlevel 1 goto failed

rem ---- the game folder: the programs; the server and its config\ (texts, rates, drop tables: edited ones are kept) ----
set "DIST=%ROOT%build\PSP2i_Windows"
if not exist "%DIST%" mkdir "%DIST%"
copy /y "%OUT%\Release\*.exe" "%DIST%\" >nul
copy /y "%OUT%\Release\*.dll" "%DIST%\" >nul 2>nul
if exist "%OUT%\Release\licenses" xcopy /e /i /y /q "%OUT%\Release\licenses" "%DIST%\licenses" >nul
if exist "%ROOT%EBOOT.BIN" if not exist "%DIST%\EBOOT.BIN" copy "%ROOT%EBOOT.BIN" "%DIST%\" >nul
set "SRV=%OUT%\server\Release\psp2i_server.exe"
if not exist "%SRV%" set "SRV=%OUT%\Release\psp2i_server.exe"
if not exist "%SRV%" goto done
if not exist "%DIST%\server\config" mkdir "%DIST%\server\config"
move /y "%DIST%\psp2i_server.exe" "%DIST%\server\" >nul 2>nul
copy /y "%SRV%" "%DIST%\server\" >nul
for %%F in ("%ROOT%server\config\*") do if not exist "%DIST%\server\config\%%~nxF" copy "%%F" "%DIST%\server\config\" >nul
rem the item spawner's pictures and their index are generated (tools\item_previews.py): always the latest
for %%F in ("%ROOT%server\config\item_icons.*" "%ROOT%server\config\item_previews_*.jpg") do copy /y "%%~F" "%DIST%\server\config\" >nul
:done
echo.
echo Done: %DIST%\psp2i.exe
exit /b 0

:no_cmake
echo.
echo CMake was not found. Install Visual Studio with the "Desktop development with C++" workload
echo (it includes CMake), or install CMake from https://cmake.org and add it to the PATH.
goto failed
:no_eboot
echo.
echo EBOOT.BIN was not found. Put your decrypted EBOOT.BIN in %ROOT%
goto failed
:no_recomp
echo.
echo The recompiler was built, but allegrexrecomp.exe was not found under build\recomp\tools\allegrexrecomp\.
goto failed
:failed
echo.
echo BUILD FAILED.
exit /b 1
