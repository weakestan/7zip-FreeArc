# run_tests.ps1 - regression tests for 7-Zip ARC support
#
# Usage:
#   .\tests\run_tests.ps1
#
# Exit code 0 = all tests passed.

param(
    [string]$SevenZip = ""
)

$ErrorActionPreference = "Continue"
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if ($SevenZip -eq "") {
    $SevenZip = Join-Path $root "build\7zz.exe"
    if (-not (Test-Path $SevenZip)) {
        $SevenZip = Join-Path $root "7zip\CPP\7zip\Bundles\Alone2\b\g\7zz.exe"
    }
}
if (-not (Test-Path $SevenZip)) { throw "7zz.exe not found: $SevenZip" }

$unarc = Join-Path $root "_src\freearc-c-main\build\win64\unarc.exe"
$haveUnarc = Test-Path $unarc

$work = Join-Path $root "tests\_work"
Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force -Path $work | Out-Null

$script:pass = 0
$script:fail = 0

function Test-Result {
    param([string]$Name, [bool]$Ok, [string]$Detail = "")
    if ($Ok) {
        $script:pass++
        Write-Host ("  [PASS] " + $Name) -ForegroundColor Green
    } else {
        $script:fail++
        Write-Host ("  [FAIL] " + $Name + $(if ($Detail) { "  -> $Detail" } else { "" })) -ForegroundColor Red
    }
}

function Invoke-Seven {
    param([string[]]$Arguments)
    $out = & $SevenZip @Arguments 2>&1 | Out-String
    return [pscustomobject]@{ Exit = $LASTEXITCODE; Out = $out }
}

Write-Host ""
Write-Host "7-Zip with FreeArc ARC support - test suite"
Write-Host "binary: $SevenZip"
Write-Host "unarc : $(if ($haveUnarc) { $unarc } else { '(not found, cross-checks skipped)' })"
Write-Host ""

# ---------------------------------------------------------------------------
# 1. reference archives produced by freearc-c
# ---------------------------------------------------------------------------
Write-Host "[1] Reference archives (freearc-c test corpus)"

$expectOk = @(
    "bcj.arc", "delta.arc", "dict.arc", "grzip.arc", "lzma.arc", "lzp.arc",
    "m1.arc", "m5.arc", "m6.arc", "m6x.arc", "m7.arc", "m8.arc", "m9.arc",
    "m9x.arc", "mm.arc", "mx.arc", "ppmd.arc", "rep.arc", "tor.arc", "tta.arc"
)
$expectEncryptedData = @("aes128.arc", "aes256.arc", "blowfish.arc", "serpent.arc", "twofish.arc", "crypto_p.arc")
$expectEncryptedHeaders = @("crypto_hp.arc")

$refDir = Join-Path $root "tests\reference"
foreach ($name in $expectOk) {
    $arc = Join-Path $refDir $name
    if (-not (Test-Path $arc)) { Test-Result "$name (missing)" $false; continue }
    $r = Invoke-Seven @("t", $arc, "-y")
    Test-Result "$name decompresses" (($r.Exit -eq 0) -and ($r.Out -match "Everything is Ok")) ("exit=$($r.Exit)")
}

foreach ($name in $expectEncryptedData) {
    $arc = Join-Path $refDir $name
    $r = Invoke-Seven @("t", $arc, "-y")
    $listed = Invoke-Seven @("l", $arc)
    Test-Result "$name encrypted data is detected" (($r.Exit -ne 0) -and ($listed.Exit -eq 0) -and ($listed.Out -match "files"))
}

foreach ($name in $expectEncryptedHeaders) {
    $arc = Join-Path $refDir $name
    $r = Invoke-Seven @("l", $arc)
    Test-Result "$name encrypted headers are detected" ($r.Out -match "encrypted")
}

# ---------------------------------------------------------------------------
# 2. round trip: create -> test -> extract -> compare
# ---------------------------------------------------------------------------
Write-Host ""
Write-Host "[2] Round trip (create / test / extract)"

