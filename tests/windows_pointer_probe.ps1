# Does a click land where the pointer is, in the native Windows build?
#
#   pwsh tests/windows_pointer_probe.ps1 -Game build/OpenDoctrines.exe [-Data data]
#
# The Windows twin of tests/x11_pointer_probe.sh. It moves the REAL cursor onto
# known spots of the game window, presses the left button through user32, and
# reads the game's own [POINTER] line (OD_POINTER_PROBE). The click in
# framebuffer pixels is client_px * render_w / client_w; the game's reading is
# got * ui. They must agree to within a pixel and a half.
#
# WHY THIS EXISTS. Two players reported clicks landing to the side of the
# cursor on Windows -- one on a 16:10 laptop, where 125-150% display scaling
# is the factory default. pointerScale() (Game.h) says that under SDL3 the
# pointer, the window and the framebuffer are all physical pixels, so nothing
# needs undoing. That was reasoned from SDL's source on a machine whose scale
# is 1.00; this is the check that runs it above 1.
#
# Four legs:
#   win100   1920x1200 desktop at 100%, windowed      -- the baseline
#   full100  the same, fullscreen, UI scale 1.5        -- ui > 1
#   win125   desktop at 125%, windowed                 -- the reported case
#   full125  desktop at 125%, fullscreen, UI scale 1.5
#
# 125%, not 150%: the hosted runner's display stays 1024x768 (Set-Resolution
# below cannot change it there), and Windows caps scaling at 125% on a screen
# that small -- asked for 150%, the game truthfully reported 1.25. 125% is a
# factory default on 16:10 laptops and exercises the same non-1 path.
#
# The scale is set LIVE with SystemParametersInfo(SPI_SETLOGICALDPIOVERRIDE), the
# call the Settings app makes, so no sign-out is needed. Each leg asserts the
# game's [DPI] line reports the scale it asked for, so a leg that silently ran
# at 100% fails instead of passing hollow.
#
# Exit 0 = every click landed.

param(
    [Parameter(Mandatory = $true)][string]$Game,
    [string]$Data = ""
)
$ErrorActionPreference = "Stop"
$Game = (Resolve-Path $Game).Path
$Root = Split-Path -Parent $PSScriptRoot
if (-not $Data) { $Data = Join-Path $Root "data" }

Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class OdW {
    [StructLayout(LayoutKind.Sequential)] public struct RECT  { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr v);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint dx, uint dy, uint d, UIntPtr e);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool SystemParametersInfo(uint a, int b, IntPtr c, uint d);
    [DllImport("user32.dll")] public static extern uint GetDpiForSystem();
}
"@
# Per-monitor-v2, like the game (SDL3 declares it), so both sides speak
# physical pixels and the probe's own numbers are not virtualised.
[void][OdW]::SetProcessDpiAwarenessContext([IntPtr](-4))

# ── The desktop ───────────────────────────────────────────────────────────────
# A hosted runner starts at 1024x768, where Windows allows no scaling above
# 100%. 1920x1200 is 16:10, the shape of the reporter's laptop.
function Set-Resolution {
    foreach ($r in @(@(1920, 1200), @(1920, 1080))) {
        try { Set-DisplayResolution -Width $r[0] -Height $r[1] -Force -ErrorAction Stop; return "$($r[0])x$($r[1])" }
        catch { }
    }
    return "unchanged"
}
# SPI_SETLOGICALDPIOVERRIDE takes a step RELATIVE TO THE RECOMMENDED scale
# (100,125,150,175,200,...). On a VM the recommendation is 100%, so step 2 is
# 150%. The [DPI] assertion below is what actually proves it took.
function Set-Scale([double]$want) {
    $steps = @{ 1.0 = 0; 1.25 = 1; 1.5 = 2; 1.75 = 3; 2.0 = 4 }
    [void][OdW]::SystemParametersInfo(0x009F, $steps[$want], [IntPtr]::Zero, 1)
    Start-Sleep -Seconds 3
}

$res = Set-Resolution
Write-Host "desktop: $res"

$Points = @(@(80, 300), @(300, 600), @(1000, 400), @(200, 150), @(900, 650))
$Tol = 1.5
$fail = 0; $checks = 0

$Legs = @(
    @{ Name = "win100";  Scale = 1.0; Full = $false },
    @{ Name = "full100"; Scale = 1.0; Full = $true  },
    @{ Name = "win125";  Scale = 1.25; Full = $false },
    @{ Name = "full125"; Scale = 1.25; Full = $true  }
)

