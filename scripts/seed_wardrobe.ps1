<#
.SYNOPSIS
Idempotently seeds starter clothing items from backend\data\sample_wardrobe_seed.csv
into backend\data\wardrobe.csv without overwriting user data or duplicating items.
#>
param(
  [string]$SeedPath = "backend\data\sample_wardrobe_seed.csv",
  [string]$TargetPath = "backend\data\wardrobe.csv",
  [string]$UploadRoot = "backend\data\uploads"
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

if (-not (Test-Path -LiteralPath $SeedPath)) {
  throw "Seed file not found: $SeedPath"
}

$seedRows = @(Import-Csv -LiteralPath $SeedPath)
$existingRows = @()
if (Test-Path -LiteralPath $TargetPath) {
  $existingRows = @(Import-Csv -LiteralPath $TargetPath)
}

$usedIds = @{}
$existingKeys = @{}
$existingImgKeys = @{}
$maxId = 0

foreach ($row in $existingRows) {
  $idNum = 0
  if ([int]::TryParse([string]$row.id, [ref]$idNum) -and $idNum -gt 0) {
    $usedIds[$idNum] = $true
    if ($idNum -gt $maxId) { $maxId = $idNum }
  }
  $comboKey = ("{0}|{1}" -f ([string]$row.subtype).Trim().ToLowerInvariant(), ([string]$row.color).Trim().ToLowerInvariant())
  $existingKeys[$comboKey] = $true
  $img = ([string]$row.image_path).Trim().ToLowerInvariant()
  if ($img) { $existingImgKeys[$img] = $true }
}

$addedCount = 0
$skippedCount = 0
$merged = [System.Collections.Generic.List[object]]::new()
foreach ($row in $existingRows) {
  $merged.Add([pscustomobject]@{
    id = $row.id
    subtype = $row.subtype
    color = $row.color
    occasions = $row.occasions
    seasons = $row.seasons
    image_path = if ($row.PSObject.Properties["image_path"]) { $row.image_path } else { "" }
    back_image_path = if ($row.PSObject.Properties["back_image_path"]) { $row.back_image_path } else { "" }
    material = if ($row.PSObject.Properties["material"]) { $row.material } else { "" }
    favorite = if ($row.PSObject.Properties["favorite"]) { $row.favorite } else { "0" }
  })
}

foreach ($seed in $seedRows) {
  $sub = ([string]$seed.subtype).Trim()
  $col = ([string]$seed.color).Trim()
  $imgRel = ([string]$seed.image_path).Trim()
  $comboKey = ("{0}|{1}" -f $sub.ToLowerInvariant(), $col.ToLowerInvariant())
  $imgKey = $imgRel.ToLowerInvariant()

  $diskImg = Join-Path $UploadRoot ($imgRel -replace "/", "\")
  if (-not $imgRel -or -not (Test-Path -LiteralPath $diskImg)) {
    Write-Warning "Skipping seed '$col $sub': missing image file '$diskImg'"
    $skippedCount++
    continue
  }

  if ($existingKeys.ContainsKey($comboKey) -or $existingImgKeys.ContainsKey($imgKey)) {
    $skippedCount++
    continue
  }

  $assignedId = 0
  [void][int]::TryParse([string]$seed.id, [ref]$assignedId)
  if ($assignedId -le 0 -or $usedIds.ContainsKey($assignedId)) {
    $maxId++
    $assignedId = $maxId
  } elseif ($assignedId -gt $maxId) {
    $maxId = $assignedId
  }
  $usedIds[$assignedId] = $true
  $existingKeys[$comboKey] = $true
  $existingImgKeys[$imgKey] = $true

  $merged.Add([pscustomobject]@{
    id = $assignedId
    subtype = $sub
    color = $col
    occasions = $seed.occasions
    seasons = $seed.seasons
    image_path = $imgRel
    back_image_path = $seed.back_image_path
    material = $seed.material
    favorite = if ($seed.favorite) { $seed.favorite } else { "0" }
  })
  $addedCount++
}

if ($addedCount -gt 0 -or -not (Test-Path -LiteralPath $TargetPath)) {
  $tmpPath = "$TargetPath.tmp"
  $csvLines = @("id,subtype,color,occasions,seasons,image_path,back_image_path,material,favorite")
  foreach ($r in $merged) {
    $fields = @($r.id, $r.subtype, $r.color, $r.occasions, $r.seasons, $r.image_path, $r.back_image_path, $r.material, $r.favorite) | ForEach-Object {
      $s = [string]$_
      if ($s -match '[,"\r\n]') { '"' + ($s -replace '"', '""') + '"' } else { $s }
    }
    $csvLines += ($fields -join ",")
  }
  [System.IO.File]::WriteAllLines($tmpPath, $csvLines, [System.Text.UTF8Encoding]::new($false))
  Move-Item -LiteralPath $tmpPath -Destination $TargetPath -Force
}

Write-Output "Seed complete: added=$addedCount skipped=$skippedCount total=$($merged.Count)"
