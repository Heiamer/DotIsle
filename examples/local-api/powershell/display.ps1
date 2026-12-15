param(
    [string]$DataDir = (Join-Path $env:APPDATA "DotIsle\V3"),
    [string]$Id = "build",
    [string]$Title = "Build running",
    [string]$Detail = "Compiling 42%",
    [switch]$Delete,
    [switch]$Status
)

$ErrorActionPreference = "Stop"

$endpointPath = Join-Path $DataDir "api-endpoint.json"
$api = Get-Content -LiteralPath $endpointPath -Raw -Encoding UTF8 | ConvertFrom-Json
$headers = @{ Authorization = "Bearer $($api.token)" }
$root = $api.baseUrl.TrimEnd("/")

function Invoke-LocalApi {
    param(
        [Parameter(Mandatory = $true)][string]$Method,
        [Parameter(Mandatory = $true)][string]$Path,
        [string]$Body = ""
    )
    try {
        if ($Body -ne "") {
            $bytes = [Text.Encoding]::UTF8.GetBytes($Body)
            return Invoke-RestMethod -Method $Method -Uri ($root + $Path) -Headers $headers -ContentType "application/json; charset=utf-8" -Body $bytes
        }
        return Invoke-RestMethod -Method $Method -Uri ($root + $Path) -Headers $headers
    } catch {
        $response = $_.Exception.Response
        if ($null -ne $response) {
            $reader = New-Object System.IO.StreamReader($response.GetResponseStream(), [Text.Encoding]::UTF8)
            $text = $reader.ReadToEnd()
            $reader.Close()
            Write-Error ("HTTP {0}: {1}" -f [int]$response.StatusCode, $text)
        }
        throw
    }
}

if ($Status) {
    Invoke-LocalApi -Method Get -Path "/api/v1/status" | ConvertTo-Json -Depth 8
} elseif ($Delete) {
    $encoded = [Uri]::EscapeDataString($Id)
    Invoke-LocalApi -Method Delete -Path ("/api/v1/display/" + $encoded) | ConvertTo-Json -Depth 8
} else {
    $payload = @{ id = $Id; title = $Title; detail = $Detail } | ConvertTo-Json -Compress
    Invoke-LocalApi -Method Post -Path "/api/v1/display" -Body $payload | ConvertTo-Json -Depth 8
}
