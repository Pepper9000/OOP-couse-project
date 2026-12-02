$port = 18082
$tempDataFile = "backend/data/test_size_wardrobe.csv"
$baseUrl = "http://127.0.0.1:$port"

Get-ChildItem "backend/data/test_size_wardrobe*" | Remove-Item -Recurse -Force -ErrorAction SilentlyContinue

$proc = Start-Process -FilePath "backend/smart_wardrobe_server.exe" -ArgumentList "$port", "$tempDataFile" -PassThru -NoNewWindow
Start-Sleep -Milliseconds 800

try {
    # 1. Test 4.5 MB image binary (valid under 5 MB binary limit, base64 encodes to ~6.0 MB)
    Write-Host "1. Testing 4.5 MB valid PNG binary (encodes to ~6.0 MB base64)..."
    $header = [byte[]]@(0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A)
    $chunk = New-Object byte[] (4.5 * 1024 * 1024 - 8)
    $bigPngBytes = [byte[]]($header + $chunk)
    $b64Big = [Convert]::ToBase64String($bigPngBytes)
    Write-Host "   Base64 payload size: $([math]::Round($b64Big.Length / 1MB, 2)) MB"

    $body = @{ data = "data:image/png;base64,$b64Big" } | ConvertTo-Json
    $res = Invoke-RestMethod -Uri "$baseUrl/api/clothes/1/image" -Method Post -Body $body -ContentType "application/json"
    if (-not $res.imagePath) { throw "Upload failed" }
    Write-Host "   SUCCESS: Upload of 4.5 MB image (~6.0 MB base64) succeeded without 413, imagePath: $($res.imagePath)"

    # 2. Test image binary > 5 MB (5.5 MB PNG) -> validator must reject with 400
    Write-Host "2. Testing 5.5 MB binary image (exceeds 5 MB image validator limit)..."
    $oversizedBytes = [byte[]]($header + (New-Object byte[] (5.5 * 1024 * 1024 - 8)))
    $b64Over = [Convert]::ToBase64String($oversizedBytes)
    $bodyOver = @{ data = "data:image/png;base64,$b64Over" } | ConvertTo-Json
    $rejected400 = $false
    $err400 = ""
    try {
        Invoke-WebRequest -Uri "$baseUrl/api/clothes/1/image" -Method Post -Body $bodyOver -ContentType "application/json"
    } catch {
        if ($_.Exception.Response.StatusCode.value__ -eq 400) {
            $rejected400 = $true
            $err400 = if ($_.ErrorDetails) { $_.ErrorDetails.Message } else { "" }
        }
    }
    if (-not $rejected400 -or $err400 -notmatch "5 MB") {
        throw "Expected 400 rejection for 5.5 MB image, got: $err400"
    }
    Write-Host "   SUCCESS: 5.5 MB image correctly rejected by validator with 400: $err400"

    # 3. Test Content-Length > 10 MB -> server must reject immediately with 413 Payload Too Large
    Write-Host "3. Testing request body > 10 MB (Content-Length: 11,534,336 bytes)..."
    $client = New-Object System.Net.Sockets.TcpClient
    $client.Connect("127.0.0.1", $port)
    $stream = $client.GetStream()
    $stream.WriteTimeout = 5000
    $stream.ReadTimeout = 5000
    $rawHeaders = "POST /api/clothes/1/image HTTP/1.1`r`nHost: 127.0.0.1:$port`r`nContent-Length: 11534336`r`nContent-Type: application/json`r`n`r`n"
    $hdrBytes = [System.Text.Encoding]::ASCII.GetBytes($rawHeaders)
    $stream.Write($hdrBytes, 0, $hdrBytes.Length)
    $respBuf = New-Object byte[] 4096
    $readLen = $stream.Read($respBuf, 0, $respBuf.Length)
    $respText = [System.Text.Encoding]::ASCII.GetString($respBuf, 0, $readLen)
    $client.Close()
    
    if ($respText -notmatch "413 Payload Too Large") {
        throw "Expected 413 Payload Too Large, received: $respText"
    }
    Write-Host "   SUCCESS: Server returned 413 Payload Too Large for >10 MB body."
    Write-Host "   Response header: $(($respText -split "`r`n")[0])"

    Write-Host "ALL SIZE LIMIT VERIFICATION CHECKS PASSED!"
} finally {
    if ($proc -and -not $proc.HasExited) { Stop-Process -Id $proc.Id -Force }
    Get-ChildItem "backend/data/test_size_wardrobe*" | Remove-Item -Recurse -Force -ErrorAction SilentlyContinue
}