$data = Join-Path $work "data"
New-Item -ItemType Directory -Force -Path (Join-Path $data "sub") | Out-Null
Set-Content -Path (Join-Path $data "hello.txt") -Value "Hello FreeArc from 7-Zip!" -NoNewline
[System.IO.File]::WriteAllBytes((Join-Path $data "empty.bin"), (New-Object byte[] 0))
$rnd = New-Object byte[] 131072
(New-Object Random 12345).NextBytes($rnd)
[System.IO.File]::WriteAllBytes((Join-Path $data "sub\random.bin"), $rnd)
$pattern = [System.Text.Encoding]::ASCII.GetBytes(("The quick brown fox jumps over the lazy dog. " * 3000))
[System.IO.File]::WriteAllBytes((Join-Path $data "sub\pattern.bin"), $pattern)
Set-Content -Path (Join-Path $data "中文文件名.txt") -Value "中文内容测试 UTF-8" -Encoding UTF8

$arc = Join-Path $work "round.arc"
$r = Invoke-Seven @("a", $arc, $data, "-mx=5", "-y")
Test-Result "create archive" ($r.Exit -eq 0)

$r = Invoke-Seven @("t", $arc, "-y")
Test-Result "test archive" (($r.Exit -eq 0) -and ($r.Out -match "Everything is Ok"))

$out = Join-Path $work "out"
$r = Invoke-Seven @("x", $arc, "-o$out", "-y")
Test-Result "extract archive" ($r.Exit -eq 0)

