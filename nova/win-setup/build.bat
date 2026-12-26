@echo off
rem Build the Nova Windows binaries. Environment comes from setup.bat; package.sh runs this. Last line BUILD_OK on success. See README.md.
rem
rem   1. copy nova-macos\nova-lm into librime\plugins\nova-lm, build rime.dll (librime + lua + octagram + nova-lm + ggml).
rem      Windows librime cannot load plugin DLLs, so nova-lm is compiled into rime.dll.
rem   2. copy nova-macos\nova-ui into nova-windows\nova-ui; rime headers/libs into include\ lib64\ output\.
rem   3. build weasel: whole x64 solution, then Win32 WeaselTSF (weasel.dll for 32-bit apps) and WeaselSetup.
rem Logs: %NOVA_ROOT%\build-*.log. Keep this file ASCII-only: cmd parses .bat in the console code page.
setlocal EnableExtensions
if not defined NOVA_ROOT set "NOVA_ROOT=C:\nova"
if not defined NOVA_APP_VERSION (
  rem Package labels may carry suffixes; plugin compatibility needs numbers.
  if defined NOVA_VI_VERSION (
    set "NOVA_APP_VERSION=%NOVA_VI_VERSION%"
  ) else (
    if defined NOVA_VERSION (set "NOVA_APP_VERSION=%NOVA_VERSION%") else (set "NOVA_APP_VERSION=1.0.6.2")
  )
)
set "R=%NOVA_ROOT%"
call "%~dp0versions.bat"
set "BOOST_ROOT=%R%\deps\boost_%BOOST_VER%"
set "LR=%R%\src\librime"
set "W=%R%\nova-windows"
set "M=%R%\nova-macos"
if not defined NOVA_GGML_VULKAN set "NOVA_GGML_VULKAN=0"
for %%f in ("%W%\NovaSkinRenderer\build.cmd" "%M%\nova-ui\include\nova_skin.h" "%M%\nova-ui\src\skin_plan.cc") do (
  if not exist "%%~f" (
    echo [build] Missing static skin source: %%~f
    exit /b 1
  )
)
call :find_vs || exit /b 1

echo [build] == ggml dynamic backends (NOVA_GGML_VULKAN=%NOVA_GGML_VULKAN%)
set "GGML_NEED_BUILD=0"
set "GGML_BUILT_VK=0"
if not exist "%R%\ggml-install\bin\ggml.dll" set "GGML_NEED_BUILD=1"
if exist "%R%\ggml-install\.nova-ggml-vulkan" (
  set /p GGML_BUILT_VK=<"%R%\ggml-install\.nova-ggml-vulkan"
)
if not "%GGML_BUILT_VK%"=="%NOVA_GGML_VULKAN%" set "GGML_NEED_BUILD=1"
if "%NOVA_GGML_VULKAN%"=="1" if not exist "%R%\ggml-install\bin\ggml-vulkan.dll" set "GGML_NEED_BUILD=1"
if "%GGML_NEED_BUILD%"=="1" call :ggml || goto fail
if not exist "%R%\ggml-install\bin\ggml.dll" goto fail
if "%NOVA_GGML_VULKAN%"=="1" if not exist "%R%\ggml-install\bin\ggml-vulkan.dll" goto fail

