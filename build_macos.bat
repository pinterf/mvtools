@echo off
rem macOS build of MvTools2, DePan and DePanEstimate: arm64 (Apple silicon) and x86_64 (Intel Macs),
rem cross-compiled on Windows with the clang of llvm-mingw, lld as ld64.lld and Apple's MacOSX.sdk
rem (cmake\toolchains\clang-macos.cmake; the setup is the one of the AviSynth+ macOS build, see its
rem docs: contributing/cross_macos.rst). The two builds are joined into universal dylibs
rem (scripts\macho_lipo.py: llvm-mingw has no lipo).
rem Output: out\macOS\universal\ libmvtools2.dylib, libdepan.dylib, libdepanestimate.dylib
rem Compiles and links only: running needs a Mac.
rem
rem   LLVM_MINGW_ROOT  llvm-mingw installation
rem   MACOS_SDK        the extracted MacOSX.sdk
rem   MACOS_LD         lld as ld64.lld (a hard link to llvm-mingw's ld.lld.exe, next to its DLLs)
rem   BUILD_DIR        build directory root (default: build, as build\macos_arm64, build\macos_x86_64,
rem                    removed first)
setlocal
if not defined LLVM_MINGW_ROOT set "LLVM_MINGW_ROOT=C:\avsplus_build_deps\llvm-mingw-20261020-ucrt-x86_64"
if not defined MACOS_SDK set "MACOS_SDK=C:\avsplus_build_deps\MacOSX27.2.sdk"
if not defined MACOS_LD  set "MACOS_LD=C:\avsplus_build_deps\macos-ld\ld64.lld.exe"
if not defined BUILD_DIR set "BUILD_DIR=%~dp0build"
set "OUT=%~dp0out\macOS\universal"

if not exist "%LLVM_MINGW_ROOT%\bin\clang++.exe" ( echo ERROR: llvm-mingw not found at "%LLVM_MINGW_ROOT%", set LLVM_MINGW_ROOT & exit /b 1 )
if not exist "%MACOS_SDK%\SDKSettings.json" ( echo ERROR: MacOSX.sdk not found at "%MACOS_SDK%", set MACOS_SDK & exit /b 1 )
if not exist "%MACOS_LD%" ( echo ERROR: ld64.lld not found at "%MACOS_LD%", set MACOS_LD & exit /b 1 )
where ninja >nul 2>nul || ( echo ERROR: ninja.exe not found on PATH ^(e.g. pip install ninja^) & exit /b 1 )
where python >nul 2>nul || ( echo ERROR: python.exe not found on PATH & exit /b 1 )

call :build arm64 || exit /b 1
call :build x86_64 || exit /b 1

if not exist "%OUT%" mkdir "%OUT%"
for %%P in (Sources\libmvtools2 DePan\libdepan DePanEstimate\libdepanestimate) do (
  python -I "%~dp0scripts\macho_lipo.py" -output "%OUT%\%%~nP.dylib" "%BUILD_DIR%\macos_arm64\%%P.dylib" "%BUILD_DIR%\macos_x86_64\%%P.dylib"
  if errorlevel 1 ( echo ERROR: joining %%~nP.dylib failed & exit /b 1 )
)
echo Done: %OUT%
rem The DCT modes and DePanEstimate need FFTW at runtime (Homebrew: brew install fftw), not part of this build
endlocal
exit /b 0

rem :build <arm64|x86_64>
:build
set "B=%BUILD_DIR%\macos_%~1"
if exist "%B%" rmdir /s /q "%B%"
cmake -S "%~dp0." -B "%B%" -G Ninja -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_TOOLCHAIN_FILE="%~dp0cmake\toolchains\clang-macos.cmake" -DMVTOOLS_MACOS_ARCH=%~1 ^
  -DLLVM_MINGW_ROOT="%LLVM_MINGW_ROOT%" -DMACOS_SDK="%MACOS_SDK%" -DMACOS_LD="%MACOS_LD%"
if errorlevel 1 ( echo ERROR: CMake configure failed: macOS %~1 & exit /b 1 )
cmake --build "%B%" --parallel
if errorlevel 1 ( echo ERROR: build failed: macOS %~1 & exit /b 1 )
exit /b 0
