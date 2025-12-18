@echo off

echo This script will open a new console window for each module.
echo In each window, the module will be built and then executed.
echo.

set /p NUM_WORKERS="Enter the number of workers to start (e.g., 2, default is 1): "
if not defined NUM_WORKERS set NUM_WORKERS=1

echo.
echo --- Query Control Parameters ---
set /p QUERY_FILE="Enter query file path relative to 'query_control' folder (default: src/queries/crear_materias.query): "
if not defined QUERY_FILE set QUERY_FILE=src/queries/crear_materias.query

set /p QUERY_PRIORITY="Enter priority for Query Control (default: ALTA): "
if not defined QUERY_PRIORITY set QUERY_PRIORITY=ALTA

echo.
echo Starting modules...
echo.

start "Storage" cmd /k "echo Building and running Storage... && cd storage && make clean && make && if exist bin\storage (bin\storage storage.config) else (echo Build failed, executable not found.) && pause"
timeout /t 2 > nul

start "Master" cmd /k "echo Building and running Master... && cd master && make clean && make && if exist bin\master (bin\master master.config) else (echo Build failed, executable not found.) && pause"
timeout /t 2 > nul

for /l %%i in (1,1,%NUM_WORKERS%) do (
    start "Worker %%i" cmd /k "echo Building and running Worker %%i... && cd worker && make clean && make && if exist bin\worker (bin\worker worker.config %%i) else (echo Build failed, executable not found.) && pause"
)
timeout /t 2 > nul

start "Query Control" cmd /k "echo Building and running Query Control... && cd query_control && make clean && make && if exist bin\query_control (bin\query_control queryControl.config %QUERY_FILE% %QUERY_PRIORITY%) else (echo Build failed, executable not found.) && pause"

echo.
echo All modules are starting in separate windows.
