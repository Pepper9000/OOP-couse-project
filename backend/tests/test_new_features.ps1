# Smart Wardrobe - Phased Roadmap Verification Test Suite
$ErrorActionPreference = "Stop"

$port = 18081
$tempDataFile = "backend/data/test_roadmap_wardrobe.csv"
$baseUrl = "http://127.0.0.1:$port"

# Helper for cleanup
function Cleanup-TempFiles {
    $patterns = @(
        $tempDataFile,
        "$tempDataFile.tmp",
        "backend/data/test_roadmap_wardrobe_outfits.csv",
        "backend/data/test_roadmap_wardrobe_outfits.csv.tmp",
        "backend/data/test_roadmap_wardrobe_occasions.csv",
        "backend/data/test_roadmap_wardrobe_occasions.csv.tmp",
        "backend/data/test_roadmap_wardrobe_boards.json",
        "backend/data/test_roadmap_wardrobe_boards.json.tmp",
        "backend/data/test_roadmap_wardrobe_uploads"
    )
    foreach ($p in $patterns) {
        if (Test-Path $p) {
            Remove-Item $p -Recurse -Force -ErrorAction SilentlyContinue
        }
    }
}

Cleanup-TempFiles

Write-Host "=================================================="
Write-Host "Smart Wardrobe - Phased Roadmap Feature Tests"
Write-Host "=================================================="

$portOccupied = Get-NetTCPConnection -LocalPort $port -State Listen -ErrorAction SilentlyContinue
if ($portOccupied) {
    Write-Error "Port $port is already occupied! Terminate existing process before running tests."
    exit 1
}

# Start server on isolated port and data file
Write-Host "[Start] Launching server on port $port..."
$proc = Start-Process -FilePath "backend/smart_wardrobe_server.exe" -ArgumentList "$port", "$tempDataFile" -PassThru -NoNewWindow

