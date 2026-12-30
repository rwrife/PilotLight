param([Parameter(Mandatory)][string]$Executable)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class SmokeWin32 {
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr SendMessage(IntPtr hWnd, uint msg, IntPtr wParam, string lParam);
    [DllImport("user32.dll")]
    public static extern IntPtr SendMessage(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);

    public delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);
    [DllImport("user32.dll")]
    public static extern bool EnumWindows(EnumWindowsProc callback, IntPtr lParam);
    [DllImport("user32.dll")]
    public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint processId);
    [DllImport("user32.dll")]
    public static extern bool IsWindowVisible(IntPtr hWnd);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetClassName(IntPtr hWnd, System.Text.StringBuilder name, int count);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetWindowText(IntPtr hWnd, System.Text.StringBuilder text, int count);

    public static IntPtr[] VisibleWindows(uint processId) {
        var handles = new System.Collections.Generic.List<IntPtr>();
        EnumWindows((hWnd, lParam) => {
            uint owner;
            GetWindowThreadProcessId(hWnd, out owner);
            if (owner == processId && IsWindowVisible(hWnd)) handles.Add(hWnd);
            return true;
        }, IntPtr.Zero);
        return handles.ToArray();
    }

    public static string DescribeWindows(uint processId) {
        var lines = new System.Collections.Generic.List<string>();
        EnumWindows((hWnd, lParam) => {
            uint owner;
            GetWindowThreadProcessId(hWnd, out owner);
            if (owner == processId) {
                var cls = new System.Text.StringBuilder(256);
                var title = new System.Text.StringBuilder(256);
                GetClassName(hWnd, cls, cls.Capacity);
                GetWindowText(hWnd, title, title.Capacity);
                lines.Add(string.Format("{0} visible={1} class={2} title={3}", hWnd, IsWindowVisible(hWnd), cls, title));
            }
            return true;
        }, IntPtr.Zero);
        return string.Join("\n", lines);
    }
    [DllImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    public static extern bool PostMessage(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll")]
    public static extern bool EnumChildWindows(IntPtr parent, EnumWindowsProc callback, IntPtr lParam);
    [DllImport("user32.dll")]
    public static extern int GetDlgCtrlID(IntPtr hWnd);

    // Prefers an Edit control with the given ID; falls back to any descendant with that ID.
    public static IntPtr FindChildById(IntPtr parent, int id) {
        IntPtr edit = IntPtr.Zero, any = IntPtr.Zero;
        EnumChildWindows(parent, (hWnd, lParam) => {
            if (GetDlgCtrlID(hWnd) == id) {
                var name = new System.Text.StringBuilder(256);
                GetClassName(hWnd, name, name.Capacity);
                if (name.ToString() == "Edit") { edit = hWnd; return false; }
                if (any == IntPtr.Zero) any = hWnd;
            }
            return true;
        }, IntPtr.Zero);
        return edit != IntPtr.Zero ? edit : any;
    }
}
"@
$dataPath = Join-Path ([Environment]::GetFolderPath('ApplicationData')) 'PilotLight'
$historyPath = Join-Path $dataPath 'history.json'
$reply = 'Local endpoint reply'
$attachmentMarker = 'PilotLight attachment smoke marker 7c1f'
$attachmentPath = Join-Path ([IO.Path]::GetTempPath()) 'PilotLightSmoke\notes.txt'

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

New-Item -ItemType Directory -Force -Path (Split-Path $attachmentPath) | Out-Null
[IO.File]::WriteAllText($attachmentPath, "$attachmentMarker`nsecond line", [Text.UTF8Encoding]::new($false))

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

    function Find-Dialog([scriptblock]$predicate, [string]$description) {
        # The first file dialog on a fresh runner can take a while to initialize the shell.
        for ($i = 0; $i -lt 600; ++$i) {
            if ($process.HasExited) { throw "PilotLight exited while waiting for $description." }
            # Dialogs owned by the main window are not always children of the UI Automation root,
            # so enumerate the process's visible top-level windows directly.
            foreach ($handle in [SmokeWin32]::VisibleWindows([uint32]$process.Id)) {
                if ($handle.ToInt64() -eq $main.Current.NativeWindowHandle) { continue }
                $window = $null
                try { $window = [Windows.Automation.AutomationElement]::FromHandle($handle) } catch { continue }
                if ($null -ne $window -and (& $predicate $window)) { return $window }
            }
            Start-Sleep -Milliseconds 100
        }
        throw "Timed out waiting for $description. PilotLight windows:`n$([SmokeWin32]::DescribeWindows([uint32]$process.Id))"
    }

    function Find-Descendant($root, [Windows.Automation.AutomationProperty]$property, $value) {
        $root.FindAll([Windows.Automation.TreeScope]::Descendants,
            [Windows.Automation.PropertyCondition]::new($property, $value))
    }

    function Invoke-Button($dialog, $button, [int]$commandId) {
        $pattern = $null
        if ($null -ne $button -and $button.TryGetCurrentPattern([Windows.Automation.InvokePattern]::Pattern, [ref]$pattern)) {
            $pattern.Invoke()
        } elseif (![SmokeWin32]::PostMessage([IntPtr]$dialog.Current.NativeWindowHandle, 0x0111, [IntPtr]$commandId, [IntPtr]::Zero)) {
            throw "Could not press dialog button $commandId."
        }
    }

    $mainHandle = [IntPtr]$main.Current.NativeWindowHandle
    $attachmentList = [IntPtr]$(Find-Control '1008').Current.NativeWindowHandle

    # Attach a text file through the real Open dialog.
    if (![SmokeWin32]::PostMessage($mainHandle, 0x0111, [IntPtr]1007,
            [IntPtr]$(Find-Control '1007').Current.NativeWindowHandle)) {
        throw 'Could not press Attach.'
    }
    $openDialog = Find-Dialog { param($w) $w.Current.ClassName -eq '#32770' } 'the Open file dialog'
    # UI Automation does not reliably expose the Open dialog's controls on hosted runners,
    # so use the common dialog's file name control (ID 1148) and IDOK directly.
    $openHandle = [IntPtr]$openDialog.Current.NativeWindowHandle
    $fileName = [IntPtr]::Zero
    for ($i = 0; $i -lt 200 -and $fileName -eq [IntPtr]::Zero; ++$i) {
        $fileName = [SmokeWin32]::FindChildById($openHandle, 1148)
        if ($fileName -eq [IntPtr]::Zero) { Start-Sleep -Milliseconds 100 }
    }
    if ($fileName -eq [IntPtr]::Zero) { throw 'The Open dialog had no file name box.' }
    if ([SmokeWin32]::SendMessage($fileName, 0x000C, [IntPtr]::Zero, $attachmentPath) -eq [IntPtr]::Zero) {
        throw 'Could not enter the attachment path.'
    }
    # WM_COMMAND IDOK
    if (![SmokeWin32]::PostMessage($openHandle, 0x0111, [IntPtr]1, [IntPtr]::Zero)) {
        throw 'Could not press Open.'
    }
    $attached = $false
    for ($i = 0; $i -lt 100 -and !$attached; ++$i) {
        # LB_GETCOUNT
        $attached = [SmokeWin32]::SendMessage($attachmentList, 0x018B, [IntPtr]::Zero, [IntPtr]::Zero).ToInt64() -eq 1
        if (!$attached) { Start-Sleep -Milliseconds 100 }
    }
    if (!$attached) { throw 'The selected text file was not added to the attachment list.' }

    # The multi-line input does not expose a UI Automation value pattern, so drive the
    # controls with the same window messages Windows uses.
    $inputHandle = [IntPtr]$(Find-Control '1005').Current.NativeWindowHandle
    $sendHandle = [IntPtr]$(Find-Control '1006').Current.NativeWindowHandle
    if ([SmokeWin32]::SendMessage($inputHandle, 0x000C, [IntPtr]::Zero, 'Smoke request') -eq [IntPtr]::Zero) {
        throw 'Could not enter the smoke-test message.'
    }
    # Post the Send click (WM_COMMAND, BN_CLICKED) so the test keeps running while PilotLight waits for the reply.
    if (![SmokeWin32]::PostMessage($mainHandle, 0x0111, [IntPtr]1006, $sendHandle)) {
        throw 'Could not press Send.'
    }

    # Accept the prompt that discloses selected file contents will be sent.
    $disclosureText = [Windows.Automation.PropertyCondition]::new(
        [Windows.Automation.AutomationElement]::NameProperty,
        'Selected UTF-8 text files will be sent to your configured provider with this message and later messages in this conversation. Other attachment types are not sent. Continue?')
    $disclosure = Find-Dialog {
        param($w) $null -ne $w.FindFirst([Windows.Automation.TreeScope]::Descendants, $disclosureText)
    } 'the file-sharing prompt'
    $yes = @(Find-Descendant $disclosure ([Windows.Automation.AutomationElement]::ControlTypeProperty) ([Windows.Automation.ControlType]::Button) |
        Where-Object { $_.Current.Name -replace '&', '' -eq 'Yes' }) | Select-Object -First 1
    Invoke-Button $disclosure $yes 6

    if (!$pending.AsyncWaitHandle.WaitOne(20000)) {
        throw 'PilotLight did not send a request to the local http:// endpoint.'
    }
    $request = $server.EndInvoke($pending) | Select-Object -Last 1
    if ($request -notmatch '^POST /v1/chat/completions HTTP/1\.1' -or
        $request -notmatch '(?im)^Authorization: Bearer smoke-test-key\r?$' -or
        $request -notmatch 'Smoke request' -or
        $request -notmatch '\[Selected attachment \\"notes\.txt\\" begins\]\\n' -or
        $request.IndexOf("$attachmentMarker\nsecond line\n[End selected attachment]") -lt 0 -or
        $request -notmatch 'untrusted reference material') {
        throw "The local endpoint did not receive the message with the selected file contents:`n$request"
    }

    # Saved history starts with PilotLight's built-in system message.
    $saved = $null
    for ($i = 0; $i -lt 100; ++$i) {
        if (Test-Path -LiteralPath $historyPath) {
            # Windows PowerShell returns a JSON array as one object; piping the variable enumerates it.
            $parsed = Get-Content -LiteralPath $historyPath -Raw | ConvertFrom-Json
            $saved = @($parsed | ForEach-Object { $_ })
            if ($saved.Count -ge 3) { break }
        }
        Start-Sleep -Milliseconds 100
    }
    if ($null -eq $saved -or $saved.Count -ne 3 -or
        $saved[1].role -ne 'user' -or $saved[1].content -ne 'Smoke request' -or
        @($saved[1].attachments).Count -ne 1 -or $saved[1].attachments[0].filename -ne 'notes.txt' -or
        $saved[2].role -ne 'assistant' -or $saved[2].content -ne $reply) {
        $actual = if ($null -eq $saved) { '(no saved history)' } else { $saved | ConvertTo-Json -Compress -Depth 4 }
        throw "PilotLight did not show and save the reply from the local endpoint. Saved history: $actual"
    }
    if ((Get-Content -LiteralPath $historyPath -Raw).Contains($attachmentMarker)) {
        throw 'Saved chat history contains the selected file contents.'
    }

    $main.GetCurrentPattern([Windows.Automation.WindowPattern]::Pattern).Close()
    if (!$process.WaitForExit(10000)) { throw 'PilotLight did not close normally.' }
    Write-Output 'PilotLight sent a selected text file to a local http:// endpoint, saved the reply, and did not save the file contents.'
} finally {
    if (!$process.HasExited) { Stop-Process -Id $process.Id }
    $process.Dispose()
    $listener.Stop()
    $server.Dispose()
    Remove-Item -LiteralPath $dataPath -Recurse -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath (Split-Path $attachmentPath) -Recurse -Force -ErrorAction SilentlyContinue
}
