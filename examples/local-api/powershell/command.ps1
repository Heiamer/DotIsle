param(
    [Parameter(Mandatory = $true, Position = 0)][string]$Command,
    [Parameter(Position = 1)][string]$Value = "{}",
    [string]$DataDir = (Join-Path $env:APPDATA "DotIsle\V3")
)

$ErrorActionPreference = "Stop"

$endpointPath = Join-Path $DataDir "api-endpoint.json"
$api = Get-Content -LiteralPath $endpointPath -Raw -Encoding UTF8 | ConvertFrom-Json
$headers = @{ Authorization = "Bearer $($api.token)" }
$root = $api.baseUrl.TrimEnd("/")
$path = "/api/v1/commands/" + [Uri]::EscapeDataString($Command)
$bytes = [Text.Encoding]::UTF8.GetBytes($Value)

try {
    Invoke-RestMethod -Method Post -Uri ($root + $path) -Headers $headers -ContentType "application/json; charset=utf-8" -Body $bytes | ConvertTo-Json -Depth 12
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