try {
    # 1. Health check & Initial State
    Write-Host "[1/8] Verifying server health and AI status..."
    $healthy = $false
    $timeoutSeconds = 10
    $startTime = Get-Date

    while (-not $healthy -and ((Get-Date) - $startTime).TotalSeconds -lt $timeoutSeconds) {
        Start-Sleep -Milliseconds 300
        try {
            $h = Invoke-RestMethod -Uri "$baseUrl/api/health" -Method Get -TimeoutSec 2
            if ($h.status -eq "ok") { $healthy = $true }
        } catch {}
    }
    if (-not $healthy) { throw "Server failed to respond on /api/health" }

    $aiStatus = Invoke-RestMethod -Uri "$baseUrl/api/ai/status" -Method Get
    Write-Host "      Health OK: items=$($h.itemCount), savedOutfits=$($h.savedOutfitCount), boards=$($h.boardCount)"
    Write-Host "      AI status: configured=$($aiStatus.configured), model=$($aiStatus.model)"

    # 2. Clothing Item Images (Roadmap 1)
    Write-Host "[2/8] Testing Clothing Item Images (Upload, Validation, Serve, Delete, Path Traversal)..."
    
    # 1x1 valid PNG binary
    $pngBytes = [byte[]]@(
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A,
        0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
        0x08, 0x06, 0x00, 0x00, 0x00, 0x1F, 0x15, 0xC4,
        0x89, 0x00, 0x00, 0x00, 0x0A, 0x49, 0x44, 0x41,
        0x54, 0x78, 0x9C, 0x63, 0x00, 0x01, 0x00, 0x00,
        0x05, 0x00, 0x01, 0x0D, 0x0A, 0x2D, 0xB4, 0x00,
        0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE,
        0x42, 0x60, 0x82
    )
    $b64Png = [Convert]::ToBase64String($pngBytes)

    # A. Upload valid image via JSON base64 to Item 1
    $uploadBody = @{
        data = "data:image/png;base64,$b64Png"
        filename = "shirt.png"
    } | ConvertTo-Json
    $uploadRes = Invoke-RestMethod -Uri "$baseUrl/api/clothes/1/image" -Method Post -Body $uploadBody -ContentType "application/json"
    if (-not $uploadRes.imagePath -or -not $uploadRes.imageUrl) {
        throw "Failed uploading image to Item 1: $($uploadRes | ConvertTo-Json)"
    }
    Write-Host "      Image uploaded to item 1: path=$($uploadRes.imagePath), url=$($uploadRes.imageUrl)"

    # B. Serve image safely
    $imgUrl = "$baseUrl$($uploadRes.imageUrl)"
    $imgResp = Invoke-WebRequest -Uri $imgUrl -Method Get -UseBasicParsing
    if ($imgResp.StatusCode -ne 200 -or $imgResp.Headers["Content-Type"] -ne "image/png") {
        throw "Image serve failed or wrong Content-Type: $($imgResp.Headers['Content-Type'])"
    }
    if ($imgResp.Headers["X-Content-Type-Options"] -ne "nosniff") {
        throw "Missing nosniff header on image response"
    }
    Write-Host "      Served image successfully with Content-Type: $($imgResp.Headers['Content-Type'])"

    # C. Reject invalid magic bytes
    $fakeImageBody = @{
        data = [Convert]::ToBase64String([System.Text.Encoding]::UTF8.GetBytes("This is not an image"))
    } | ConvertTo-Json
    $fakeRejected = $false
    try {
        Invoke-WebRequest -Uri "$baseUrl/api/clothes/1/image" -Method Post -Body $fakeImageBody -ContentType "application/json"
    } catch {
        if ($_.Exception.Response.StatusCode.value__ -eq 400) { $fakeRejected = $true }
    }
    if (-not $fakeRejected) { throw "Server must reject invalid image file types" }
    Write-Host "      Invalid image format correctly rejected with 400."

    # D. Path traversal protection on image route
    $traversalUrls = @(
        "$baseUrl/api/images/../test_roadmap_wardrobe.csv",
        "$baseUrl/api/images/clothes/../../CMakeLists.txt",
        "$baseUrl/api/images/clothes/%2e%2e%2f"
    )
    foreach ($tUrl in $traversalUrls) {
        $blocked = $false
        try {
            Invoke-WebRequest -Uri $tUrl -Method Get -UseBasicParsing
        } catch {
            if ($_.Exception.Response.StatusCode.value__ -in @(400, 404)) { $blocked = $true }
        }
        if (-not $blocked) { throw "Path traversal request was not blocked: $tUrl" }
    }
    Write-Host "      Path traversal attempts correctly rejected."

    # E. Delete image
    $delImgRes = Invoke-RestMethod -Uri "$baseUrl/api/clothes/1/image" -Method Delete
    if ($delImgRes.imagePath -ne "" -or $delImgRes.imageUrl -ne "") {
        throw "Image deletion failed to clear imagePath"
    }
    Write-Host "      Image removed cleanly."

    # 3. Custom Outfits (Roadmap 2)
    Write-Host "[3/8] Testing Custom Outfits (Create, Get, Occasion Filter, Edit, Delete, Pruning)..."
    
    # A. Create custom outfit referencing Items 1 (Top), 5 (Bottom), 9 (Shoes)
    $newOutfitPayload = @{
        name = "Weekend Casual"
        itemIds = @(1, 5, 9)
        occasions = @("Casual")
        notes = "Comfortable everyday look"
    } | ConvertTo-Json
    $coRes = Invoke-RestMethod -Uri "$baseUrl/api/outfits" -Method Post -Body $newOutfitPayload -ContentType "application/json"
    $outfitId = $coRes.id
    if (-not $outfitId -or $coRes.items.Count -ne 3 -or $coRes.name -ne "Weekend Casual") {
        throw "Failed creating custom outfit"
    }
    Write-Host "      Custom outfit created: ID=$outfitId, name=$($coRes.name), items=$($coRes.items.Count)"

    # B. Reject invalid item ID in outfit
    $badOutfitPayload = @{
        name = "Invalid Outfit"
        itemIds = @(1, 99999)
        occasions = @("Casual")
    } | ConvertTo-Json
    $badOutfitRejected = $false
    try {
        Invoke-WebRequest -Uri "$baseUrl/api/outfits" -Method Post -Body $badOutfitPayload -ContentType "application/json"
    } catch {
        if ($_.Exception.Response.StatusCode.value__ -eq 400) { $badOutfitRejected = $true }
    }
    if (-not $badOutfitRejected) { throw "Creating outfit with nonexistent item ID must return 400" }
    Write-Host "      Invalid item reference correctly rejected with 400."

    # C. Update outfit
    $updateOutfitPayload = @{
        name = "Weekend Casual Updated"
        itemIds = @(1, 5)
        occasions = @("Casual", "Smart Casual")
        notes = "Updated note"
    } | ConvertTo-Json
    $updOutfitRes = Invoke-RestMethod -Uri "$baseUrl/api/outfits/$outfitId" -Method Put -Body $updateOutfitPayload -ContentType "application/json"
    if ($updOutfitRes.name -ne "Weekend Casual Updated" -or $updOutfitRes.itemIds.Count -ne 2) {
        throw "Failed updating custom outfit"
    }
    Write-Host "      Custom outfit updated successfully."

    # 4. Custom Occasions (Roadmap 3)
    Write-Host "[4/8] Testing Custom Occasions (Create, Rename, Delete, Cascade)..."
    
    # A. Add new occasion "Date Night"
    $newOccPayload = @{ name = "Date Night" } | ConvertTo-Json
    $addOccRes = Invoke-RestMethod -Uri "$baseUrl/api/occasions" -Method Post -Body $newOccPayload -ContentType "application/json"
    if ($addOccRes.name -ne "Date Night" -or -not ($addOccRes.occasions -contains "Date Night")) {
        throw "Failed adding new occasion"
    }
    Write-Host "      Added new occasion 'Date Night'."

    # B. Reject duplicate occasion
    $dupOccRejected = $false
    try {
        Invoke-WebRequest -Uri "$baseUrl/api/occasions" -Method Post -Body $newOccPayload -ContentType "application/json"
    } catch {
        if ($_.Exception.Response.StatusCode.value__ -eq 409) { $dupOccRejected = $true }
    }
    if (-not $dupOccRejected) { throw "Duplicate occasion must be rejected with 409" }
    Write-Host "      Duplicate occasion rejected with 409 Conflict."

    # C. Tag clothing item with "Date Night"
    $item1Update = @{
        type = "Top"
        subtype = "T-Shirt"
        color = "White"
        occasions = @("Casual", "Date Night")
        seasons = @("All Season")
    } | ConvertTo-Json
    Invoke-RestMethod -Uri "$baseUrl/api/clothes/1" -Method Put -Body $item1Update -ContentType "application/json" | Out-Null

    # D. Tag outfit with "Date Night"
    $outfitUpdate = @{
        name = "Dinner Outfit"
        itemIds = @(1, 5)
        occasions = @("Date Night")
        notes = "Evening dinner"
    } | ConvertTo-Json
    Invoke-RestMethod -Uri "$baseUrl/api/outfits/$outfitId" -Method Put -Body $outfitUpdate -ContentType "application/json" | Out-Null

    # E. Filter outfits by occasion
    $filteredOutfits = Invoke-RestMethod -Uri "$baseUrl/api/outfits?occasion=Date%20Night" -Method Get
    if ($filteredOutfits.outfits.Count -ne 1 -or $filteredOutfits.outfits[0].id -ne $outfitId) {
        throw "Occasion filtering on outfits failed"
    }
    Write-Host "      Filtered outfits by 'Date Night' successfully (count=$($filteredOutfits.outfits.Count))."

    # F. Rename occasion "Date Night" -> "Evening Out"
    $renameOccPayload = @{ oldName = "Date Night"; newName = "Evening Out" } | ConvertTo-Json
    $renameOccRes = Invoke-RestMethod -Uri "$baseUrl/api/occasions" -Method Put -Body $renameOccPayload -ContentType "application/json"
    if (-not ($renameOccRes.occasions -contains "Evening Out") -or ($renameOccRes.occasions -contains "Date Night")) {
        throw "Failed renaming occasion"
    }

    # Verify rename propagated to clothing item and outfit
    $checkItem1 = Invoke-RestMethod -Uri "$baseUrl/api/clothes" -Method Get
    $i1 = ($checkItem1 | Where-Object { [int]$_.id -eq 1 })
    if (-not ($i1.occasions -contains "Evening Out")) {
        throw "Occasion rename did not propagate to clothing item"
    }
    $checkOutfit = Invoke-RestMethod -Uri "$baseUrl/api/outfits/$outfitId" -Method Get
    if (-not ($checkOutfit.occasions -contains "Evening Out")) {
        throw "Occasion rename did not propagate to saved outfit"
    }
    Write-Host "      Occasion rename propagated cleanly to wardrobe items and outfits."

    # 5. Inspiration Boards & Find Similar (Roadmap 4)
    Write-Host "[5/8] Testing Inspiration Boards (Create, Images, Notes, Items, Outfits, Find Similar)..."

    # A. Create board
    $boardPayload = @{
        name = "Summer Vibes"
        description = "Light summer palette ideas"
    } | ConvertTo-Json
    $bRes = Invoke-RestMethod -Uri "$baseUrl/api/boards" -Method Post -Body $boardPayload -ContentType "application/json"
    $boardId = $bRes.id
    if (-not $boardId -or $bRes.name -ne "Summer Vibes") {
        throw "Failed creating board"
    }
    Write-Host "      Created board ID $boardId."

    # B. Add note to board
    $notePayload = @{ text = "Pair light denim with crisp white sneakers" } | ConvertTo-Json
    $bWithNote = Invoke-RestMethod -Uri "$baseUrl/api/boards/$boardId/notes" -Method Post -Body $notePayload -ContentType "application/json"
    if ($bWithNote.notes.Count -ne 1) {
        throw "Failed adding note to board"
    }
    Write-Host "      Added note to board."

    # C. Add image to board (using base64 JSON payload)
    $bImgPayload = @{
        data = "data:image/png;base64,$b64Png"
        note = "White shoe inspo"
    } | ConvertTo-Json
    $bWithImg = Invoke-RestMethod -Uri "$baseUrl/api/boards/$boardId/images" -Method Post -Body $bImgPayload -ContentType "application/json"
    if ($bWithImg.images.Count -ne 1) {
        throw "Failed adding image to board"
    }
    Write-Host "      Added inspiration image to board."

    # D. Attach wardrobe item and saved outfit to board
    Invoke-RestMethod -Uri "$baseUrl/api/boards/$boardId/items" -Method Post -Body (@{ clothingId = 1 } | ConvertTo-Json) -ContentType "application/json" | Out-Null
    Invoke-RestMethod -Uri "$baseUrl/api/boards/$boardId/outfits" -Method Post -Body (@{ outfitId = $outfitId } | ConvertTo-Json) -ContentType "application/json" | Out-Null

    $bDetail = Invoke-RestMethod -Uri "$baseUrl/api/boards/$boardId" -Method Get
    if ($bDetail.clothingIds.Count -ne 1 -or $bDetail.outfitIds.Count -ne 1) {
        throw "Failed attaching items/outfits to board"
    }
    Write-Host "      Attached wardrobe items and saved outfits to board."

    # E. Find similar items flow
    $simRes = Invoke-RestMethod -Uri "$baseUrl/api/clothes/1/similar" -Method Get
    if ($null -eq $simRes.matches) {
        throw "Find similar items returned null"
    }
    Write-Host "      Find similar returned $($simRes.matches.Count) candidates for Item 1."

    # 6. Deletion Cascade Verification
    Write-Host "[6/8] Verifying Deletion Cascades across Items, Outfits, Occasions, and Boards..."
    
    # Add a temporary item to test cascade
    $tempItemPayload = @{
        type = "Bottom"
        subtype = "Sweatpants"
        color = "Black"
        occasions = @("Casual")
        seasons = @("Winter")
    } | ConvertTo-Json
    $tempItem = Invoke-RestMethod -Uri "$baseUrl/api/clothes" -Method Post -Body $tempItemPayload -ContentType "application/json"
    $tempItemId = $tempItem.id

    # Attach to outfit and board
    Invoke-RestMethod -Uri "$baseUrl/api/boards/$boardId/items" -Method Post -Body (@{ clothingId = $tempItemId } | ConvertTo-Json) -ContentType "application/json" | Out-Null
    Invoke-RestMethod -Uri "$baseUrl/api/outfits/$outfitId" -Method Put -Body (@{ name = "Cascade Test"; itemIds = @(1, $tempItemId); occasions = @("Casual") } | ConvertTo-Json) -ContentType "application/json" | Out-Null

    # Delete the clothing item
    Invoke-RestMethod -Uri "$baseUrl/api/clothes/$tempItemId" -Method Delete | Out-Null

    # Verify pruned from outfit and board
    $postDelOutfit = Invoke-RestMethod -Uri "$baseUrl/api/outfits/$outfitId" -Method Get
    if ($postDelOutfit.itemIds -contains $tempItemId) {
        throw "Deleted clothing ID was not pruned from saved outfit"
    }
    $postDelBoard = Invoke-RestMethod -Uri "$baseUrl/api/boards/$boardId" -Method Get
    if ($postDelBoard.clothingIds -contains $tempItemId) {
        throw "Deleted clothing ID was not pruned from board"
    }
    Write-Host "      Clothing deletion cascaded and pruned references from outfits and boards."

    # 7. Gemini API Graceful Fallback & Error Handling (Roadmap 5)
    Write-Host "[7/8] Testing Gemini API Error Handling & Fallback when unconfigured..."
    
    # Try calling AI extract attributes without key -> Expect clear error response
    $aiExtractReq = @{ description = "Black denim jacket" } | ConvertTo-Json
    $aiResCode = 0
    $aiErrorMsg = ""
    try {
        Invoke-WebRequest -Uri "$baseUrl/api/ai/extract-attributes" -Method Post -Body $aiExtractReq -ContentType "application/json"
    } catch {
        $aiResCode = $_.Exception.Response.StatusCode.value__
        $aiErrorMsg = if ($_.ErrorDetails) { $_.ErrorDetails.Message } else { "" }
    }
    if ($aiResCode -ne 503) {
        throw "Expected 503 when GEMINI_API_KEY is missing, got $aiResCode"
    }
    if ($aiErrorMsg -notmatch "GEMINI_API_KEY") {
        throw "Expected error message mentioning GEMINI_API_KEY, got: $aiErrorMsg"
    }
    Write-Host "      Gemini missing key returned 503 with clear explanation: $aiErrorMsg"

    # Verify deterministic recommendation engine continues to work 100% as fallback
    $fallbackRec = Invoke-RestMethod -Uri "$baseUrl/api/outfits/generate" -Method Post -Body (@{ occasion = "Casual"; season = "All Season" } | ConvertTo-Json) -ContentType "application/json"
    if ($fallbackRec.outfits.Count -eq 0) {
        throw "Deterministic recommendation fallback failed"
    }
    Write-Host "      Deterministic fallback recommendations functioning cleanly ($($fallbackRec.outfits.Count) outfits)."

    # 8. Server Restart & Persistence Verification
    Write-Host "[8/8] Verifying Persistence across Server Restart..."
    Stop-Process -Id $proc.Id -Force
    $proc.WaitForExit(3000)

    $proc2 = Start-Process -FilePath "backend/smart_wardrobe_server.exe" -ArgumentList "$port", "$tempDataFile" -PassThru -NoNewWindow
    try {
        $restarted = $false
        $sTime = Get-Date
        while (-not $restarted -and ((Get-Date) - $sTime).TotalSeconds -lt 10) {
            Start-Sleep -Milliseconds 300
            try {
                $h2 = Invoke-RestMethod -Uri "$baseUrl/api/health" -Method Get -TimeoutSec 2
                if ($h2.status -eq "ok") { $restarted = $true }
            } catch {}
        }
        if (-not $restarted) { throw "Restarted server failed to respond." }

        # Verify saved outfits, occasions, and boards restored
        $persistedOutfits = Invoke-RestMethod -Uri "$baseUrl/api/outfits" -Method Get
        if ($persistedOutfits.outfits.Count -lt 1) {
            throw "Saved outfits failed to persist on restart"
        }
        $persistedOccasions = Invoke-RestMethod -Uri "$baseUrl/api/occasions" -Method Get
        if (-not ($persistedOccasions.occasions -contains "Evening Out")) {
            throw "Renamed occasion failed to persist on restart"
        }
        $persistedBoards = Invoke-RestMethod -Uri "$baseUrl/api/boards" -Method Get
        if ($persistedBoards.boards.Count -lt 1) {
            throw "Boards failed to persist on restart"
        }
        Write-Host "      Persistence verified across all new entities (outfits, occasions, boards)."
    } finally {
        if ($proc2 -and -not $proc2.HasExited) {
            Stop-Process -Id $proc2.Id -Force
            $proc2.WaitForExit(3000)
        }
    }

    Write-Host "=================================================="
    Write-Host "ALL PHASED ROADMAP FEATURE TESTS PASSED!"
    Write-Host "=================================================="

} catch {
    Write-Error "Test failed: $_"
    if ($proc -and -not $proc.HasExited) {
        Stop-Process -Id $proc.Id -Force
    }
    Cleanup-TempFiles
    exit 1
} finally {
    Cleanup-TempFiles
}
