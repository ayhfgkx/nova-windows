@echo off
rem Set up the Nova build environment on a fresh Windows box from nothing, then build once. Safe to rerun.
rem
rem Needs Git for Windows and VS 2022 Build Tools (C++ desktop + ATL + Windows 11 SDK 22621). See README.md.
rem
rem   setup.bat                              install into C:\nova
rem   set NOVA_ROOT=D:\nova                  other directory
rem   set NOVA_PROXY=http://127.0.0.1:7898   download through a proxy (e.g. the Mac via ssh -R)
rem
rem Layout:
rem   dl\            downloaded archives     tools\    7zr.exe, user-config.jam for b2
rem   deps\boost_*   boost (x64 and x86 static libs)
rem   src\ggml  src\librime  src\librime-lua  src\librime-octagram
rem   ggml-install\  ggml static libs
rem   nova-windows\  this repo (weasel fork)  nova-macos\  nova-lm and nova-ui sources
setlocal EnableExtensions
if not defined NOVA_ROOT set "NOVA_ROOT=C:\nova"
if not defined NOVA_GGML_VULKAN set "NOVA_GGML_VULKAN=0"
set "R=%NOVA_ROOT%"
call "%~dp0versions.bat"

set "CURL=curl -fsSL --ssl-no-revoke --retry 3"
set "GIT=git -c http.sslBackend=openssl -c core.autocrlf=false"
if defined NOVA_PROXY (
  set "CURL=%CURL% -x %NOVA_PROXY%"
  set "GIT=%GIT% -c http.proxy=%NOVA_PROXY%"
)

where git >nul 2>&1 || (echo [setup] git not found. Install Git for Windows first. & exit /b 1)
call :find_vs || exit /b 1
for %%d in (dl tools deps src) do if not exist "%R%\%%d" mkdir "%R%\%%d"

echo [setup] == 7zr
call :fetch "%SEVENZR_URL%" "%R%\tools\7zr.exe" %SEVENZR_SHA256% || goto fail
set "SZ=%R%\tools\7zr.exe"

echo [setup] == boost %BOOST_VER%
set "BOOST_ROOT=%R%\deps\boost_%BOOST_VER%"
if not exist "%BOOST_ROOT%\boost\version.hpp" (
  call :fetch "%BOOST_URL%" "%R%\dl\boost_%BOOST_VER%.7z" %BOOST_SHA256% || goto fail
  "%SZ%" x -y -bd -o"%R%\deps" "%R%\dl\boost_%BOOST_VER%.7z" > "%R%\boost-extract.log" 2>&1 || (type "%R%\boost-extract.log" & echo [setup] 7zr extract boost failed & goto fail)
)
rem b2 cannot find vcvarsall by itself ("don't know how to make ...vcvarsall.bat"), skips everything and still
rem exits 0. So enter the VS environment first and give b2 a setup script that does nothing.
> "%R%\tools\nosetup.bat" echo @exit /b 0
set "BJAM_VER=%BJAM_TOOLSET:msvc-=%"
> "%R%\tools\user-config.jam" echo using msvc : %BJAM_VER% : cl.exe : ^<setup^>%R:\=/%/tools/nosetup.bat ;
call :boost x64 64 || goto fail
call :boost x86 32 || goto fail

echo [setup] == sources
call :clone "%GGML_URL%" "%R%\src\ggml" %GGML_SHA% || goto fail
call :clone "%LIBRIME_URL%" "%R%\src\librime" %LIBRIME_SHA% || goto fail
call :clone "%LUA_URL%" "%R%\src\librime-lua" %LUA_SHA% || goto fail
call :clone "%LUA_URL%" "%R%\src\librime-lua\thirdparty" %LUA_THIRDPARTY_SHA% || goto fail
call :clone "%OCTAGRAM_URL%" "%R%\src\librime-octagram" %OCTAGRAM_SHA% || goto fail
if not exist "%R%\nova-windows\.git" (
  %GIT% clone -q --depth 1 -b %NOVA_BRANCH% "%NOVA_WINDOWS_URL%" "%R%\nova-windows" || goto fail
  %GIT% -C "%R%\nova-windows" submodule update -q --init --depth 1 plum || goto fail
)
if not exist "%R%\nova-macos\.git" (
  %GIT% clone -q --depth 1 -b %NOVA_BRANCH% "%NOVA_MACOS_URL%" "%R%\nova-macos" || goto fail
)

