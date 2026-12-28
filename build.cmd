@echo off
rem Builds build\PhysXLoader.dll and the test programs. sdk284 holds the PhysX 2.8.4 headers.
setlocal
rem A broken PATH entry (stray quote) makes vcvars32.bat quit silently, so start from a clean one.
set "PATH=%SystemRoot%\System32;%SystemRoot%;%SystemRoot%\System32\Wbem;%SystemRoot%\System32\WindowsPowerShell\v1.0"
if not defined VCVARS set "VCVARS=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars32.bat"
call "%VCVARS%" >nul || exit /b 1
cd /d "%~dp0"
if not exist build mkdir build
set CF=/nologo /c /O2 /MT /EHsc /W3 /std:c++17 /DWIN32 /D_CRT_SECURE_NO_WARNINGS /Fobuild\
cl %CF% /wd4996 /wd5033 /Isdk284\Physics\include /Isdk284\Foundation\include /Isdk284\Cooking\include /Isdk284\PhysXLoader\include bridge284.cpp || exit /b 1
cl %CF% fluid252.cpp sprites.cpp script.cpp rate.cpp water.cpp PhysXLoader.cpp || exit /b 1
link /nologo /DLL /MACHINE:X86 /OUT:build\PhysXLoader.dll /IMPLIB:build\PhysXLoader.lib /DEF:PhysXLoader.def build\bridge284.obj build\fluid252.obj build\sprites.obj build\script.obj build\rate.obj build\water.obj build\PhysXLoader.obj || exit /b 1
if exist tests\harness.cpp cl /nologo /O2 /MT /EHsc /W3 /std:c++17 /D_CRT_SECURE_NO_WARNINGS tests\harness.cpp /Fobuild\harness.obj /Fe:build\harness.exe /link /MACHINE:X86 /LARGEADDRESSAWARE || exit /b 1
