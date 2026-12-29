@echo off
setlocal
cd /d %~dp0
set EPOCROOT=\S60\devices\S60_3rd_FP2_SDK_v1.1\
set E=C:%EPOCROOT%epoc32
set PATH=%E%\tools;%E%\gcc\bin;%PATH%
if not exist out mkdir out
if exist out\Xplore.sis del out\Xplore.sis
if exist %E%\release\gcce\urel\Xplore.exe del %E%\release\gcce\urel\Xplore.exe
call bldmake bldfiles gcce > out\build.log 2>&1 || goto fail
rem abld build would also compile the static libraries as udeb
call abld makefile gcce >> out\build.log 2>&1
call abld -k resource gcce urel xplore >> out\build.log 2>&1
for %%t in (xpl7z xplsmb xplore) do call abld -k target gcce urel %%t >> out\build.log 2>&1
copy %E%\release\gcce\urel\Xplore.exe out > nul || goto fail
copy %E%\data\z\resource\apps\Xplore.rsc out > nul || goto fail
copy %E%\data\z\private\10003a3f\import\apps\Xplore_reg.rsc out > nul || goto fail
copy ..\LcgApps\src\Icon\Explorer\Icon.svg out > nul || goto fail
copy xplore.pkg out > nul || goto fail
cd out
mifconv Xplore.mif /X /c32 Icon.svg || goto fail
makesis xplore.pkg Xplore.sis || goto fail
echo BUILD-OK
exit /b 0
:fail
echo BUILD-FAILED
exit /b 1
