# The key is entered interactively, never as a command argument or in history.
param([switch]$Replace)
$ErrorActionPreference = 'Stop'
$taskRoot = Join-Path $env:LOCALAPPDATA 'HomeClimateWeather'
if (-not (Test-Path -LiteralPath (Join-Path $taskRoot 'config.json'))) {
    throw 'Prepare the local weather config first.'
}
& (Join-Path $PSScriptRoot 'secure-local.ps1') -Root $taskRoot
$taskKeyFile = Join-Path $taskRoot 'kma-service-key.txt'
if ((Test-Path -LiteralPath $taskKeyFile) -and -not $Replace) { throw 'Existing key preserved. Use -Replace to replace it with a local backup.' }
$taskSecret = Read-Host '포털의 일반 인증키 값만 붙여넣으세요 (Ctrl+Shift+V). 화면에 표시되지 않습니다' -AsSecureString
$taskPointer = [IntPtr]::Zero
try {
    $taskPointer = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($taskSecret)
    $taskText = [Runtime.InteropServices.Marshal]::PtrToStringBSTR($taskPointer).Trim()
    if (-not $taskText) { throw '입력된 키가 없습니다. 일반 인증키 값을 붙여넣으세요.' }
    if ($taskText -match '://' -or $taskText -match '^(serviceKey|ServiceKey)=') {
        throw 'URL이나 serviceKey=를 제외하고 일반 인증키 값만 붙여넣으세요.'
    }
    if ($taskText -match '%[0-9a-fA-F]{2}') {
        # Decode percent escapes once; literal + must remain a plus, not a space.
        $taskText = [Uri]::UnescapeDataString($taskText)
        Write-Output 'URL 인코딩된 인증키를 한 번 해제했습니다. 실제 키는 출력하지 않습니다.'
    }
    if ($taskText -match '[\x00-\x1F\x7F-\x9F]') {
        throw '제어문자가 입력되었습니다. Ctrl+Shift+V 또는 터미널의 마우스 오른쪽 클릭으로 인증키를 붙여넣으세요.'
    }
    if ($taskText -match '%') { throw '인증키에 이중 인코딩 또는 잘못된 % 표기가 있습니다. 포털의 Decoding 값을 복사하세요.' }
    if ($taskText -match '\s') { throw '인증키 내부에 공백 또는 줄바꿈이 있습니다. 키 값 전체를 한 번에 복사해 붙여넣으세요.' }
    if ($taskText -match '["'']') { throw '인증키에 따옴표가 있습니다. 따옴표를 제외한 키 값만 붙여넣으세요.' }
    $taskEncoding = New-Object Text.UTF8Encoding($false)
    $taskTemporary = Join-Path $taskRoot ('key-input-' + [guid]::NewGuid().ToString('N') + '.tmp')
    try {
        [IO.File]::WriteAllText($taskTemporary, $taskText, $taskEncoding)
        if (Test-Path -LiteralPath $taskKeyFile) {
            $taskPrevious = Join-Path $taskRoot ('kma-service-key.before-replace-' + [guid]::NewGuid().ToString('N') + '.txt')
            [IO.File]::Replace($taskTemporary, $taskKeyFile, $taskPrevious)
        } else {
            [IO.File]::Move($taskTemporary, $taskKeyFile)
        }
    } finally {
        if (Test-Path -LiteralPath $taskTemporary) { Remove-Item -LiteralPath $taskTemporary -Force }
    }
    & (Join-Path $PSScriptRoot 'secure-local.ps1') -Root $taskRoot
    Write-Output '인증키를 로컬 전용 파일에 저장했습니다. 키 내용은 공유하지 마세요.'
} finally {
    if ($taskPointer -ne [IntPtr]::Zero) { [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($taskPointer) }
    $taskText = $null
    if ($taskSecret) { $taskSecret.Dispose() }
}
