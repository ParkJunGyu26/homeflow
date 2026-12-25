param([string]$TaskName='HomeClimate-Weather')
$ErrorActionPreference='Stop'
$taskProject=Split-Path -Parent $PSScriptRoot
$taskPython=Join-Path $taskProject '.venv/Scripts/pythonw.exe'
$taskConfig=Join-Path $env:LOCALAPPDATA 'HomeClimateWeather/config.json'
if (-not (Test-Path -LiteralPath $taskConfig)) { throw 'Local weather config is required.' }
$taskSettingsJson=Get-Content -Raw -Encoding UTF8 -LiteralPath $taskConfig | ConvertFrom-Json
if (-not (Test-Path -LiteralPath $taskSettingsJson.key_file) -or
    [string]::IsNullOrWhiteSpace([IO.File]::ReadAllText($taskSettingsJson.key_file))) { throw 'API key is required before scheduling.' }
$taskStatePath=Join-Path $taskSettingsJson.root 'status.json'
if (-not (Test-Path -LiteralPath $taskStatePath)) { throw 'Verify a real API response and DB insert first.' }
$taskState=Get-Content -Raw -Encoding UTF8 -LiteralPath $taskStatePath | ConvertFrom-Json
if (-not $taskState.last_fetch_success.fetch_id) { throw 'Verify a real API response and DB insert first.' }
if (Get-ScheduledTask -TaskName $TaskName -ErrorAction SilentlyContinue) { throw 'Existing weather task preserved.' }
$taskUser=[Security.Principal.WindowsIdentity]::GetCurrent().Name
$taskAction=New-ScheduledTaskAction -Execute $taskPython -Argument ('"'+(Join-Path $PSScriptRoot 'weather.py')+'" collect-once --config "'+$taskConfig+'"') -WorkingDirectory $taskProject
$taskLogin=New-ScheduledTaskTrigger -AtLogOn -User $taskUser
$taskNow=Get-Date
$taskNext=$taskNow.Date.AddHours($taskNow.Hour).AddMinutes(([math]::Floor($taskNow.Minute/5)+1)*5)
$taskPolling=New-ScheduledTaskTrigger -Once -At $taskNext -RepetitionInterval (New-TimeSpan -Minutes 5)
$taskPrincipal=New-ScheduledTaskPrincipal -UserId $taskUser -LogonType Interactive -RunLevel Limited
$taskOptions=New-ScheduledTaskSettingsSet -MultipleInstances IgnoreNew -ExecutionTimeLimit (New-TimeSpan -Minutes 3) -StartWhenAvailable -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries
Register-ScheduledTask -TaskName $TaskName -Action $taskAction -Trigger @($taskLogin,$taskPolling) -Principal $taskPrincipal -Settings $taskOptions -Description 'KMA hourly observations; no IR. Checks readiness every 5 minutes; skips stored bases.' | Out-Null
Write-Output '날씨 수집 작업을 등록했습니다. 최초 실제 실행 결과는 별도로 확인하세요.'
