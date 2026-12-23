@echo off
rem Builds PortalConverter.exe using the C# compiler that ships with Windows (.NET Framework 4.x)
setlocal
set CSC=%WINDIR%\Microsoft.NET\Framework64\v4.0.30319\csc.exe
if not exist "%CSC%" set CSC=%WINDIR%\Microsoft.NET\Framework\v4.0.30319\csc.exe
set FW=%WINDIR%\Microsoft.NET\Framework64\v4.0.30319
if not exist "%~dp0..\dist" mkdir "%~dp0..\dist"
"%CSC%" /nologo /optimize+ /target:exe /platform:x64 /out:"%~dp0..\dist\PortalConverter.exe" ^
  /r:System.dll /r:System.Core.dll /r:System.Drawing.dll /r:System.Windows.Forms.dll ^
  /r:"%FW%\System.IO.Compression.dll" /r:"%FW%\System.IO.Compression.FileSystem.dll" ^
  "%~dp0src\*.cs"
if errorlevel 1 exit /b 1
echo Built dist\PortalConverter.exe