# A literal prefix, not -like: in a -like pattern "[DPI]" is a character class,
# so "[DPI]*" matched "Data directory overridden..." and "[POINTER]*" matched
# every "INFO:" line -- the probe read raylib's log as the game's answers and
# failed every leg on lines that were never pointer reports.
function Read-Lines($log, $tag) {
    if (-not (Test-Path $log)) { return @() }
    return @(Get-Content -LiteralPath $log -ErrorAction SilentlyContinue | Where-Object { $_.StartsWith($tag) })
}
# The digits and dots between the first "scale=" (any case) that has some and a
# comma after them, or -1.
function Get-Scale($s) {
    if (-not $s) { return -1 }
    $s = [string]$s
    $i = $s.IndexOf("scale=", [StringComparison]::OrdinalIgnoreCase)
    while ($i -ge 0) {
        $j = $i + 6; $k = $j
        while ($k -lt $s.Length -and "0123456789.".IndexOf($s[$k]) -ge 0) { $k++ }
        if ($k -gt $j -and $k -lt $s.Length -and $s[$k] -eq [char]',') { return [double]$s.Substring($j, $k - $j) }
        $i = $s.IndexOf("scale=", $i + 1, [StringComparison]::OrdinalIgnoreCase)
    }
    return -1
}
function Parse-Kv($line) {
    $kv = @{}
    # Split on each whitespace character: the empty pieces between a run of
    # them have no "=" and are skipped, as before.
    foreach ($t in ([string]$line).Split([char[]]@(' ', "`t", "`r", "`n", "`f", "`v"))) { $p = $t.Split([char[]]@('='), 2); if ($p.Count -eq 2) { $kv[$p[0]] = $p[1] } }
    return $kv
}

