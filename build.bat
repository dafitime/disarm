@echo off
REM ============================================================
REM  One-click build for Disarm (RE_Kenshi / KenshiLib plugin)
REM
REM  Prereqs (one-time, see README "Building"):
REM    - Visual Studio 2019/2022 with C++ AND the "v100" (VC++ 2010
REM      x64) toolset installed
REM    - KenshiLib SDK + deps + Boost 1.60, with these env vars set:
REM        KENSHILIB_DIR, KENSHILIB_DEPS_DIR, BOOST_INCLUDE_PATH
REM ============================================================

REM Adjust this if your Visual Studio isn't 2022 Community:
set "MSBUILD=C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\amd64\MSBuild.exe"

if not exist "%MSBUILD%" (
  echo.
  echo [!] MSBuild not found at:
  echo     %MSBUILD%
  echo     Edit build.bat and point MSBUILD at your VS's MSBuild.exe.
  echo     ^(e.g. ...\2019\Community\... or ...\Professional\...^)
  exit /b 1
)

echo Building Disarm ^(Release^|x64, v100 toolset^)...
"%MSBUILD%" "%~dp0Disarm.vcxproj" /p:Configuration=Release /p:Platform=x64
if errorlevel 1 (
  echo.
  echo [!] Build failed. Scroll up for the first error ^(LNK1104 = a
  echo     library path/env var is wrong; check KENSHILIB_DIR / BOOST_INCLUDE_PATH^).
  exit /b %ERRORLEVEL%
)

REM Drop the freshly built DLL into the mod folder next to RE_Kenshi.json
copy /Y "%~dp0x64\Release\Disarm.dll" "%~dp0Disarm\Disarm.dll"
if errorlevel 1 (
  echo [!] Build succeeded but copy failed - grab the DLL from x64\Release\ manually.
  exit /b %ERRORLEVEL%
)

echo.
echo [OK] Disarm.dll built and copied into the Disarm\ mod folder.
echo      Copy that whole Disarm\ folder into ^<Kenshi^>\mods\ and enable it.
exit /b 0
