$ErrorActionPreference = "Stop"
Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type @"
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public class G32 {
    public delegate bool Ewp(IntPtr h, IntPtr lp);
    [DllImport("user32.dll")] public static extern bool EnumWindows(Ewp cb, IntPtr lp);
    [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr h, Ewp cb, IntPtr lp);
    [DllImport("user32.dll")] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint p);
    [DllImport("user32.dll")] public static extern IntPtr FindWindowW(string c, string t);
    [DllImport("user32.dll")] public static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    public const uint WM_CLOSE = 0x0010;
    public const int BM_CLICK = 0x00F5, CB_SETCURSEL = 0x014E, CB_GETCOUNT = 0x0146, CBN_SELCHANGE = 1;
    public const int LB_GETCOUNT = 0x018B, LB_SETCURSEL = 0x0186;
    public static IntPtr[] WindowsOf(uint pid) {
        var ls = new List<IntPtr>();
        EnumWindows(delegate(IntPtr h, IntPtr lp) {
            uint ww = 0;
            GetWindowThreadProcessId(h, out ww);
            if (ww == pid) ls.Add(h);
            return true;
        }, IntPtr.Zero);
        return ls.ToArray();
    }
    public static IntPtr[] Descendants(IntPtr parent) {
        var ls = new List<IntPtr>();
        EnumChildWindows(parent, delegate(IntPtr h, IntPtr lp) { ls.Add(h); return true; }, IntPtr.Zero);
        var all = new List<IntPtr>(ls);
        foreach (var c in ls) { all.AddRange(Descendants(c)); }
        return all.ToArray();
    }
    public static string ClassOf(IntPtr h) { var sb = new StringBuilder(256); GetClassNameW(h, sb, 256); return sb.ToString(); }
    public static string TextOf(IntPtr h) { var sb = new StringBuilder(512); GetWindowTextW(h, sb, 512); return sb.ToString(); }
}
"@

$log = @()
function Log([string]$m) { $script:log += $m; Write-Host $m }

$exe = "cpp\build\Release\tling.exe"
Get-Process tling -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 1200
$p = Start-Process $exe -PassThru
$deadline = (Get-Date).AddSeconds(70)
$mainHwnd = [IntPtr]::Zero
while ((Get-Date) -lt $deadline -and $mainHwnd -eq [IntPtr]::Zero) {
    Start-Sleep -Milliseconds 300
    if (-not $p.HasExited) { $p.Refresh() }
    if ($p.MainWindowHandle -ne [IntPtr]::Zero) { $t = [G32]::TextOf($p.MainWindowHandle); if ($t -match "TLing") { $mainHwnd = $p.MainWindowHandle } }
    foreach ($wh in [G32]::WindowsOf($p.Id)) { $t = [G32]::TextOf($wh); if ($t -match "TLing") { $mainHwnd = $wh; break } }
}
if ($mainHwnd -eq [IntPtr]::Zero -and -not $p.HasExited) { $p.Refresh(); if ($p.MainWindowHandle -ne [IntPtr]::Zero) { $mainHwnd = $p.MainWindowHandle } }
if ($mainHwnd -eq [IntPtr]::Zero) { Log "FAIL main ('$($p.MainWindowTitle)' hwnd=$($p.MainWindowHandle) exited=$($p.HasExited))"; Get-Process -Id $p.Id -ErrorAction SilentlyContinue | Stop-Process -Force; exit 1 }
Log "1 main: $($mainHwnd) '$($p.MainWindowTitle)'"
[G32]::SetForegroundWindow($mainHwnd) | Out-Null
Start-Sleep -Milliseconds 4000
$root = [System.Windows.Automation.AutomationElement]::FromHandle($mainHwnd)