echo [setup] == librime deps
if not exist "%R%\src\librime\.nova-deps-ok" (
  call :fetch "%RIMEDEPS_URL%" "%R%\dl\rime-deps.7z" %RIMEDEPS_SHA256% || goto fail
  "%SZ%" x -y -bd -o"%R%\src\librime" "%R%\dl\rime-deps.7z" >nul || goto fail
  > "%R%\src\librime\.nova-deps-ok" echo %RIMEDEPS_SHA256%
)
if not exist "%R%\src\librime\plugins\lua" mklink /j "%R%\src\librime\plugins\lua" "%R%\src\librime-lua" >nul || goto fail
if not exist "%R%\src\librime\plugins\octagram" mklink /j "%R%\src\librime\plugins\octagram" "%R%\src\librime-octagram" >nul || goto fail

echo [setup] == ggml
if not exist "%R%\ggml-install\bin\ggml.dll" call :ggml || goto fail
if not exist "%R%\ggml-install\bin\ggml.dll" goto fail

echo [setup] == build
call "%~dp0build.bat" || goto fail
if "%NOVA_SKIP_NSIS%"=="1" goto skip_nsis
echo [setup] == check NSIS (makensis.exe)
if not exist "%ProgramFiles(x86)%\NSIS\makensis.exe" if not exist "%ProgramFiles%\NSIS\makensis.exe" if not exist "%R%\tools\nsis\makensis.exe" (
  where makensis.exe >nul 2>&1 || (
    where winget >nul 2>&1 && winget install --id NSIS.NSIS -e --silent --accept-package-agreements --accept-source-agreements
  )
)
:skip_nsis
echo [setup] SETUP_OK
exit /b 0

:fail
echo [setup] SETUP_FAILED
exit /b 1