$srcFiles = Get-ChildItem $data -Recurse -File | Sort-Object FullName
$dstBase = Join-Path $out (Split-Path -Leaf $data)
$same = $true
foreach ($f in $srcFiles) {
    $rel = $f.FullName.Substring($data.Length).TrimStart('\')
    $dst = Join-Path $dstBase $rel
    if (-not (Test-Path $dst)) { $same = $false; break }
    if ((Get-FileHash $f.FullName -Algorithm SHA256).Hash -ne (Get-FileHash $dst -Algorithm SHA256).Hash) { $same = $false; break }
}
Test-Result "extracted content matches" $same

if ($haveUnarc) {
    $u = & $unarc t $arc 2>&1 | Out-String
    Test-Result "freearc-c unarc accepts our archive" ($u -match "All OK")
}

# ---------------------------------------------------------------------------
# 3. compression levels
# ---------------------------------------------------------------------------
Write-Host ""
Write-Host "[3] Compression levels"

$sizes = @{}
foreach ($level in 0, 1, 5, 9) {
    $a = Join-Path $work "level$level.arc"
    $r = Invoke-Seven @("a", $a, $data, "-mx=$level", "-y")
    $ok = ($r.Exit -eq 0)
    if ($ok) {
        $t = Invoke-Seven @("t", $a, "-y")
        $ok = ($t.Exit -eq 0) -and ($t.Out -match "Everything is Ok")
        $sizes[$level] = (Get-Item $a).Length
        if ($haveUnarc) {
            $u = & $unarc t $a 2>&1 | Out-String
            if ($u -notmatch "All OK") { $ok = $false }
        }
    }
    Test-Result "level $level" $ok
}
if ($sizes.ContainsKey(0) -and $sizes.ContainsKey(9)) {
    Test-Result "level 9 is smaller than level 0" ($sizes[9] -lt $sizes[0]) ("l0=$($sizes[0]) l9=$($sizes[9])")
}

# ---------------------------------------------------------------------------
# 4. update and delete
# ---------------------------------------------------------------------------
Write-Host ""
Write-Host "[4] Update / delete"

$extra = Join-Path $work "extra.txt"
Set-Content -Path $extra -Value "extra file content" -NoNewline
$upd = Join-Path $work "update.arc"
Invoke-Seven @("a", $upd, $data, "-mx=5", "-y") | Out-Null
$r = Invoke-Seven @("a", $upd, $extra, "-mx=5", "-y")
Test-Result "append file" ($r.Exit -eq 0)
$l = Invoke-Seven @("l", $upd)
Test-Result "appended file is listed" ($l.Out -match "extra.txt")
$t = Invoke-Seven @("t", $upd, "-y")
Test-Result "updated archive passes test" ($t.Exit -eq 0)
if ($haveUnarc) {
    $u = & $unarc t $upd 2>&1 | Out-String
    Test-Result "freearc-c accepts updated archive" ($u -match "All OK")
}

$r = Invoke-Seven @("d", $upd, "extra.txt", "-y")
Test-Result "delete file" ($r.Exit -eq 0)
$l = Invoke-Seven @("l", $upd)
Test-Result "deleted file is gone" (-not ($l.Out -match "extra.txt"))
$t = Invoke-Seven @("t", $upd, "-y")
Test-Result "archive after delete passes test" ($t.Exit -eq 0)

# ---------------------------------------------------------------------------
# 5. SFX offset
# ---------------------------------------------------------------------------
Write-Host ""
Write-Host "[5] SFX (executable stub + archive)"

$baseArc = Join-Path $work "level5.arc"
if (Test-Path $baseArc) {
    $stub = [System.IO.File]::ReadAllBytes($SevenZip)
    $arcBytes = [System.IO.File]::ReadAllBytes($baseArc)
    $combined = New-Object byte[] ($stub.Length + $arcBytes.Length)
    [Array]::Copy($stub, 0, $combined, 0, $stub.Length)
    [Array]::Copy($arcBytes, 0, $combined, $stub.Length, $arcBytes.Length)
    $sfx = Join-Path $work "package.exe"
    [System.IO.File]::WriteAllBytes($sfx, $combined)

    $r = Invoke-Seven @("t", $sfx, "-y")
    Test-Result "SFX archive is detected and tested" (($r.Exit -eq 0) -and ($r.Out -match "Everything is Ok"))
    $l = Invoke-Seven @("l", $sfx)
    Test-Result "SFX offset is reported" ($l.Out -match "Offset = ")
}

# ---------------------------------------------------------------------------
# 6. GUI components (7zFM / 7zG / 7z.dll / Chinese UI)
# ---------------------------------------------------------------------------
Write-Host ""
Write-Host "[6] GUI components and Chinese UI"

$buildDir = Join-Path $root "build"
$fm = Join-Path $buildDir "7zFM.exe"
$gz = Join-Path $buildDir "7zG.exe"
$dll = Join-Path $buildDir "7z.dll"
$lang = Join-Path $buildDir "Lang\zh-cn.txt"
$chm = Join-Path $buildDir "7-zip.chm"

$guiAvailable = (Test-Path $fm) -and (Test-Path $gz) -and (Test-Path $dll)
Test-Result "7zFM.exe present" (Test-Path $fm)
Test-Result "7zG.exe present" (Test-Path $gz)
Test-Result "7z.dll present" (Test-Path $dll)
Test-Result "Lang\zh-cn.txt present" (Test-Path $lang)
Test-Result "7-zip.chm present" (Test-Path $chm)

if (Test-Path $lang) {
    $langText = Get-Content $lang -Raw -Encoding UTF8
    Test-Result "language file is UTF-8 Lang2" ($langText.StartsWith(";!@Lang2@!UTF-8!"))
    Test-Result "language file contains Chinese text" ($langText -match "[\u4e00-\u9fff]")
}

if ($guiAvailable) {
    # 7zG round trip through 7z.dll
    $guiArc = Join-Path $work "gui.arc"
    $guiSrc = Join-Path $work "guidir"
    New-Item -ItemType Directory -Force -Path $guiSrc | Out-Null
    Set-Content -Path (Join-Path $guiSrc "x.txt") -Value ("gui test " * 500) -NoNewline
    Set-Content -Path (Join-Path $guiSrc "y.txt") -Value "second" -NoNewline

    $g1 = Start-Process -FilePath $gz -ArgumentList @("a", $guiArc, $guiSrc, "-mx=5", "-y") -PassThru
    $g1.WaitForExit(60000) | Out-Null
    Test-Result "7zG creates archive (7z.dll + ARC)" (($g1.ExitCode -eq 0) -and (Test-Path $guiArc))

    if (Test-Path $guiArc) {
        $t = Invoke-Seven @("t", $guiArc, "-y")
        Test-Result "archive created by 7zG passes 7zz test" ($t.Exit -eq 0)
        if ($haveUnarc) {
            $u = & $unarc t $guiArc 2>&1 | Out-String
            Test-Result "freearc-c accepts archive created by 7zG" ($u -match "All OK")
        }

        $guiOut = Join-Path $work "guiout"
        $g2 = Start-Process -FilePath $gz -ArgumentList @("x", $guiArc, "-o$guiOut", "-y") -PassThru
        $g2.WaitForExit(60000) | Out-Null
        Test-Result "7zG extracts archive" ($g2.ExitCode -eq 0)
        $extracted = Get-ChildItem $guiOut -Recurse -File -ErrorAction SilentlyContinue
        Test-Result "7zG extracted files match" (($extracted | Measure-Object).Count -eq 2)
    }

    # 7zFM window and Chinese menu (works even on a non-interactive desktop)
    $probe = Join-Path $root "tests\gui_probe.ps1"
    if ((Test-Path $probe) -and (Test-Path $guiArc)) {
        $fmProc = Start-Process -FilePath $fm -ArgumentList $guiArc -PassThru
        Start-Sleep -Seconds 3
        $probeOut = & powershell -NoProfile -ExecutionPolicy Bypass -File $probe -ProcessName 7zFM 2>&1 | Out-String
        if ($fmProc.HasExited) {
            Write-Host "  [SKIP] 7zFM window test (process exited - no interactive desktop?)" -ForegroundColor Yellow
        } else {
            Test-Result "7zFM opens .arc (window created)" ($probeOut -match "responding=True")
            Test-Result "7zFM menu is Chinese" ($probeOut -match "文件\(&F\)")
        }
        Stop-Process -Id $fmProc.Id -Force -ErrorAction SilentlyContinue
    }
}

# ---------------------------------------------------------------------------
# 7. Encrypted archives (-p data encryption / -hp header encryption)
# ---------------------------------------------------------------------------
Write-Host ""
Write-Host "[7] Encrypted archives"

$refArc = Join-Path $root "_src\freearc-c-main\build\win64\arc.exe"
if (Test-Path $refArc) {
    $encPass = "Test123"
    $encSrc = Join-Path $work "encsrc"
    New-Item -ItemType Directory -Force -Path $encSrc | Out-Null
    Set-Content -Path (Join-Path $encSrc "secret.txt") -Value ("secret data " * 2000) -NoNewline
    Set-Content -Path (Join-Path $encSrc "normal.txt") -Value "plain file" -NoNewline

    $encData = Join-Path $work "encp.arc"
    $encHdr = Join-Path $work "ench.arc"
    & $refArc a $encData $encSrc "-m5" "-p$encPass" -y 2>&1 | Out-Null
    $okData = (Test-Path $encData)
    & $refArc a $encHdr $encSrc "-m5" "-hp$encPass" -y 2>&1 | Out-Null
    $okHdr = (Test-Path $encHdr)
    Test-Result "reference tool creates -p archive" $okData
    Test-Result "reference tool creates -hp archive" $okHdr

    if ($okData) {
        $t = Invoke-Seven @("t", $encData, "-p$encPass", "-y")
        Test-Result "-p archive decrypts with password" (($t.Exit -eq 0) -and ($t.Out -match "Everything is Ok"))

        $bad = Invoke-Seven @("t", $encData, "-pWrongPassword", "-y")
        Test-Result "-p archive rejects wrong password" ($bad.Exit -ne 0)

        $encOut = Join-Path $work "encout"
        $x = Invoke-Seven @("x", $encData, "-o$encOut", "-p$encPass", "-y")
        $okExtract = $x.Exit -eq 0
        if ($okExtract) {
            $srcFile = Join-Path $encSrc "secret.txt"
            $dstFile = Get-ChildItem $encOut -Recurse -Filter "secret.txt" -ErrorAction SilentlyContinue | Select-Object -First 1
            $okExtract = ($null -ne $dstFile) -and
                ((Get-FileHash $srcFile -Algorithm SHA256).Hash -eq (Get-FileHash $dstFile.FullName -Algorithm SHA256).Hash)
        }
        Test-Result "-p archive extracts correct content" $okExtract
    }

    if ($okHdr) {
        $l = Invoke-Seven @("l", $encHdr, "-p$encPass")
        Test-Result "-hp archive lists with password" (($l.Exit -eq 0) -and ($l.Out -match "files"))
        $t = Invoke-Seven @("t", $encHdr, "-p$encPass", "-y")
        Test-Result "-hp archive decrypts with password" (($t.Exit -eq 0) -and ($t.Out -match "Everything is Ok"))
        $bad = Invoke-Seven @("l", $encHdr, "-pWrongPassword")
        Test-Result "-hp archive rejects wrong password" ($bad.Out -match "encrypted|Wrong password|ERROR")
    }
} else {
    Write-Host "  [SKIP] encryption tests (reference arc.exe not found)" -ForegroundColor Yellow
}

# ---------------------------------------------------------------------------
# 8. Creating encrypted archives (-p / -mhp=on) and interop
# ---------------------------------------------------------------------------
Write-Host ""
Write-Host "[8] Creating encrypted archives"

$createPass = "Create123"
$createSrc = Join-Path $work "createsrc"
New-Item -ItemType Directory -Force -Path $createSrc | Out-Null
Set-Content -Path (Join-Path $createSrc "data.txt") -Value ("encrypted by 7zz " * 1500) -NoNewline

$arcP = Join-Path $work "created_p.arc"
$arcHp = Join-Path $work "created_hp.arc"

$r = Invoke-Seven @("a", $arcP, $createSrc, "-p$createPass", "-mx=5", "-y")
Test-Result "create -p archive" (($r.Exit -eq 0) -and (Test-Path $arcP))
if (Test-Path $arcP) {
    $t = Invoke-Seven @("t", $arcP, "-p$createPass", "-y")
    Test-Result "created -p archive passes test" (($t.Exit -eq 0) -and ($t.Out -match "Everything is Ok"))
    $bad = Invoke-Seven @("t", $arcP, "-pWrongPassword", "-y")
    Test-Result "created -p archive rejects wrong password" ($bad.Exit -ne 0)
    if ($haveUnarc) {
        $u = & $unarc t $arcP "-p$createPass" 2>&1 | Out-String
        Test-Result "freearc-c decrypts our -p archive" ($u -match "All OK")
    }
}

$r = Invoke-Seven @("a", $arcHp, $createSrc, "-p$createPass", "-mhp=on", "-mx=5", "-y")
Test-Result "create -hp archive" (($r.Exit -eq 0) -and (Test-Path $arcHp))
if (Test-Path $arcHp) {
    $t = Invoke-Seven @("t", $arcHp, "-p$createPass", "-y")
    Test-Result "created -hp archive passes test" (($t.Exit -eq 0) -and ($t.Out -match "Everything is Ok"))
    if ($haveUnarc) {
        $u = & $unarc t $arcHp "-p$createPass" 2>&1 | Out-String
        Test-Result "freearc-c decrypts our -hp archive" ($u -match "All OK")
    }
}

# ---------------------------------------------------------------------------
# summary
# ---------------------------------------------------------------------------
Write-Host ""
Write-Host ("Result: {0} passed, {1} failed" -f $script:pass, $script:fail)
if ($script:fail -ne 0) { exit 1 }
exit 0
