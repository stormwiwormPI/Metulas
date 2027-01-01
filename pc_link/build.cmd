@echo off
rem Builds "Metulas PC Link.exe" with the C# compiler that is part of Windows. Nothing to install.
cd /d "%~dp0"
set FW=%WINDIR%\Microsoft.NET\Framework64\v4.0.30319
"%FW%\csc.exe" /nologo /optimize+ /target:winexe /platform:x64 /out:"Metulas PC Link.exe" /win32manifest:app.manifest ^
 /r:System.dll /r:System.Core.dll /r:System.Drawing.dll /r:System.Windows.Forms.dll /r:System.Security.dll ^
 /r:"%FW%\WPF\WindowsBase.dll" /r:"%FW%\WPF\PresentationCore.dll" /r:System.Xaml.dll MetulasPcLink.cs
if errorlevel 1 (echo Build failed & exit /b 1)
echo Built "Metulas PC Link.exe"