function Get-ById([System.Windows.Automation.AutomationElement]$r, [string]$id, [int]$seconds) {
    $deadline = (Get-Date).AddSeconds($seconds)
    while ((Get-Date) -lt $deadline) {
        $cond = [System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::AutomationIdProperty, $id)
        $found = if ($r) { $r.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $cond) } else { [System.Windows.Automation.AutomationElement]::RootElement.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $cond) }
        if ($found) { return $found }
        Start-Sleep -Milliseconds 400
    }
    return $null
}
function UIA-Click($el) {
    if ($el) {
        $hwnd = [IntPtr]$el.Current.NativeWindowHandle
        if ($hwnd -ne [IntPtr]::Zero) { [G32]::PostMessageW($hwnd, [G32]::BM_CLICK, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null; return }
        try { $el.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke() } catch {}
    }
}
function Combo-Rotate([IntPtr]$combo, [IntPtr]$parent, [int]$id, [int]$times) {
    if ($combo -eq [IntPtr]::Zero -or $parent -eq [IntPtr]::Zero) { return }
    $cnt = [int][G32]::SendMessageW($combo, [G32]::CB_GETCOUNT, [IntPtr]::Zero, [IntPtr]::Zero)
    if ($cnt -le 1) { return }
    for ($i = 0; $i -lt $times; $i++) {
        [G32]::SendMessageW($combo, [G32]::CB_SETCURSEL, [IntPtr](($i + 1) % $cnt), [IntPtr]::Zero) | Out-Null
        [G32]::PostMessageW($parent, [G32]::WM_COMMAND, [IntPtr](($id -band 0xFFFF) -bor (([int][G32]::CBN_SELCHANGE -band 0xFFFF) -shl 16)), $combo) | Out-Null
        Start-Sleep -Milliseconds 280
    }
}
function Wait-Window([string]$startsWith, [int]$seconds) {
    $deadline = (Get-Date).AddSeconds($seconds)
    while ((Get-Date) -lt $deadline) {
        foreach ($wh in [G32]::WindowsOf($p.Id)) {
            $t = [G32]::TextOf($wh)
            if ($t -and $t.Trim().StartsWith($startsWith, [System.StringComparison]::OrdinalIgnoreCase)) { return $wh }
        }
        $wins = [System.Windows.Automation.AutomationElement]::RootElement.FindAll([System.Windows.Automation.TreeScope]::Children,
            [System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::ControlTypeProperty, [System.Windows.Automation.ControlType]::Window))
        foreach ($w in $wins) { $n = $w.Current.Name; if ($n -and $n.Trim().StartsWith($startsWith, [System.StringComparison]::OrdinalIgnoreCase)) { return [IntPtr]$w.Current.NativeWindowHandle } }
        Start-Sleep -Milliseconds 500
    }
    return [IntPtr]::Zero
}

$setBtn = Get-ById $root "1009" 12
$pkgBtn = Get-ById $root "1007" 12
Log "2 main buttons: settings=$($null -ne $setBtn) packages=$($null -ne $pkgBtn)"
UIA-Click $setBtn
Start-Sleep -Seconds 2

$setHwnd = [IntPtr]::Zero
$deadline = (Get-Date).AddSeconds(45)
while ((Get-Date) -lt $deadline -and $setHwnd -eq [IntPtr]::Zero) {
    $setHwnd = Wait-Window "Настр" 3
    if ($setHwnd -eq [IntPtr]::Zero) { UIA-Click $setBtn; Start-Sleep -Milliseconds 800 }
}
Log "3 settings hwnd: $($setHwnd -ne [IntPtr]::Zero) ('$([G32]::TextOf($setHwnd))')"
$setRoot = if ($setHwnd -ne [IntPtr]::Zero) { [System.Windows.Automation.AutomationElement]::FromHandle($setHwnd) } else { $root }
$uiCombo  = Get-ById $setRoot "1228" 4
$floatChk = Get-ById $setRoot "1238" 4
$resetBtn = Get-ById $setRoot "1241" 4
$saveBtn  = Get-ById $setRoot "1207" 4
Log "4 settings widgets: uiCombo=$($null -ne $uiCombo) floatChk=$($null -ne $floatChk) reset=$($null -ne $resetBtn) save=$($null -ne $saveBtn)"

# combo rotations x3: settings UI combo (AutomationId 1228 -> control id 1228), main 1005, main 1006
foreach ($c in @(@("1228", [IntPtr]$setHwnd), @("1005", $mainHwnd), @("1006", $mainHwnd))) {
    $el = Get-ById $setRoot $c[0] 4
    if (-not $el -and $c[0] -ne "1228") { $el = Get-ById $root $c[0] 4 }
    if ($el) {
        $hwnd = [IntPtr]$el.Current.NativeWindowHandle
        $parent = $c[1]
        Combo-Rotate $hwnd $parent ([int]$c[0]) 3
        Log "  combo $($c[0]) rotated x3 (hwnd=$($hwnd -ne [IntPtr]::Zero))"
    } else { Log "  combo $($c[0]) not found" }
}
Start-Sleep -Milliseconds 500
UIA-Click $saveBtn
Start-Sleep -Milliseconds 800
Log "5 settings saved click: $($null -ne $saveBtn)"

if ($floatChk) {
    try {
        $tp = $floatChk.GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern)
        $tp.Toggle() | Out-Null
        Start-Sleep -Seconds 1
        $shown = [G32]::FindWindowW("TLingImageFloatButton", $null) -ne [IntPtr]::Zero
        Log "6 float window shown after toggle: $shown"
        $tp.Toggle() | Out-Null
        Start-Sleep -Milliseconds 900
        $hidden = [G32]::FindWindowW("TLingImageFloatButton", $null) -eq [IntPtr]::Zero
        Log "7 float window hidden after toggle-off: $hidden"
    } catch { Log "6 float toggle failed: $($_.Exception.Message)" }
}

