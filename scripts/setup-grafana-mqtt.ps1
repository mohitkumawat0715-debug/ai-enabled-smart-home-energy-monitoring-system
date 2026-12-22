<#
.SYNOPSIS
    Zero-touch setup for Native Windows Grafana + Direct MQTT Plugin + Live Energy Dashboard.
    - Installs grafana-mqtt-datasource plugin
    - Starts/restarts grafana-server.exe so plugin loads
    - Auto-creates MQTT Data Source (tcp://localhost:1883) via Grafana API
    - Auto-imports grafana\mqtt-live-dashboard.json with live datasource UID

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File ".\scripts\setup-grafana-mqtt.ps1"
    powershell -ExecutionPolicy Bypass -File ".\scripts\setup-grafana-mqtt.ps1" -GrafanaDir "C:\energy_stack\grafana" -GrafanaPass "admin"
#>

param(
    [string]$GrafanaDir  = "",
    [string]$GrafanaUrl  = "http://localhost:3000",
    [string]$GrafanaUser = "admin",
    [string]$GrafanaPass = "admin",
    [string]$MqttUri     = "tcp://localhost:1883"
)

$ErrorActionPreference = "Stop"

Write-Host "`n=== Grafana Direct MQTT Auto-Setup (No Docker / No InfluxDB) ===" -ForegroundColor Cyan

# 1. Auto-detect Grafana installation directory
if ([string]::IsNullOrWhiteSpace($GrafanaDir)) {
    $candidates = @(
        "C:\energy_stack\grafana",
        "C:\Program Files\GrafanaLabs\grafana",
        "C:\grafana"
    )
    foreach ($dir in $candidates) {
        if (Test-Path (Join-Path $dir "bin\grafana-server.exe")) {
            $GrafanaDir = $dir
            break
        }
    }
}

if ([string]::IsNullOrWhiteSpace($GrafanaDir) -or -not (Test-Path (Join-Path $GrafanaDir "bin\grafana-server.exe"))) {
    Write-Host "[ERROR] Grafana folder nahi mila! Please pass -GrafanaDir `"C:\path\to\grafana`"" -ForegroundColor Red
    exit 1
}

$GrafanaServer = Join-Path $GrafanaDir "bin\grafana-server.exe"
$GrafanaCli    = Join-Path $GrafanaDir "bin\grafana.exe"
$UseModernCli  = Test-Path $GrafanaCli
if (-not $UseModernCli) {
    $GrafanaCli = Join-Path $GrafanaDir "bin\grafana-cli.exe"
}

$DashboardFile = Join-Path (Split-Path -Parent $PSScriptRoot) "grafana\mqtt-live-dashboard.json"
if (-not (Test-Path $DashboardFile)) {
    Write-Host "[ERROR] Dashboard JSON nahi mila: $DashboardFile" -ForegroundColor Red
    exit 1
}

Write-Host "[OK] Grafana found: $GrafanaDir" -ForegroundColor Green

# 2. Install grafana-mqtt-datasource plugin
Write-Host "`n[1/4] Installing grafana-mqtt-datasource plugin..." -ForegroundColor Yellow
$pluginsDir = Join-Path $GrafanaDir "data\plugins"
New-Item -ItemType Directory -Force -Path $pluginsDir | Out-Null

if ($UseModernCli) {
    & $GrafanaCli cli --pluginsDir $pluginsDir plugins install grafana-mqtt-datasource
} else {
    & $GrafanaCli --pluginsDir $pluginsDir plugins install grafana-mqtt-datasource
}
Write-Host "[OK] MQTT plugin installed." -ForegroundColor Green

# 3. Restart / Start Grafana Server so plugin is loaded
Write-Host "`n[2/4] Starting / restarting Grafana server..." -ForegroundColor Yellow
$existingProc = Get-Process -Name "grafana-server" -ErrorAction SilentlyContinue
if ($existingProc) {
    Stop-Process -Name "grafana-server" -Force
    Start-Sleep -Seconds 2
}

$grafanaSvc = Get-Service -Name "Grafana" -ErrorAction SilentlyContinue
if ($grafanaSvc) {
    Restart-Service -Name "Grafana"
} else {
    Start-Process -FilePath $GrafanaServer -ArgumentList "--homepath `"$GrafanaDir`"" -WorkingDirectory $GrafanaDir -WindowStyle Minimized
}

# Wait until Grafana HTTP API responds
$ready = $false
for ($i = 1; $i -le 30; $i++) {
    try {
        $health = Invoke-RestMethod -Uri "$GrafanaUrl/api/health" -Method Get -TimeoutSec 2
        if ($health.database -eq "ok") {
            $ready = $true
            break
        }
    } catch {
        Start-Sleep -Seconds 1
    }
}

if (-not $ready) {
    Write-Host "[ERROR] Grafana $GrafanaUrl par start nahi hua (30s timeout)." -ForegroundColor Red
    exit 1
}
Write-Host "[OK] Grafana API is live at $GrafanaUrl" -ForegroundColor Green

# Build Basic Auth header
$pair = "${GrafanaUser}:${GrafanaPass}"
$b64  = [Convert]::ToBase64String([Text.Encoding]::ASCII.GetBytes($pair))
$headers = @{
    Authorization  = "Basic $b64"
    "Content-Type" = "application/json"
}

# 4. Auto-create MQTT Data Source (tcp://localhost:1883)
Write-Host "`n[3/4] Configuring MQTT Data Source ($MqttUri)..." -ForegroundColor Yellow
$dsName = "MQTT_Local"
$dsUid  = $null

try {
    $existingDs = Invoke-RestMethod -Uri "$GrafanaUrl/api/datasources/name/$dsName" -Method Get -Headers $headers
    $dsUid = $existingDs.uid
    Write-Host "[OK] Existing MQTT Data Source found (UID: $dsUid)" -ForegroundColor Green
} catch {
    $dsPayload = @{
        name      = $dsName
        type      = "grafana-mqtt-datasource"
        access    = "proxy"
        isDefault = $true
        jsonData  = @{
            uri = $MqttUri
        }
    } | ConvertTo-Json -Depth 5

    $createdDs = Invoke-RestMethod -Uri "$GrafanaUrl/api/datasources" -Method Post -Headers $headers -Body $dsPayload
    $dsUid = $createdDs.datasource.uid
    Write-Host "[OK] Created MQTT Data Source '$dsName' (UID: $dsUid)" -ForegroundColor Green
}

# 5. Auto-import mqtt-live-dashboard.json with actual datasource UID
Write-Host "`n[4/4] Importing Smart Home Live MQTT Dashboard..." -ForegroundColor Yellow
$rawJson = Get-Content -Path $DashboardFile -Raw -Encoding UTF8
$patchedJson = $rawJson.Replace('${DS_MQTT}', $dsUid)

$dashObj = $patchedJson | ConvertFrom-Json
$dashObj.PSObject.Properties.Remove("__inputs")
$dashObj | Add-Member -NotePropertyName "id" -NotePropertyValue $null -Force

$importBody = @{
    dashboard = $dashObj
    overwrite = $true
    message   = "Auto-imported via setup-grafana-mqtt.ps1"
} | ConvertTo-Json -Depth 20

$importResp = Invoke-RestMethod -Uri "$GrafanaUrl/api/dashboards/db" -Method Post -Headers $headers -Body $importBody
$finalUrl = "$GrafanaUrl$($importResp.url)"

Write-Host "`n============================================================" -ForegroundColor Cyan
Write-Host " SUCCESS! Grafana Direct MQTT Dashboard Ready!" -ForegroundColor Green
Write-Host " Open URL : $finalUrl" -ForegroundColor White
Write-Host " Login    : $GrafanaUser / $GrafanaPass" -ForegroundColor Gray
Write-Host "============================================================`n" -ForegroundColor Cyan

Start-Process $finalUrl
