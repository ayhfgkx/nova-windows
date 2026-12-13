@echo off
rem Authenticode signing helper for Nova Windows binaries, uninstaller, and installer.
rem Keep this file ASCII-only: cmd parses .bat in the console code page.
rem
rem Usage:
rem   sign.bat --check          Check signing config and signtool availability.
rem                             Exit 0 = ready, 2 = not configured, 1 = config/tool error.
rem   sign.bat <file>           Sign and verify <file> with RFC 3161 SHA-256 timestamp.
rem
rem Configuration (either in env or in %NOVA_ROOT%\sign-env.bat on the Windows build host):
rem   1) Custom command (Azure Artifact Signing / SSL.com CodeSignTool / wrapper bat):
rem        set "NOVA_SIGN_CMD=C:\nova\sign-azure.bat"
rem      Invoked as: call %NOVA_SIGN_CMD% "<target>"
rem   2) Windows certificate store by SHA-1 thumbprint (recommended for OV / EV / SimplySign):
rem        set "NOVA_SIGN_SHA1=0123456789ABCDEF..."
rem   3) Windows certificate store by Subject name:
rem        set "NOVA_SIGN_SUBJECT=Your Publisher Name"
rem   4) Auto-select best code-signing cert in store:
rem        set "NOVA_SIGN_AUTO=1"
rem
rem Optional:
rem   NOVA_SIGN_TIMESTAMP_URL   Default: http://timestamp.digicert.com
rem   NOVA_SIGNTOOL             Explicit path to signtool.exe
rem   NOVA_SIGN_DESC            Default: Nova IME
rem   NOVA_SIGN_URL             Default: https://github.com/nova-ime/nova-windows
rem   NOVA_SIGN_SKIP_VERIFY=1   Skip `signtool verify /pa` (only for self-signed test certs)
rem   NOVA_SIGN_ENV_FILE        Override default %NOVA_ROOT%\sign-env.bat

setlocal EnableExtensions
if not defined NOVA_ROOT set "NOVA_ROOT=C:\nova"
set "SIGN_ENV=%NOVA_SIGN_ENV_FILE%"
if not defined SIGN_ENV set "SIGN_ENV=%NOVA_ROOT%\sign-env.bat"

if not "%NOVA_SIGN%"=="0" (
  if not defined NOVA_SIGN_ENV_LOADED (
    if exist "%SIGN_ENV%" (
      call "%SIGN_ENV%"
      set "NOVA_SIGN_ENV_LOADED=1"
    )
  )
)

set "MODE="
if defined NOVA_SIGN_CMD set "MODE=CMD"
if not defined MODE if defined NOVA_SIGN_SHA1 set "MODE=SHA1"
if not defined MODE if defined NOVA_SIGN_SUBJECT set "MODE=SUBJECT"
if not defined MODE if "%NOVA_SIGN_AUTO%"=="1" set "MODE=AUTO"

if "%~1"=="--check" goto do_check
if "%~1"=="" (
  echo [sign] usage: sign.bat ^(--check ^| ^<file^>^)
  exit /b 1
)

set "TARGET=%~1"
if not exist "%TARGET%" (
  echo [sign] target not found: %TARGET%
  exit /b 1
)
if not defined MODE (
  echo [sign] no signing configuration set
  exit /b 2
)

if "%MODE%"=="CMD" (
  call :find_signtool >nul 2>&1
) else (
  call :find_signtool || exit /b 1
)

if not defined NOVA_SIGN_TIMESTAMP_URL set "NOVA_SIGN_TIMESTAMP_URL=http://timestamp.digicert.com"
if not defined NOVA_SIGN_DESC set "NOVA_SIGN_DESC=Nova IME"
if not defined NOVA_SIGN_URL set "NOVA_SIGN_URL=https://github.com/nova-ime/nova-windows"

