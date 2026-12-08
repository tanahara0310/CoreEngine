#Requires -Version 7.0
<#
.SYNOPSIS
    Client for the CoreEngine editor remote control port.

.DESCRIPTION
    Dot-source this file, then:

        $e = Connect-CoreEngine -Project C:\CoreEngine\Projects\EngineTests
        Invoke-CoreEngine $e scene.open @{ name = 'TestScene' }
        Invoke-CoreEngine $e play
        Invoke-CoreEngine $e wait.frames @{ count = 300 }
        Invoke-CoreEngine $e cvar.set @{ name = 'r.Exposure'; value = 1.5 }
        Invoke-CoreEngine $e quit
        Disconnect-CoreEngine $e

    Each message is "Content-Length: N" + CRLF CRLF + N bytes of UTF-8 JSON.
    Invoke-CoreEngine returns the response body and throws when success is false.
    Log events (after log.subscribe) are kept in $e.Logs and appended to -LogFile.
#>

Set-StrictMode -Version Latest

function Connect-CoreEngine {
    [CmdletBinding()]
    param(
        # Project folder. Reads <Project>/Intermediate/RemoteControl.json to find the port.
        [string]$Project,
        # Port to use instead of the connection file.
        [int]$Port = 0,
        # Appends received log events to this file.
        [string]$LogFile,
        # How long to wait for the editor to start listening.
        [int]$ConnectTimeoutSec = 60
    )

    if ($Port -eq 0 -and -not $Project) {
        throw 'Pass -Project <folder> or -Port <number>.'
    }

    $deadline = (Get-Date).AddSeconds($ConnectTimeoutSec)
    $lastError = $null
    while ($true) {
        $target = $Port
        if ($target -eq 0) {
            $infoPath = Join-Path $Project 'Intermediate/RemoteControl.json'
            if (Test-Path -LiteralPath $infoPath) {
                try {
                    $info = Get-Content -LiteralPath $infoPath -Raw -Encoding utf8 | ConvertFrom-Json
                    $target = [int]$info.port
                } catch {
                    $lastError = $_
                }
            } else {
                $lastError = "Not found: $infoPath (is the editor open with this project?)"
            }
        }

        if ($target -ne 0) {
            $client = [System.Net.Sockets.TcpClient]::new()
            try {
                $client.NoDelay = $true
                $client.Connect('127.0.0.1', $target)
                $session = [pscustomobject]@{
                    Client  = $client
                    Stream  = $client.GetStream()
                    Port    = $target
                    Seq     = 0
                    Pending    = [byte[]]::new(0)
                    ReadBuffer = [byte[]]::new(65536)
                    ReadTask   = $null
                    LogFile = $LogFile
                    Logs    = [System.Collections.Generic.List[object]]::new()
                    Info    = $null
                }
                $session.Info = Invoke-CoreEngine $session hello -TimeoutSec 30
                return $session
            } catch {
                $client.Dispose()
                if ("$_" -like 'The editor is busy*') {
                    throw
                }
                $lastError = $_
            }
        }

        if ((Get-Date) -gt $deadline) {
            throw "Could not connect to the editor: $lastError"
        }
        Start-Sleep -Milliseconds 250
    }
}

function Disconnect-CoreEngine {
    [CmdletBinding()]
    param([Parameter(Mandatory, Position = 0)] $Session)
    if ($Session.Client) {
        $Session.Client.Dispose()
    }
}

function Invoke-CoreEngine {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory, Position = 0)] $Session,
        [Parameter(Mandatory, Position = 1)] [string]$Command,
        [Parameter(Position = 2)] [System.Collections.IDictionary]$Arguments = @{},
        # How long to wait for the response (wait.* commands have their own timeoutSec as well).
        [int]$TimeoutSec = 600
    )

    $Session.Seq++
    $seq = $Session.Seq
    $request = [ordered]@{ seq = $seq; type = 'request'; command = $Command; arguments = $Arguments }
    Send-CoreEngineMessage $Session ($request | ConvertTo-Json -Depth 32 -Compress)

    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while ($true) {
        $message = Read-CoreEngineMessage $Session $deadline
        if ($message.type -eq 'event') {
            Write-CoreEngineEvent $Session $message
            continue
        }
        if ($message.type -eq 'response' -and $message.request_seq -eq $seq) {
            if (-not $message.success) {
                throw "${Command}: $($message.message)"
            }
            return $message.body
        }
    }
}

