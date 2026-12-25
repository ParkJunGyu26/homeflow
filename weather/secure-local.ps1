param([string]$Root=(Join-Path $env:LOCALAPPDATA 'HomeClimateWeather'))
$ErrorActionPreference='Stop'
$taskExpected=[IO.Path]::GetFullPath((Join-Path $env:LOCALAPPDATA 'HomeClimateWeather'))
$taskRoot=[IO.Path]::GetFullPath($Root)
if ($taskRoot -ne $taskExpected) { throw 'Only the dedicated weather root is supported.' }
if (-not (Test-Path -LiteralPath $taskRoot)) { New-Item -ItemType Directory -Path $taskRoot | Out-Null }
$taskUser=[Security.Principal.WindowsIdentity]::GetCurrent().User
$taskSystem=New-Object Security.Principal.SecurityIdentifier('S-1-5-18')
$taskQueue=New-Object 'System.Collections.Generic.Queue[string]'
$taskQueue.Enqueue($taskRoot)
while ($taskQueue.Count -gt 0) {
    $taskPath=$taskQueue.Dequeue()
    if ($taskPath -ne $taskRoot -and -not $taskPath.StartsWith($taskRoot+'\')) { throw 'Weather ACL boundary failed.' }
    $taskItem=Get-Item -LiteralPath $taskPath -Force
    if ($taskItem.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Reparse points are not allowed.' }
    $taskInheritance=[Security.AccessControl.InheritanceFlags]::None
    if ($taskItem.PSIsContainer) {
        $taskAcl=New-Object Security.AccessControl.DirectorySecurity
        $taskInheritance=[Security.AccessControl.InheritanceFlags]'ContainerInherit,ObjectInherit'
    } else { $taskAcl=New-Object Security.AccessControl.FileSecurity }
    $taskAcl.SetAccessRuleProtection($true,$false)
    foreach ($taskPrincipal in @($taskUser,$taskSystem)) {
        $taskRule=New-Object Security.AccessControl.FileSystemAccessRule($taskPrincipal,
            [Security.AccessControl.FileSystemRights]::FullControl,$taskInheritance,
            [Security.AccessControl.PropagationFlags]::None,[Security.AccessControl.AccessControlType]::Allow)
        $taskAcl.AddAccessRule($taskRule)
    }
    $taskItem.SetAccessControl($taskAcl)
    if ($taskItem.PSIsContainer) { Get-ChildItem -LiteralPath $taskPath -Force | ForEach-Object {$taskQueue.Enqueue($_.FullName)} }
}
Write-Output 'Weather local permissions restricted to the current user and SYSTEM.'
