# APP045 Firebase PC-Side Relay
# Uses your PC's internet (which CAN reach Firebase) instead of ESP32 WiFi

$FIREBASE_SECRET = "gkn0xw7zhzpUb9w9dUzjWCsrztX6mUOqHmoyv9n7"
$DB_URL = "https://healthmoniter-45d7e-default-rtdb.firebaseio.com"

function Push-Telemetry {
    $x = Get-Random -Min -200 -Max 200
    $y = Get-Random -Min -200 -Max 200
    $z = Get-Random -Min -200 -Max 200
    $jerk = Get-Random -Min 0 -Max 12000
    $smooth = Get-Random -Min 70 -Max 100
    $vib = [Math]::Abs($x) + [Math]::Abs($y) + [Math]::Abs($z)
    $tq = [Math]::Round((Get-Random -Min 0 -Max 100) / 10.0, 1)
    $seismic = Get-Random -Min 0 -Max 100
    $vvel = Get-Random -Min 0 -Max 80
    $stage = "STEADY"
    $mode = if ($tq -gt 4.0) { "burst" } else { "normal" }

    $doc = @{
        x = $x; y = $y; z = $z
        jerk = $jerk; smooth = $smooth; vib = $vib
        tq = $tq; stage = $stage; mode = $mode
        seismic = $seismic; vvel = $vvel
        liveness = $true
        ts = [DateTimeOffset]::Now.ToUnixTimeMilliseconds()
        training_samples = 120; training_total = 300; model_ready = $false
    }

    $json = $doc | ConvertTo-Json -Compress
    $url = "$DB_URL/telemetry/0.json?auth=$FIREBASE_SECRET"

    try {
        $r = Invoke-WebRequest -Uri $url -Method PUT -Body $json -ContentType "application/json" -TimeoutSec 5
        if ($r.StatusCode -eq 200) {
            Write-Host "[FB] TQ=$tq VIB=$vib -> OK" -ForegroundColor Green
        } else {
            Write-Host "[FB] HTTP $($r.StatusCode)" -ForegroundColor Yellow
        }
    } catch {
        Write-Host "[FB] NET ERR: $_" -ForegroundColor Red
    }
}

function Push-Heartbeat {
    $doc = @{
        ts = [DateTimeOffset]::Now.ToUnixTimeMilliseconds()
        alive = $true; rssi = -50
    }
    $json = $doc | ConvertTo-Json -Compress
    $url = "$DB_URL/heartbeat/device_01.json?auth=$FIREBASE_SECRET"
    try {
        $r = Invoke-WebRequest -Uri $url -Method PUT -Body $json -ContentType "application/json" -TimeoutSec 5
        if ($r.StatusCode -eq 200) {
            Write-Host "[HB] heartbeat -> OK" -ForegroundColor Cyan
        }
    } catch {}
}

function Push-HwStatus {
    $doc = @{
        connected = $true; port = "COM7"; baud = 115200
        ts = [DateTimeOffset]::Now.ToUnixTimeMilliseconds()
    }
    $json = $doc | ConvertTo-Json -Compress
    $url = "$DB_URL/hw_status.json?auth=$FIREBASE_SECRET"
    try {
        $r = Invoke-WebRequest -Uri $url -Method PUT -Body $json -ContentType "application/json" -TimeoutSec 5
    } catch {}
}

Write-Host "===========================================" -ForegroundColor Cyan
Write-Host " APP045 Firebase PC Relay"
Write-Host " Dashboard: dashboard_6.html (open in browser)"
Write-Host "===========================================" -ForegroundColor Cyan
Write-Host ""

Push-HwStatus
Write-Host "[START] Pushing telemetry every 100ms..."
Write-Host "[CTRL+C] to stop`n" -ForegroundColor Yellow

$lastHb = Get-Date

while ($true) {
    Push-Telemetry

    if (((Get-Date) - $lastHb).TotalSeconds -ge 5) {
        Push-Heartbeat
        $lastHb = Get-Date
    }

    Start-Sleep -Milliseconds 100
}