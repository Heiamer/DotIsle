param(
    [string]$DataDir = (Join-Path $env:APPDATA "DotIsle\V3"),
    [string]$Event = "",
    [int]$Count = 0
)

$ErrorActionPreference = "Stop"

$endpointPath = Join-Path $DataDir "api-endpoint.json"
$api = Get-Content -LiteralPath $endpointPath -Raw -Encoding UTF8 | ConvertFrom-Json
$wsUri = [Uri]($api.baseUrl.Replace("http://", "ws://") + "/api/v1/ws")

# ClientWebSocket does not send an Origin header by default, which DotIsle requires.
$ws = New-Object System.Net.WebSockets.ClientWebSocket
$ws.Options.SetRequestHeader("Authorization", "Bearer $($api.token)")
$ct = [System.Threading.CancellationToken]::None
[void]$ws.ConnectAsync($wsUri, $ct).GetAwaiter().GetResult()

$buffer = New-Object byte[] 16384
$segment = [System.ArraySegment[byte]]::new($buffer)
$shown = 0

try {
    while ($true) {
        $stream = New-Object System.IO.MemoryStream
        do {
            $result = $ws.ReceiveAsync($segment, $ct).GetAwaiter().GetResult()
            if ($result.MessageType -eq [System.Net.WebSockets.WebSocketMessageType]::Close) {
                return
            }
            $stream.Write($buffer, 0, $result.Count)
        } while (-not $result.EndOfMessage)

        $text = [Text.Encoding]::UTF8.GetString($stream.ToArray())
        $stream.Dispose()
        if ($Event -ne "") {
            # Avoid ConvertFrom-Json: Windows PowerShell 5.1 rejects state keys
            # that differ only by case (for example memoryTotalGiB/memoryTotalGib).
            $helloMatch = [regex]::Match($text, '"type"\s*:\s*"hello"')
            $eventMatch = [regex]::Match($text, '"event"\s*:\s*"([^"]+)"')
            if (-not $helloMatch.Success -and (-not $eventMatch.Success -or $eventMatch.Groups[1].Value -ne $Event)) {
                continue
            }
        }
        Write-Output $text
        $shown++
        if ($Count -gt 0 -and $shown -ge $Count) {
            break
        }
    }
} finally {
    if ($ws.State -eq [System.Net.WebSockets.WebSocketState]::Open) {
        try {
            [void]$ws.CloseAsync([System.Net.WebSockets.WebSocketCloseStatus]::NormalClosure, "bye", $ct).GetAwaiter().GetResult()
        } catch {
            $ws.Abort()
        }
    }
    $ws.Dispose()
}