foreach ($leg in $Legs) {
    $name = $leg.Name
    Set-Scale $leg.Scale

    $tmp = Join-Path ([IO.Path]::GetTempPath()) ("odptr_" + [Guid]::NewGuid().ToString("N"))
    New-Item -ItemType Directory -Path $tmp | Out-Null
    Copy-Item -Recurse -Path (Join-Path $Data "*") -Destination $tmp
    if ($leg.Full) {
        # On desktop the UI scale is the player's own setting, so the
        # fullscreen legs raise it to get ui > 1.
        Set-Content -LiteralPath (Join-Path $tmp "config.json") -Value "{`n  `"fullscreen`": true,`n  `"uiScale`": 1.5`n}" -Encoding ascii
    }
    $log = Join-Path $tmp "probe.log"

    $env:OD_POINTER_PROBE = "1"; $env:OD_DPI_PROBE = "1"; $env:OD_DATA_DIR = "$tmp\"
    $proc = Start-Process -FilePath $Game -PassThru -RedirectStandardOutput $log -RedirectStandardError "$log.err" `
        -WorkingDirectory (Split-Path -Parent $Game)

    $hwnd = [IntPtr]::Zero
    $t0 = Get-Date
    while (((Get-Date) - $t0).TotalSeconds -lt 90 -and $hwnd -eq [IntPtr]::Zero -and -not $proc.HasExited) {
        Start-Sleep -Milliseconds 500; $proc.Refresh(); $hwnd = $proc.MainWindowHandle
    }
    if ($hwnd -eq [IntPtr]::Zero) {
        Write-Host "  FAIL ${name}: no game window appeared"
        Get-Content -LiteralPath $log -Tail 20 -ErrorAction SilentlyContinue; Get-Content -LiteralPath "$log.err" -Tail 20 -ErrorAction SilentlyContinue
        $fail++; if (-not $proc.HasExited) { $proc.Kill() }; continue
    }

    function Geometry {
        $r = New-Object OdW+RECT; [void][OdW]::GetClientRect($hwnd, [ref]$r)
        $o = New-Object OdW+POINT; [void][OdW]::ClientToScreen($hwnd, [ref]$o)
        return @{ X = $o.X; Y = $o.Y; W = $r.R - $r.L; H = $r.B - $r.T }
    }
    function Click([int]$cx, [int]$cy) {
        $g = Geometry
        [void][OdW]::ShowWindow($hwnd, 5); [void][OdW]::SetForegroundWindow($hwnd)
        [void][OdW]::SetCursorPos($g.X + $cx, $g.Y + $cy); Start-Sleep -Milliseconds 150
        [OdW]::mouse_event(0x0002, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 200
        [OdW]::mouse_event(0x0004, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 300
    }

    # Wait for the main loop: click a harmless spot until it answers.
    $t0 = Get-Date
    while ((Read-Lines $log "[POINTER]").Count -eq 0 -and ((Get-Date) - $t0).TotalSeconds -lt 120 -and -not $proc.HasExited) {
        Click 80 300
    }
    if ((Read-Lines $log "[POINTER]").Count -eq 0) {
        Write-Host "  FAIL ${name}: the game never logged a [POINTER] line"
        Get-Content -LiteralPath $log -Tail 20 -ErrorAction SilentlyContinue
        $fail++; if (-not $proc.HasExited) { $proc.Kill() }; continue
    }
    # Again now the loop runs: a fullscreen switch happens after the window maps.
    $g = Geometry

    # The leg must be what it says it is, or it proves nothing.
    $dpi = (Read-Lines $log "[DPI]") | Select-Object -First 1
    $gotScale = Get-Scale $dpi
    $checks++
    if ([Math]::Abs($gotScale - $leg.Scale) -lt 0.01) {
        Write-Host "  ok   ${name}: content scale $gotScale, client $($g.W)x$($g.H)  $dpi"
    } else {
        Write-Host "  FAIL ${name}: asked for content scale $($leg.Scale), the game reports '$gotScale' (system dpi $([OdW]::GetDpiForSystem()))  $dpi"
        $fail++
    }
    if ($leg.Full) {
        # @(...) around the call: a function that returns a ONE-element array
        # hands back the bare string, and [-1] of a string is its last
        # character -- with only the warm-up line logged, every fullscreen leg
        # parsed one character and read ui '0'.
        $kvLast = Parse-Kv (@(Read-Lines $log "[POINTER]")[-1])
        $ui = [double]$kvLast["ui"]
        $checks++
        if ($ui -gt 1.05) { Write-Host "  ok   ${name}: client $($g.W)x$($g.H), ui scale $ui" }
        else { Write-Host "  FAIL ${name}: expected ui > 1 in fullscreen, got $($g.W)x$($g.H) ui '$ui'"; $fail++ }
    }

    foreach ($p in $Points) {
        # Points are given against a 1280x720 reference, scaled into this window.
        $px = [int]($p[0] * $g.W / 1280); $py = [int]($p[1] * $g.H / 720)
        $before = (Read-Lines $log "[POINTER]").Count
        # Up to three clicks, each given two seconds to be reported: a busy
        # frame (a screen the previous click opened) can outlast one check.
        for ($k = 0; $k -lt 3; $k++) {
            Click $px $py
            $tw = Get-Date
            while ((Read-Lines $log "[POINTER]").Count -le $before -and ((Get-Date) - $tw).TotalSeconds -lt 2) {
                Start-Sleep -Milliseconds 100
            }
            if ((Read-Lines $log "[POINTER]").Count -gt $before) { break }
        }
        $checks++
        $lines = @(Read-Lines $log "[POINTER]")
        if ($lines.Count -le $before) { Write-Host "  FAIL $name win ($px,$py): no [POINTER] line"; $fail++; continue }
        $line = $lines[-1]
        $kv = Parse-Kv $line
        $gx0, $gy0 = ([string]$kv["got"]).Split(','); $rw, $rh = ([string]$kv["render"]).Split([char[]]@('x', 'X'))
        $ui = [double]$kv["ui"]
        $ex = $px * [double]$rw / $g.W; $ey = $py * [double]$rh / $g.H
        $gx = [double]$gx0 * $ui; $gy = [double]$gy0 * $ui
        $ok = ([Math]::Abs($gx - $ex) -le $Tol) -and ([Math]::Abs($gy - $ey) -le $Tol)
        if (-not $ok) { $fail++ }
        $v = if ($ok) { "ok  " } else { "FAIL" }
        Write-Host ("  {0} {1} win ({2},{3}) -> expected ({4:F1},{5:F1}) game ({6:F1},{7:F1})  {8}" -f $v, $name, $px, $py, $ex, $ey, $gx, $gy, $line)
    }

    if (-not $proc.HasExited) { $proc.Kill(); Start-Sleep -Seconds 1 }
    Remove-Item -Recurse -Force -LiteralPath $tmp -ErrorAction SilentlyContinue
}

Set-Scale 1.0
Write-Host "$checks check(s), $fail failure(s)"
if ($fail -ne 0 -or $checks -eq 0) { exit 1 }
exit 0
