@echo off
rem launcher/run.bat [SECONDS] -- HakiOS once, from Android back to Android, with nothing flashed: the system image's place on
rem the tablet's storage made if it is not there yet (once an image; the tablet's root), then one run of SECONDS -- the image's
rem own length if none is given --, after which the tablet is in Android again by itself.  The tablet in Android, USB debugging on.
rem Beside this file: boot.img, u880.payload and system.apfs of a release, hakios-pin and lpmeta.py, and platform-tools (adb,
rem fastboot) in a platform-tools\ folder or in PATH.  The other commands are hackios.py's own (launcher\README.md).
cd /d "%~dp0"
where python >nul 2>nul || (echo run.bat: no python ^(3.10 or newer is needed^) & exit /b 1)
if not exist system.apfs (echo run.bat: no system.apfs beside this script & exit /b 1)
python hackios.py check || exit /b 1
python hackios.py put --if-needed system.apfs || exit /b 1
python hackios.py boot %*
