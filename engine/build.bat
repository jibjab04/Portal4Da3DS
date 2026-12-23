@echo off
setlocal enabledelayedexpansion

set DKP=%DEVKITPRO%
if not exist "%DKP%\devkitARM\bin\arm-none-eabi-gcc.exe" (
    if exist "C:\devkitPro\devkitARM\bin\arm-none-eabi-gcc.exe" (
        set DKP=C:\devkitPro
    ) else if exist "%USERPROFILE%\Downloads\dkp\root\opt\devkitpro\devkitARM\bin\arm-none-eabi-gcc.exe" (
        set DKP=%USERPROFILE%\Downloads\dkp\root\opt\devkitpro
    ) else (
        echo ERROR: devkitARM not found!
        exit /b 1
    )
)

set GCC=%DKP%\devkitARM\bin\arm-none-eabi-gcc.exe
set PICASSO=%DKP%\tools\bin\picasso.exe
set BIN2S=%DKP%\tools\bin\bin2s.exe
set X3DSX=%DKP%\tools\bin\3dsxtool.exe
set LIBCTRU=%DKP%\libctru
set SPECS=%DKP%\devkitARM\arm-none-eabi\lib\3dsx.specs

set ROOT=%~dp0
set BUILD=%ROOT%build
if not exist "%BUILD%" mkdir "%BUILD%"

echo [1/4] Assembling PICA200 vertex shaders...
for %%S in (world model ui) do (
    "%PICASSO%" -o "%BUILD%\%%S.shbin" "%ROOT%source\shaders\%%S.v.pica"
    if errorlevel 1 exit /b 1
    "%BIN2S%" -a 4 -H "%BUILD%\%%S_shbin.h" "%BUILD%\%%S.shbin" > "%BUILD%\%%S_shbin.s"
    if errorlevel 1 exit /b 1
    "%GCC%" -x assembler-with-cpp -c "%BUILD%\%%S_shbin.s" -o "%BUILD%\%%S_shbin.o"
    if errorlevel 1 exit /b 1
)

echo [2/4] Compiling Portal3DS ARM11 C sources...
set CFLAGS=-Wall -Wextra -Wno-unused-parameter -O2 -mword-relocations -ffunction-sections -fdata-sections -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft -D__3DS__ -I"%LIBCTRU%\include" -I"%BUILD%" -I"%ROOT%source"
set OBJS=%BUILD%\world_shbin.o %BUILD%\model_shbin.o %BUILD%\ui_shbin.o

for %%F in ("%ROOT%source\*.c") do (
    echo   CC %%~nxF
    "%GCC%" %CFLAGS% -c "%%F" -o "%BUILD%\%%~nF.o"
    if errorlevel 1 exit /b 1
    set OBJS=!OBJS! "%BUILD%\%%~nF.o"
)

echo [3/4] Linking Portal3DS.elf...
set LDFLAGS=-specs="%SPECS%" -march=armv6k -mtune=mpcore -mfloat-abi=hard -Wl,--gc-sections -L"%LIBCTRU%\lib"
"%GCC%" %LDFLAGS% %OBJS% -lcitro3d -lctru -lm -o "%BUILD%\Portal3DS.elf"
if errorlevel 1 exit /b 1

echo [4/4] Building Portal3DS.3dsx and staging into dist\engine...
set BANNERTOOL=%ROOT%..\dist\tools\bannertool.exe
set ICONPNG=%ROOT%..\dist\engine\icon.png
if exist "%BANNERTOOL%" if exist "%ICONPNG%" (
    "%BANNERTOOL%" makesmdh -s "Portal" -l "Portal" -p "Valve" -i "%ICONPNG%" -o "%BUILD%\Portal3DS.smdh"
    "%X3DSX%" "%BUILD%\Portal3DS.elf" "%BUILD%\Portal3DS.3dsx" --smdh="%BUILD%\Portal3DS.smdh"
) else (
    "%X3DSX%" "%BUILD%\Portal3DS.elf" "%BUILD%\Portal3DS.3dsx"
)
if errorlevel 1 exit /b 1

set DISTENG=%ROOT%..\dist\engine
if not exist "%DISTENG%" mkdir "%DISTENG%"
copy /y "%BUILD%\Portal3DS.elf" "%DISTENG%\Portal3DS.elf" >nul
copy /y "%BUILD%\Portal3DS.3dsx" "%DISTENG%\Portal3DS.3dsx" >nul
copy /y "%ROOT%app.rsf" "%DISTENG%\app.rsf" >nul

echo SUCCESS: Built Portal3DS.elf and Portal3DS.3dsx!
