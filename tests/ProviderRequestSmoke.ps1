param([Parameter(Mandatory)][string]$Executable)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
$dataPath = Join-Path ([Environment]::GetFolderPath('ApplicationData')) 'PilotLight'
$historyPath = Join-Path $dataPath 'history.json'
$reply = 'Local endpoint reply'

if ($env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or (Test-Path -LiteralPath $dataPath)) {
    throw 'Run this test only on a fresh CI runner without PilotLight data.'
}

# A one-request HTTP server on the loopback address stands in for the provider.
$listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
$listener.Start()
$port = $listener.LocalEndpoint.Port
$server = [PowerShell]::Create().AddScript({
    param($listener, $reply)
    $client = $listener.AcceptTcpClient()
    try {
        $client.ReceiveTimeout = 10000
        $stream = $client.GetStream()
        $bytes = [Collections.Generic.List[byte]]::new()
        $buffer = New-Object byte[] 4096
        $headerEnd = -1
        $contentLength = 0
        while ($true) {
            $read = $stream.Read($buffer, 0, $buffer.Length)
            if ($read -le 0) { break }
            $bytes.AddRange([byte[]]$buffer[0..($read - 1)])
            $text = [Text.Encoding]::UTF8.GetString($bytes.ToArray())
            if ($headerEnd -lt 0) {
                $headerEnd = $text.IndexOf("`r`n`r`n")
                if ($headerEnd -ge 0 -and $text -match '(?im)^Content-Length:\s*(\d+)') {
                    $contentLength = [int]$Matches[1]
                }
            }
            if ($headerEnd -ge 0 -and
                $bytes.Count -ge [Text.Encoding]::UTF8.GetByteCount($text.Substring(0, $headerEnd + 4)) + $contentLength) {
                break
            }
        }
        $body = [Text.Encoding]::UTF8.GetBytes(
            '{"choices":[{"message":{"role":"assistant","content":"' + $reply + '"}}]}')
        $header = [Text.Encoding]::ASCII.GetBytes(
            "HTTP/1.1 200 OK`r`nContent-Type: application/json`r`nContent-Length: $($body.Length)`r`nConnection: close`r`n`r`n")
        $stream.Write($header, 0, $header.Length)
        $stream.Write($body, 0, $body.Length)
        $stream.Flush()
        [Text.Encoding]::UTF8.GetString($bytes.ToArray())
    } finally {
        $client.Close()
    }
}).AddArgument($listener).AddArgument($reply)
$pending = $server.BeginInvoke()

$env:PILOTLIGHT_OPENAI_ENDPOINT = "http://127.0.0.1:$port/v1/chat/completions"
$env:PILOTLIGHT_OPENAI_API_KEY = 'smoke-test-key'
$process = Start-Process -FilePath $Executable -PassThru
try {
    $byProcess = [Windows.Automation.PropertyCondition]::new(
        [Windows.Automation.AutomationElement]::ProcessIdProperty, $process.Id)
    $main = $null
    for ($i = 0; $i -lt 100 -and $null -eq $main; ++$i) {
        if ($process.HasExited) { throw 'PilotLight exited before its window appeared.' }
        foreach ($window in [Windows.Automation.AutomationElement]::RootElement.FindAll(
                [Windows.Automation.TreeScope]::Children, $byProcess)) {
            if ($window.Current.Name -eq 'PilotLight' -and $window.Current.IsEnabled) { $main = $window }
        }
        if ($null -eq $main) { Start-Sleep -Milliseconds 100 }
    }
    if ($null -eq $main) { throw 'Timed out waiting for the PilotLight window.' }

    function Find-Control([string]$automationId) {
        $control = $main.FindFirst([Windows.Automation.TreeScope]::Descendants,
            [Windows.Automation.PropertyCondition]::new(
                [Windows.Automation.AutomationElement]::AutomationIdProperty, $automationId))
        if ($null -eq $control) { throw "PilotLight control $automationId was not found." }
        $control
    }

    (Find-Control '1005').GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern).SetValue('Smoke request')
    (Find-Control '1006').GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()

    if (!$pending.AsyncWaitHandle.WaitOne(20000)) {
        throw 'PilotLight did not send a request to the local http:// endpoint.'
    }
    $request = $server.EndInvoke($pending) | Select-Object -Last 1
    if ($request -notmatch '^POST /v1/chat/completions HTTP/1\.1' -or
        $request -notmatch '(?im)^Authorization: Bearer smoke-test-key\r?$' -or
        $request -notmatch 'Smoke request') {
        throw "The local endpoint received an unexpected request:`n$request"
    }

    $saved = $null
    for ($i = 0; $i -lt 100; ++$i) {
        if (Test-Path -LiteralPath $historyPath) {
            $saved = @(Get-Content -LiteralPath $historyPath -Raw | ConvertFrom-Json)
            if ($saved.Count -eq 2) { break }
        }
        Start-Sleep -Milliseconds 100
    }
    if ($null -eq $saved -or $saved.Count -ne 2 -or $saved[1].role -ne 'assistant' -or $saved[1].content -ne $reply) {
        throw 'PilotLight did not show and save the reply from the local endpoint.'
    }

    $main.GetCurrentPattern([Windows.Automation.WindowPattern]::Pattern).Close()
    if (!$process.WaitForExit(10000)) { throw 'PilotLight did not close normally.' }
    Write-Output 'PilotLight sent a request to a local http:// endpoint and saved its reply.'
} finally {
    if (!$process.HasExited) { Stop-Process -Id $process.Id }
    $process.Dispose()
    $listener.Stop()
    $server.Dispose()
    Remove-Item -LiteralPath $dataPath -Recurse -Force -ErrorAction SilentlyContinue
}