echo [build] == rime.dll
if not exist "%LR%\plugins\nova-lm" mkdir "%LR%\plugins\nova-lm"
copy /y "%M%\nova-lm\nova_lm.cc" "%LR%\plugins\nova-lm\" >nul || goto fail
copy /y "%M%\nova-lm\tree_lm.h" "%LR%\plugins\nova-lm\" >nul || goto fail
copy /y "%M%\nova-lm\tree_lm_iface.h" "%LR%\plugins\nova-lm\" >nul || goto fail
copy /y "%M%\nova-lm\beam_policy.h" "%LR%\plugins\nova-lm\" >nul || goto fail
copy /y "%M%\nova-lm\mixed_tokenizer.h" "%LR%\plugins\nova-lm\" >nul || goto fail
copy /y "%M%\nova-lm\nova_context_helpers.h" "%LR%\plugins\nova-lm\" >nul || goto fail
copy /y "%M%\nova-lm\build-win.cmake" "%LR%\plugins\nova-lm\CMakeLists.txt" >nul || goto fail
if exist "%~dp0patches\nova_backend_win.h" copy /y "%~dp0patches\nova_backend_win.h" "%LR%\plugins\nova-lm\" >nul || goto fail
if exist "%~dp0patches\nova-lm-gpu-backend.patch" (
  git -C "%LR%" apply --directory=plugins/nova-lm --unsafe-paths "%~dp0patches\nova-lm-gpu-backend.patch" || goto fail
)
rem Nova patch on librime (nova-macos\nova-lm\librime-nova.patch). Skip if already applied; reset src/ if an older patch was applied.
git -C "%LR%" apply --reverse --check "%M%\nova-lm\librime-nova.patch" >nul 2>&1 || (git -C "%LR%" checkout -- src/ && git -C "%LR%" apply "%M%\nova-lm\librime-nova.patch") || goto fail
rem Nova generational/bounded GC patch on librime-lua (eliminates per-keystroke full GC stutter).
git -C "%R%\src\librime-lua" apply --reverse --check "%M%\nova-lm\librime-lua-gc.patch" >nul 2>&1 || (git -C "%R%\src\librime-lua" checkout -- src/ && git -C "%R%\src\librime-lua" apply "%M%\nova-lm\librime-lua-gc.patch") || goto fail
call :librime || goto fail

echo [build] == weasel x64
if not exist "%W%\nova-ui\src" mkdir "%W%\nova-ui\src"
if not exist "%W%\nova-ui\include" mkdir "%W%\nova-ui\include"
copy /y "%M%\nova-ui\src\*.cc" "%W%\nova-ui\src\" >nul || goto fail
copy /y "%M%\nova-ui\src\*.h" "%W%\nova-ui\src\" >nul 2>&1
copy /y "%M%\nova-ui\include\*.h" "%W%\nova-ui\include\" >nul || goto fail
rem Apply the Nova candidate auxiliary-code tree display patch.
git -C "%W%" apply --reverse --check "%W%\nova\patches\nova-ui-aux.patch" >nul 2>&1 || (git -C "%W%" apply "%W%\nova\patches\nova-ui-aux.patch") || goto fail
if not exist "%W%\lib64" mkdir "%W%\lib64"
copy /y "%LR%\dist\include\rime_*.h" "%W%\include\" >nul || goto fail
copy /y "%LR%\dist\lib\rime.lib" "%W%\lib64\" >nul || goto fail
copy /y "%LR%\dist\lib\rime.dll" "%W%\output\" >nul || goto fail
if exist "%LR%\dist\bin\rime_deployer.exe" copy /y "%LR%\dist\bin\rime_deployer.exe" "%W%\output\" >nul || goto fail
del /f /q "%W%\output\ggml*.dll" >nul 2>&1
copy /y "%R%\ggml-install\bin\ggml.dll" "%W%\output\" >nul || goto fail
copy /y "%R%\ggml-install\bin\ggml-base.dll" "%W%\output\" >nul || goto fail
copy /y "%R%\ggml-install\bin\ggml-cpu-*.dll" "%W%\output\" >nul || goto fail
if exist "%W%\output\backends\vulkan\ggml-vulkan.dll" del /f /q "%W%\output\backends\vulkan\ggml-vulkan.dll" >nul 2>&1
if "%NOVA_GGML_VULKAN%"=="1" (
  if not exist "%W%\output\backends\vulkan" mkdir "%W%\output\backends\vulkan"
  copy /y "%R%\ggml-install\bin\ggml-vulkan.dll" "%W%\output\backends\vulkan\" >nul || goto fail
)
rem Build Tools has no MFC; the .rc files only need afxres.h for winres.h, so use a stub
copy /y "%~dp0inc\afxres.h" "%W%\include\afxres.h" >nul || goto fail
call :weasel64 || goto fail

echo [build] == weasel Win32
call :weasel32 || goto fail