function Receive-CoreEngineEvents {
    <#
    .SYNOPSIS
        Reads events (logs) for a while without sending a command.
    #>
    [CmdletBinding()]
    param(
        [Parameter(Mandatory, Position = 0)] $Session,
        [double]$Seconds = 1
    )
    $deadline = (Get-Date).AddSeconds($Seconds)
    while ((Get-Date) -lt $deadline) {
        try {
            $message = Read-CoreEngineMessage $Session $deadline
        } catch [System.TimeoutException] {
            return
        }
        if ($message.type -eq 'event') {
            Write-CoreEngineEvent $Session $message
        }
    }
}

function Send-CoreEngineMessage($Session, [string]$Json) {
    $body = [System.Text.Encoding]::UTF8.GetBytes($Json)
    $header = [System.Text.Encoding]::ASCII.GetBytes("Content-Length: $($body.Length)`r`n`r`n")
    $Session.Stream.Write($header, 0, $header.Length)
    $Session.Stream.Write($body, 0, $body.Length)
    $Session.Stream.Flush()
}

function Read-CoreEngineMessage($Session, [datetime]$Deadline) {
    while ($true) {
        $message = Get-CoreEngineBufferedMessage $Session
        if ($null -ne $message) {
            return $message
        }

        $remaining = ($Deadline - (Get-Date)).TotalMilliseconds
        if ($remaining -le 0) {
            throw [System.TimeoutException]::new('Timed out waiting for the editor.')
        }
        # A read left pending by a timeout is kept and awaited again, so no bytes are lost.
        if ($null -eq $Session.ReadTask) {
            $Session.ReadTask = $Session.Stream.ReadAsync($Session.ReadBuffer, 0, $Session.ReadBuffer.Length)
        }
        if (-not $Session.ReadTask.Wait([int][Math]::Min($remaining, [int]::MaxValue))) {
            throw [System.TimeoutException]::new('Timed out waiting for the editor.')
        }
        $count = $Session.ReadTask.Result
        $Session.ReadTask = $null
        if ($count -le 0) {
            throw 'The editor closed the connection.'
        }
        $Session.Pending = [byte[]]($Session.Pending + $Session.ReadBuffer[0..($count - 1)])
    }
}

function Get-CoreEngineBufferedMessage($Session) {
    $bytes = $Session.Pending
    if ($bytes.Length -eq 0) {
        return $null
    }
    # Latin1 maps each byte to one char, so string indexes equal byte indexes.
    $text = [System.Text.Encoding]::Latin1.GetString($bytes)
    $separator = $text.IndexOf("`r`n`r`n")
    if ($separator -lt 0) {
        return $null
    }
    $header = $text.Substring(0, $separator)
    if ($header -notmatch '(?im)^\s*Content-Length\s*:\s*(\d+)\s*$') {
        throw "Bad header from the editor: $header"
    }
    $length = [int]$Matches[1]
    $start = $separator + 4
    if ($bytes.Length - $start -lt $length) {
        return $null
    }
    $json = [System.Text.Encoding]::UTF8.GetString($bytes, $start, $length)
    $rest = $bytes.Length - $start - $length
    if ($rest -gt 0) {
        $Session.Pending = [byte[]]$bytes[($start + $length)..($bytes.Length - 1)]
    } else {
        $Session.Pending = [byte[]]::new(0)
    }
    return $json | ConvertFrom-Json -Depth 64
}

function Write-CoreEngineEvent($Session, $Message) {
    switch ($Message.event) {
        'log' {
            $body = $Message.body
            $line = '{0} [{1}] [{2}] {3}' -f $body.time, $body.level, $body.category, $body.text
            $Session.Logs.Add($body)
            if ($Session.LogFile) {
                Add-Content -LiteralPath $Session.LogFile -Value $line -Encoding utf8
            } else {
                Write-Host $line
            }
        }
        'busy' {
            throw "The editor is busy: $($Message.body.message)"
        }
        default {
            Write-Verbose ("event {0}: {1}" -f $Message.event, ($Message.body | ConvertTo-Json -Compress -Depth 8))
        }
    }
}
