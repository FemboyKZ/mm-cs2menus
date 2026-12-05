@echo off
rem make from cmd or PowerShell (.\make build): GNU make with Git for Windows' sh and tools first on PATH, as in Git Bash.
setlocal
set "GITBIN="
for /f "delims=" %%i in ('where git 2^>nul') do (
  if not defined GITBIN if exist "%%~dpi..\usr\bin\sh.exe" set "GITBIN=%%~dpi..\usr\bin"
  if not defined GITBIN if exist "%%~dpi..\..\usr\bin\sh.exe" set "GITBIN=%%~dpi..\..\usr\bin"
)
if not defined GITBIN (
  echo make.cmd: no Git for Windows found through git on PATH
  exit /b 1
)
set "PATH=%GITBIN%;%PATH%"
make.exe %*
exit /b %errorlevel%