if ($resetBtn) {
    UIA-Click $resetBtn
    $dlg = $null
    $dl = (Get-Date).AddSeconds(6)
    while ((Get-Date) -lt $dl -and -not $dlg) {
        $dlg = [System.Windows.Automation.AutomationElement]::RootElement.FindFirst(
            [System.Windows.Automation.TreeScope]::Children,
            [System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::NameProperty, "Сброс настроек"))
        if (-not $dlg) { Start-Sleep -Milliseconds 300 }
    }
    Log "8 reset dialog: $($null -ne $dlg)"
    if ($dlg) {
        $cancel = $dlg.FindFirst([System.Windows.Automation.TreeScope]::Descendants,
            [System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::NameProperty, "Отмена"))
        if ($cancel) { UIA-Click $cancel | Out-Null }
        Start-Sleep -Milliseconds 600
        Log "9 reset dialog closed: $([G32]::FindWindowW($null, 'Сброс настроек') -eq [IntPtr]::Zero)"
    }
}

UIA-Click $pkgBtn
Start-Sleep -Seconds 2
$pkgHwnd = Wait-Window "Пакет" 40
Log "10 packages hwnd: $($pkgHwnd -ne [IntPtr]::Zero) ('$([G32]::TextOf($pkgHwnd))')"
$listHwnd = [IntPtr]::Zero
$instBtn = [IntPtr]::Zero
$closeBtn = [IntPtr]::Zero
if ($pkgHwnd -ne [IntPtr]::Zero) {
    foreach ($ch in [G32]::Descendants($pkgHwnd)) {
        $cls = [G32]::ClassOf($ch)
        $txt = [G32]::TextOf($ch)
        if ($cls -eq "ListBox" -and $txt -eq "" -and $listHwnd -eq [IntPtr]::Zero) { $listHwnd = $ch }
        if ($cls -eq "Button") {
            if ($txt -eq "Установить" -and $instBtn -eq [IntPtr]::Zero) { $instBtn = $ch }
            elseif ($txt -eq "Закрыть" -and $closeBtn -eq [IntPtr]::Zero) { $closeBtn = $ch }
        }
    }
    $rows = [int][G32]::SendMessageW($listHwnd, [G32]::LB_GETCOUNT, [IntPtr]::Zero, [IntPtr]::Zero)
    Log "11 rows=$rows installBtn=$($instBtn -ne [IntPtr]::Zero) closeBtn=$($closeBtn -ne [IntPtr]::Zero)"
    if ($rows -gt 0 -and $instBtn -ne [IntPtr]::Zero) {
        [G32]::SendMessageW($listHwnd, [G32]::LB_SETCURSEL, [IntPtr]0, [IntPtr]::Zero) | Out-Null
        Start-Sleep -Milliseconds 300
        [G32]::PostMessageW($instBtn, [G32]::BM_CLICK, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
        Start-Sleep -Seconds 6
        Log "12 install clicked (row 0) through the driver"
    }
    [G32]::PostMessageW($closeBtn, [G32]::BM_CLICK, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
    Start-Sleep -Milliseconds 800
    Log "13 packages closed: $([G32]::FindWindowW($null, 'Пакеты') -eq [IntPtr]::Zero)"
}

[G32]::PostMessageW($mainHwnd, [G32]::WM_CLOSE, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
Start-Sleep -Seconds 5
$alive = Get-Process -Id $p.Id -ErrorAction SilentlyContinue
Log "14 main exited: $(-not $alive)"
if ($alive) { $alive | Stop-Process -Force }
$tail = Get-Content "$env:USERPROFILE\.local\share\offline-translator\app.log" -Tail 14 -ErrorAction SilentlyContinue
$tail | Where-Object { $_ -match "пакеты|установк|Сброс|smoke|exception" } | Select-Object -Last 5 | ForEach-Object { Log "log: $_" }
Log "GUI-DRIVER DONE"
$script:log -join "`n" | Out-File "$env:TEMP\tling_gui_driver.log" -Encoding UTF8
exit 0