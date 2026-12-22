@echo off
REM ============================================================================
REM Step 10/10: Lightweight Nightly Backup Script (Native Windows — No Docker)
REM Schedule via Windows Task Scheduler: Daily at 02:00 AM
REM Target size: < 100 MB/day (keeps last 7 daily backups rolling)
REM ============================================================================

setlocal enabledelayedexpansion

REM --- CONFIGURE DESTINATION (Use D: drive or Google Drive sync folder) ---
set "BACKUP_ROOT=D:\EnergyMonitor_Backups"
set "INFLUX_DIR=C:\energy_stack\influxdb2"
set "GRAFANA_DIR=C:\energy_stack\grafana"
set "MOSQUITTO_DIR=C:\mosquitto"
set "TELEGRAF_DIR=C:\energy_stack\telegraf"
set "FIRMWARE_DIR=E:\ChatGPT\IoT\4.AI Enabled Smart Home Energy Monitoring System\firmware"
set "INFLUX_TOKEN=REPLACE_WITH_INFLUXDB_API_TOKEN"
set "KEEP_DAYS=7"

REM Build YYYY-MM-DD date stamp
for /f "tokens=2 delims==" %%I in ('wmic os get localdatetime /value') do set "DT=%%I"
set "DATESTAMP=%DT:~0,4%-%DT:~4,2%-%DT:~6,2%"
set "DEST=%BACKUP_ROOT%\%DATESTAMP%"

echo [%DATE% %TIME%] Starting nightly backup to %DEST% ...
if not exist "%DEST%" mkdir "%DEST%"

REM 1. InfluxDB v2 Online Hot Backup (preferred) or fallback folder copy
if exist "%INFLUX_DIR%\influx.exe" (
    echo [1/5] Running InfluxDB v2 backup...
    "%INFLUX_DIR%\influx.exe" backup "%DEST%\influxdb" --token "%INFLUX_TOKEN%" >nul 2>&1
) else (
    echo [1/5] Copying InfluxDB data folder...
    robocopy "%INFLUX_DIR%\data" "%DEST%\influxdb" /E /NFL /NDL /NJH /NJS >nul
)

REM 2. Grafana database (dashboards, alerts, users) + config
echo [2/5] Backing up Grafana DB & config...
if not exist "%DEST%\grafana" mkdir "%DEST%\grafana"
if exist "%GRAFANA_DIR%\data\grafana.db" copy /Y "%GRAFANA_DIR%\data\grafana.db" "%DEST%\grafana\" >nul
if exist "%GRAFANA_DIR%\conf\custom.ini" copy /Y "%GRAFANA_DIR%\conf\custom.ini" "%DEST%\grafana\" >nul

REM 3. Mosquitto config & password file
echo [3/5] Backing up Mosquitto config...
if not exist "%DEST%\mosquitto" mkdir "%DEST%\mosquitto"
if exist "%MOSQUITTO_DIR%\mosquitto.conf" copy /Y "%MOSQUITTO_DIR%\mosquitto.conf" "%DEST%\mosquitto\" >nul
if exist "%MOSQUITTO_DIR%\password.txt"   copy /Y "%MOSQUITTO_DIR%\password.txt"   "%DEST%\mosquitto\" >nul

REM 4. Telegraf config
echo [4/5] Backing up Telegraf config...
if exist "%TELEGRAF_DIR%\telegraf.conf" copy /Y "%TELEGRAF_DIR%\telegraf.conf" "%DEST%\" >nul

REM 5. Compiled ESP32 firmware .bin files (if present)
echo [5/5] Backing up ESP32 firmware .bin files...
if not exist "%DEST%\firmware_bins" mkdir "%DEST%\firmware_bins"
for /R "%FIRMWARE_DIR%" %%F in (*.bin) do copy /Y "%%F" "%DEST%\firmware_bins\" >nul

REM 6. Prune backups older than KEEP_DAYS (prevents disk fill-up)
echo [CLEANUP] Removing backups older than %KEEP_DAYS% days...
forfiles /P "%BACKUP_ROOT%" /D -%KEEP_DAYS% /C "cmd /c if @isdir==TRUE rmdir /S /Q @path" >nul 2>&1

echo [%DATE% %TIME%] Backup complete: %DEST%
endlocal
