@echo off
setlocal
cd /d %~dp0
set EPOCROOT=\Nokia\devices\Nokia_Symbian_Belle_SDK_v1.0\
set E=C:%EPOCROOT%epoc32
set SBS_HOME=%E%\tools\sbs
set PATH=%SBS_HOME%\bin;C:\PROGRA~1\CodeSourcery\SOURCE~1\bin;%E%\tools;%PATH%
if not exist out mkdir out
if exist out\Xplore.sis del out\Xplore.sis
call sbs -k -b bld.inf --configpath=%~dp0sbs -c armv5_urel_gcce4_4_1.arm1176 > out\build.log 2>&1
if errorlevel 1 goto fail
copy %E%\release\armv5\urel\Xplore.exe out > nul || goto fail
copy %E%\data\z\resource\apps\Xplore.rsc out > nul || goto fail
copy %E%\data\z\private\10003a3f\import\apps\Xplore_reg.rsc out > nul || goto fail
copy ..\LcgApps\src\Icon\Explorer\Icon.svg out > nul || goto fail
copy xplore.pkg out > nul || goto fail
copy ..\S60v3\out\Data.dta out > nul || goto fail
cd out
mifconv Xplore.mif /X /c32 Icon.svg || goto fail
makesis xplore.pkg Xplore.sis || goto fail
echo BUILD-OK
exit /b 0
:fail
echo BUILD-FAILED
exit /b 1