rem ---------------------------------------------------------------------------
:find_vs
set "VSWHERE_DIR=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer"
if not exist "%VSWHERE_DIR%\vswhere.exe" (echo [setup] Visual Studio not found. & exit /b 1)
set "VSDIR="
pushd "%VSWHERE_DIR%" || exit /b 1
for /f "usebackq delims=" %%i in (`vswhere.exe -version "[17.0,18.0)" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR for /f "usebackq delims=" %%i in (`vswhere.exe -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
popd
if not defined VSDIR (echo [setup] VS C++ tools not found. & exit /b 1)
echo [setup] VSDIR=%VSDIR%
set "VCVARS=%VSDIR%\VC\Auxiliary\Build\vcvarsall.bat"
set "CMAKEBIN=%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
set "NINJABIN=%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"
if not exist "%VSDIR%\VC\Tools\MSVC" (echo [setup] MSVC missing in "%VSDIR%" & exit /b 1)
exit /b 0

rem :fetch <url> <file> <sha256>   download and verify; skip if the file is there and matches
:fetch
if exist "%~2" (
  certutil -hashfile "%~2" SHA256 | findstr /i /x "%~3" >nul && exit /b 0
  del /q "%~2"
)
%CURL% -o "%~2" "%~1" || (echo [setup] download failed: %~1 & exit /b 1)
certutil -hashfile "%~2" SHA256 | findstr /i /x "%~3" >nul || (echo [setup] sha256 mismatch: %~2 & del /q "%~2" & exit /b 1)
exit /b 0

rem :clone <url> <dir> <commit>   fetch only this commit
:clone
if exist "%~2\.git" (
  for /f %%h in ('git -C "%~2" rev-parse HEAD') do if /i "%%h"=="%~3" exit /b 0
  echo [setup] %~2 is not at %~3. Delete it and rerun.
  exit /b 1
)
git init -q "%~2" || exit /b 1
git -C "%~2" remote add origin "%~1"
%GIT% -C "%~2" fetch -q --depth 1 origin %~3 || (echo [setup] fetch failed: %~1 %~3 & exit /b 1)
git -C "%~2" checkout -q FETCH_HEAD || exit /b 1
exit /b 0

rem :boost <vcvars arch> <address-model>   log in %NOVA_ROOT%\boost-<arch>.log
:boost
set "BLIB=%BOOST_ROOT%\stage\lib\libboost_wserialization-vc143-mt-s-x%~2-1_84.lib"
if exist "%BLIB%" exit /b 0
setlocal
call "%VCVARS%" %~1 > "%R%\vcvars-%~1.log" 2>&1 || (type "%R%\vcvars-%~1.log" & echo [setup] vcvarsall %~1 failed & exit /b 1)
cd /d "%BOOST_ROOT%"
if not exist b2.exe (
  call bootstrap.bat msvc > "%R%\boost-bootstrap.log" 2>&1 || (
    echo [setup] boost bootstrap.bat msvc failed
    type "%R%\boost-bootstrap.log"
    if exist bootstrap.log type bootstrap.log
    exit /b 1
  )
)
b2 --user-config="%R%\tools\user-config.jam" -j8 --with-filesystem --with-json --with-locale --with-regex --with-serialization --with-system --with-thread define=BOOST_USE_WINAPI_VERSION=0x0603 toolset=%BJAM_TOOLSET% link=static runtime-link=static --build-type=complete architecture=x86 address-model=%~2 stage > "%R%\boost-%~1.log" 2>&1
endlocal
if not exist "%BLIB%" (
  echo [setup] boost %~1 build failed, see %R%\boost-%~1.log
  powershell -NoProfile -Command "if (Test-Path '%R%\boost-%~1.log') { Get-Content '%R%\boost-%~1.log' -Tail 80 }"
  exit /b 1
)
exit /b 0

rem :ggml   a subroutine because %PATH% inside a ( ) block expands before vcvarsall runs
:ggml
setlocal
call "%VCVARS%" x64 >nul || exit /b 1
set "PATH=%CMAKEBIN%;%NINJABIN%;%PATH%"
rem Build ggml with dynamic CPU backend variants (GGML_BACKEND_DL=ON + GGML_CPU_ALL_VARIANTS=ON)
rem so non-AVX2 CPUs fall back cleanly to ggml-cpu-x64/sse42 instead of crashing with 0xC000001D,
rem while modern CPUs still pick Haswell/AlderLake/SkylakeX at runtime. All DLLs link /MT (no VC++ redist).
rem Optional Vulkan GPU backend is enabled only when NOVA_GGML_VULKAN=1 (default 0).
if "%NOVA_GGML_VULKAN%"=="1" call :find_vulkan || exit /b 1
if exist "%R%\src\ggml\build" rmdir /s /q "%R%\src\ggml\build"
if exist "%R%\ggml-install" rmdir /s /q "%R%\ggml-install"
if "%NOVA_GGML_VULKAN%"=="1" (
  cmake -S "%R%\src\ggml" -B "%R%\src\ggml\build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded -DBUILD_SHARED_LIBS=ON -DGGML_BACKEND_DL=ON -DGGML_CPU_ALL_VARIANTS=ON -DGGML_NATIVE=OFF -DGGML_OPENMP=OFF -DGGML_CPU_REPACK=ON -DGGML_LLAMAFILE=ON -DGGML_VULKAN=ON "-DCMAKE_PREFIX_PATH=%VULKAN_SDK:\=/%" -DGGML_BUILD_TESTS=OFF -DGGML_BUILD_EXAMPLES=OFF "-DCMAKE_INSTALL_PREFIX=%R:\=/%/ggml-install" > "%R%\ggml.log" 2>&1 || (type "%R%\ggml.log" & exit /b 1)
) else (
  cmake -S "%R%\src\ggml" -B "%R%\src\ggml\build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded -DBUILD_SHARED_LIBS=ON -DGGML_BACKEND_DL=ON -DGGML_CPU_ALL_VARIANTS=ON -DGGML_NATIVE=OFF -DGGML_OPENMP=OFF -DGGML_CPU_REPACK=ON -DGGML_LLAMAFILE=ON -DGGML_VULKAN=OFF -DGGML_BUILD_TESTS=OFF -DGGML_BUILD_EXAMPLES=OFF "-DCMAKE_INSTALL_PREFIX=%R:\=/%/ggml-install" > "%R%\ggml.log" 2>&1 || (type "%R%\ggml.log" & exit /b 1)
)
cmake --build "%R%\src\ggml\build" -j 8 >> "%R%\ggml.log" 2>&1 || (type "%R%\ggml.log" & exit /b 1)
cmake --install "%R%\src\ggml\build" >> "%R%\ggml.log" 2>&1 || exit /b 1
> "%R%\ggml-install\.nova-ggml-vulkan" echo %NOVA_GGML_VULKAN%
endlocal
exit /b 0

:find_vulkan
if not defined VULKAN_SDK (
  for /d %%d in ("C:\VulkanSDK\*") do set "VULKAN_SDK=%%~fd"
)
if not defined VULKAN_SDK (echo [setup] VULKAN_SDK not found for NOVA_GGML_VULKAN=1 & exit /b 1)
if not exist "%VULKAN_SDK%\Bin\glslc.exe" (echo [setup] missing glslc.exe in %VULKAN_SDK% & exit /b 1)
set "PATH=%VULKAN_SDK%\Bin;%PATH%"
exit /b 0
