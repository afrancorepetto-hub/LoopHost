@echo off
REM Compila LoopHost con Visual Studio 2022 (o mas nuevo) y CMake.
REM Uso:  compilar-windows.bat                -> sin ASIO (WASAPI)
REM       compilar-windows.bat C:\asiosdk     -> con ASIO (carpeta que contiene "common\iasiodrv.h")

set ASIO=%~1
if "%ASIO%"=="" (
  cmake -S . -B build -A x64
) else (
  cmake -S . -B build -A x64 -DASIO_SDK_DIR="%ASIO%"
)
if errorlevel 1 goto :error

cmake --build build --config Release --parallel
if errorlevel 1 goto :error

build\LoopCoreTest_artefacts\Release\LoopCoreTest.exe
build\EngineTest_artefacts\Release\EngineTest.exe build
echo.
echo Listo: build\LoopHost_artefacts\Release\LoopHost.exe
goto :eof

:error
echo.
echo Hubo un error compilando. Revisa el mensaje de arriba.
exit /b 1