set "ATTEMPT=0"
:retry_sign
set /a ATTEMPT+=1
echo [sign] (%MODE%, try %ATTEMPT%/3) %TARGET%

if "%MODE%"=="CMD" (
  call %NOVA_SIGN_CMD% "%TARGET%"
) else if "%MODE%"=="SHA1" (
  "%SIGNTOOL%" sign /fd sha256 /sha1 "%NOVA_SIGN_SHA1%" /tr "%NOVA_SIGN_TIMESTAMP_URL%" /td sha256 /d "%NOVA_SIGN_DESC%" /du "%NOVA_SIGN_URL%" "%TARGET%"
) else if "%MODE%"=="SUBJECT" (
  "%SIGNTOOL%" sign /fd sha256 /n "%NOVA_SIGN_SUBJECT%" /tr "%NOVA_SIGN_TIMESTAMP_URL%" /td sha256 /d "%NOVA_SIGN_DESC%" /du "%NOVA_SIGN_URL%" "%TARGET%"
) else if "%MODE%"=="AUTO" (
  "%SIGNTOOL%" sign /fd sha256 /a /tr "%NOVA_SIGN_TIMESTAMP_URL%" /td sha256 /d "%NOVA_SIGN_DESC%" /du "%NOVA_SIGN_URL%" "%TARGET%"
)

if not errorlevel 1 goto verify_sig
if %ATTEMPT% lss 3 (
  echo [sign] signing failed, retrying in 2s...
  ping -n 3 127.0.0.1 >nul
  goto retry_sign
)
echo [sign] FAILED after 3 attempts: %TARGET%
exit /b 1

:verify_sig
if "%NOVA_SIGN_SKIP_VERIFY%"=="1" (
  echo [sign] verify skipped ^(NOVA_SIGN_SKIP_VERIFY=1^): %TARGET%
  exit /b 0
)
if not defined SIGNTOOL (
  echo [sign] warning: signtool.exe not found, cannot run verify /pa on %TARGET%
  exit /b 0
)
"%SIGNTOOL%" verify /pa /q "%TARGET%"
if errorlevel 1 (
  echo [sign] verify /pa FAILED: %TARGET%
  exit /b 1
)
exit /b 0

:do_check
if not defined MODE exit /b 2
if "%MODE%"=="CMD" (
  call :find_signtool >nul 2>&1
  echo [sign] mode=CMD
  exit /b 0
)
call :find_signtool || exit /b 1
echo [sign] mode=%MODE% signtool=%SIGNTOOL%
exit /b 0

:find_signtool
set "SIGNTOOL="
if defined NOVA_SIGNTOOL if exist "%NOVA_SIGNTOOL%" (
  set "SIGNTOOL=%NOVA_SIGNTOOL%"
  exit /b 0
)
for /f "delims=" %%p in ('where signtool.exe 2^>nul') do (
  set "SIGNTOOL=%%p"
  exit /b 0
)
call :check_kits_dir "%ProgramFiles(x86)%\Windows Kits\10\bin" && exit /b 0
call :check_kits_dir "%ProgramFiles%\Windows Kits\10\bin" && exit /b 0
echo [sign] signtool.exe not found. Install Windows 10/11 SDK or set NOVA_SIGNTOOL.
exit /b 1

:check_kits_dir
set "KITS_BASE=%~1"
if not exist "%KITS_BASE%" exit /b 1
pushd "%KITS_BASE%" >nul 2>&1 || exit /b 1
for /f "delims=" %%v in ('dir /b /ad /o-n "10.*" 2^>nul') do (
  if not defined SIGNTOOL if exist "%%v\x64\signtool.exe" set "SIGNTOOL=%KITS_BASE%\%%v\x64\signtool.exe"
)
if not defined SIGNTOOL if exist "x64\signtool.exe" set "SIGNTOOL=%KITS_BASE%\x64\signtool.exe"
popd
if defined SIGNTOOL exit /b 0
exit /b 1