if exist "%R%\deps\onnxruntime\include\onnxruntime_cxx_api.h" (
  echo [build] == NovaVoice x64
  call :novavoice || goto fail
) else (
  echo [build] == NovaVoice skipped ^(%R%\deps\onnxruntime not found^)
)

for %%f in (weasel.dll weaselx64.dll NovaServer.exe WeaselDeployer.exe NovaPlugins.exe NovaSkinRenderer.dll WeaselSetup.exe rime.dll ggml.dll ggml-base.dll) do (
  if not exist "%W%\output\%%f" (echo [build] missing output\%%f & goto fail)
)
if not exist "%W%\output\ggml-cpu-*.dll" (echo [build] missing output\ggml-cpu-*.dll & goto fail)
if "%NOVA_GGML_VULKAN%"=="1" if not exist "%W%\output\backends\vulkan\ggml-vulkan.dll" (echo [build] missing output\backends\vulkan\ggml-vulkan.dll & goto fail)
echo [build] BUILD_OK
exit /b 0

:fail
echo [build] BUILD_FAILED
exit /b 1

rem ---------------------------------------------------------------------------
:find_vs
set "VSWHERE_DIR=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer"
if not exist "%VSWHERE_DIR%\vswhere.exe" (echo [build] Visual Studio not found. & exit /b 1)
set "VSDIR="
pushd "%VSWHERE_DIR%" || exit /b 1
for /f "usebackq delims=" %%i in (`vswhere.exe -version "[17.0,18.0)" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR for /f "usebackq delims=" %%i in (`vswhere.exe -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
popd
if not defined VSDIR (echo [build] VS C++ tools not found. & exit /b 1)
set "VCVARS=%VSDIR%\VC\Auxiliary\Build\vcvarsall.bat"
set "CMAKEBIN=%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
set "NINJABIN=%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"
exit /b 0

:ggml
setlocal
call "%VCVARS%" x64 >nul || exit /b 1
set "PATH=%CMAKEBIN%;%NINJABIN%;%PATH%"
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
if not defined VULKAN_SDK (echo [build] VULKAN_SDK not found for NOVA_GGML_VULKAN=1 & exit /b 1)
if not exist "%VULKAN_SDK%\Bin\glslc.exe" (echo [build] missing glslc.exe in %VULKAN_SDK% & exit /b 1)
set "PATH=%VULKAN_SDK%\Bin;%PATH%"
exit /b 0

:librime
setlocal
call "%VCVARS%" x64 >nul || exit /b 1
set "PATH=%CMAKEBIN%;%NINJABIN%;%PATH%"
set "LRF=%LR:\=/%"
cmake -S "%LR%" -B "%LR%\build" -G Ninja -DCMAKE_BUILD_TYPE:STRING=Release "-DCMAKE_USER_MAKE_RULES_OVERRIDE:PATH=%LRF%/cmake/c_flag_overrides.cmake" "-DCMAKE_USER_MAKE_RULES_OVERRIDE_CXX:PATH=%LRF%/cmake/cxx_flag_overrides.cmake" -DCMAKE_EXE_LINKER_FLAGS_INIT:STRING=-llibcmt -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded -DBUILD_STATIC=ON -DBUILD_SHARED_LIBS=ON -DBUILD_TEST=OFF -DENABLE_LOGGING=ON "-DCMAKE_PREFIX_PATH:PATH=%LRF%" "-DCMAKE_INSTALL_PREFIX:PATH=%LRF%/dist" "-DNOVA_GGML_DIR:PATH=%R:\=/%/ggml-install" > "%R%\build-librime.log" 2>&1 || (type "%R%\build-librime.log" & exit /b 1)
cmake --build "%LR%\build" --target install -j 8 >> "%R%\build-librime.log" 2>&1 || (type "%R%\build-librime.log" & exit /b 1)
findstr /c:"rime_plugins_modules: lua;nova_lm;octagram" "%R%\build-librime.log" >nul || (echo [build] librime plugins missing, see build-librime.log & exit /b 1)
endlocal
exit /b 0

:weasel64
setlocal
call "%VCVARS%" x64 >nul || exit /b 1
call :resolve_sdk
set "INCLUDE=%~dp0inc;%INCLUDE%"
cd /d "%W%"
cscript //nologo render.js weasel.props BOOST_ROOT PLATFORM_TOOLSET VERSION_MAJOR VERSION_MINOR VERSION_PATCH PRODUCT_VERSION FILE_VERSION NOVA_APP_VERSION || exit /b 1
call NovaSkinRenderer\build.cmd || exit /b 1
rem Rebuild all UI/IPC consumers together: tar preserves timestamps across branches.
msbuild weasel.sln /m /t:Rebuild /p:Configuration=Release /p:Platform=x64 /p:WindowsTargetPlatformVersion=%EFFECTIVE_SDKVER% /nologo /v:minimal > "%R%\build-weasel64.log" 2>&1 || (findstr /i "error" "%R%\build-weasel64.log" & exit /b 1)
endlocal
exit /b 0

:weasel32
setlocal
call "%VCVARS%" x86 >nul || exit /b 1
call :resolve_sdk
set "INCLUDE=%~dp0inc;%INCLUDE%"
cd /d "%W%"
msbuild WeaselTSF\WeaselTSF.vcxproj /m /t:Rebuild /p:Configuration=Release /p:Platform=Win32 /p:SolutionDir=%W%\ /p:WindowsTargetPlatformVersion=%EFFECTIVE_SDKVER% /nologo /v:minimal > "%R%\build-weasel32.log" 2>&1 || (findstr /i "error" "%R%\build-weasel32.log" & exit /b 1)
msbuild WeaselSetup\WeaselSetup.vcxproj /m /t:Rebuild /p:Configuration=Release /p:Platform=Win32 /p:SolutionDir=%W%\ /p:WindowsTargetPlatformVersion=%EFFECTIVE_SDKVER% /nologo /v:minimal >> "%R%\build-weasel32.log" 2>&1 || (findstr /i "error" "%R%\build-weasel32.log" & exit /b 1)
endlocal
exit /b 0

:novavoice
setlocal
call "%VCVARS%" x64 >nul || exit /b 1
set "PATH=%CMAKEBIN%;%NINJABIN%;%PATH%"
if exist "%W%\NovaVoice\build" rmdir /s /q "%W%\NovaVoice\build"
cmake -S "%W%\NovaVoice" -B "%W%\NovaVoice\build" -G Ninja -DCMAKE_BUILD_TYPE=Release "-DNOVA_MACOS_DIR=%M:\=/%" "-DNOVA_GGML_DIR=%R:\=/%/ggml-install" "-DNOVA_ORT_DIR=%R:\=/%/deps/onnxruntime" > "%R%\build-novavoice.log" 2>&1 || (type "%R%\build-novavoice.log" & exit /b 1)
cmake --build "%W%\NovaVoice\build" -j 8 >> "%R%\build-novavoice.log" 2>&1 || (type "%R%\build-novavoice.log" & exit /b 1)
copy /y "%W%\NovaVoice\build\NovaVoice.exe" "%W%\output\" >nul || exit /b 1
copy /y "%W%\NovaVoice\build\NovaVoiceEngine.exe" "%W%\output\" >nul || exit /b 1
copy /y "%R%\deps\onnxruntime\lib\onnxruntime.dll" "%W%\output\" >nul || exit /b 1
"%W%\output\NovaVoiceEngine.exe" --self-test >> "%R%\build-novavoice.log" 2>&1 || (type "%R%\build-novavoice.log" & exit /b 1)
endlocal
exit /b 0

:resolve_sdk
set "EFFECTIVE_SDKVER=%SDKVER%"
if exist "%ProgramFiles(x86)%\Windows Kits\10\Include\%SDKVER%\um\windows.h" exit /b 0
if defined WindowsSDKVersion (
  set "EFFECTIVE_SDKVER=%WindowsSDKVersion:\=%"
)
echo [build] SDK %SDKVER% not installed, using %EFFECTIVE_SDKVER%
exit /b 0
