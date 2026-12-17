param([Parameter(Mandatory)][string]$Executable)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
$dataPath = Join-Path ([Environment]::GetFolderPath('ApplicationData')) 'PilotLight'
$historyPath = Join-Path $dataPath 'history.json'

function Find-Window($process, [scriptblock]$predicate) {
    $byProcess = [Windows.Automation.PropertyCondition]::new(
        [Windows.Automation.AutomationElement]::ProcessIdProperty, $process.Id)
    for ($i = 0; $i -lt 100; ++$i) {
        if ($process.HasExited) { throw "PilotLight exited before the expected window appeared." }
        foreach ($window in [Windows.Automation.AutomationElement]::RootElement.FindAll(
                [Windows.Automation.TreeScope]::Children, $byProcess)) {
            if (& $predicate $window) { return $window }
        }
        Start-Sleep -Milliseconds 100
    }
    throw 'Timed out waiting for the PilotLight window or history notice.'
}

function Test-Reopen([string]$fixture, [string]$expectedNotice, [bool]$preserveBytes) {
    [IO.File]::WriteAllText($historyPath, $fixture)
    $before = [Convert]::ToBase64String([IO.File]::ReadAllBytes($historyPath))
    $process = Start-Process -FilePath $Executable -PassThru
    try {
        $noticeText = [Windows.Automation.PropertyCondition]::new(
            [Windows.Automation.AutomationElement]::NameProperty, $expectedNotice)
        $notice = Find-Window $process {
            param($window)
            $null -ne $window.FindFirst([Windows.Automation.TreeScope]::Descendants, $noticeText)
        }
        $noticeHandle = $notice.Current.NativeWindowHandle
        $button = [Windows.Automation.PropertyCondition]::new(
            [Windows.Automation.AutomationElement]::ControlTypeProperty,
            [Windows.Automation.ControlType]::Button)
        for ($i = 0; $i -lt 50; ++$i) {
            $ok = $notice.FindFirst([Windows.Automation.TreeScope]::Descendants, $button)
            if ($null -ne $ok) { break }
            Start-Sleep -Milliseconds 100
        }
        if ($null -eq $ok) { throw 'The history notice had no OK button.' }
        $ok.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
        $main = Find-Window $process {
            param($window)
            $window.Current.Name -eq 'PilotLight' -and
                $window.Current.NativeWindowHandle -ne $noticeHandle -and $window.Current.IsEnabled
        }
        $main.GetCurrentPattern([Windows.Automation.WindowPattern]::Pattern).Close()
        if (!$process.WaitForExit(10000)) { throw 'PilotLight did not close normally.' }
        if ($preserveBytes) {
            if ([Convert]::ToBase64String([IO.File]::ReadAllBytes($historyPath)) -ne $before) {
                throw 'PilotLight modified the unreadable history.'
            }
        } else {
            $saved = Get-Content -LiteralPath $historyPath -Raw | ConvertFrom-Json
            if (@($saved).Count -ne 1 -or $saved.content -ne 'Smoke test message' -or
                @($saved.attachments).Count -ne 1 -or $saved.attachments.filename -ne 'notes.txt') {
                throw 'PilotLight did not preserve the reopened transcript and its attachment metadata.'
            }
        }
    } finally {
        if (!$process.HasExited) { Stop-Process -Id $process.Id }
        $process.Dispose()
    }
}

if ($env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or (Test-Path -LiteralPath $dataPath)) {
    throw 'Run this test only on a fresh CI runner without PilotLight data.'
}
New-Item -ItemType Directory -Path $dataPath | Out-Null
try {
    Test-Reopen '[{"role":"user","content":"Smoke test message","attachments":[{"filename":"notes.txt","mimeType":"text/plain","size":12}]}]' `
        'Files attached in this saved conversation were not retained. Reattach the files before asking follow-up questions.' $false
    Test-Reopen '[{"role":"user","content":"unfinished}]' `
        'The saved conversation could not be read. The file was left unchanged, and this session will not be saved over it. Clear chat history if you want to replace the saved file.' $true
    Write-Output 'PilotLight history notices and persistence verified.'
} finally {
    Remove-Item -LiteralPath $historyPath -ErrorAction SilentlyContinue
    [IO.Directory]::Delete($dataPath)
}
