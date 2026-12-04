# gui_dialog_probe2.ps1 - checks the 7zG compress dialog for ARC encryption UI
param([string]$Folder = "")

$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if ($Folder -eq "") { $Folder = Join-Path $root "octans" }
$g7 = Join-Path $root "build\7zG.exe"
if (-not (Test-Path $g7)) { throw "7zG.exe not found" }

$src = @'
using System;
using System.Text;
using System.Runtime.InteropServices;

public class DlgProbeX
{
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern IntPtr SendMessageW(IntPtr h, uint msg, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
    [DllImport("user32.dll")] public static extern int GetWindowLongW(IntPtr h, int index);

    public static IntPtr FindDialog(uint pid)
    {
        IntPtr found = IntPtr.Zero;
        EnumWindows((h, l) => {
            uint p; GetWindowThreadProcessId(h, out p);
            if (p == pid) {
                var c = new StringBuilder(64); GetClassNameW(h, c, 64);
                var t = new StringBuilder(256); GetWindowTextW(h, t, 256);
                string s = t.ToString();
                if (c.ToString() == "#32770" && (s.IndexOf("压缩", StringComparison.OrdinalIgnoreCase) >= 0 || s.IndexOf("Archive", StringComparison.OrdinalIgnoreCase) >= 0))
                { found = h; return false; }
            }
            return true;
        }, IntPtr.Zero);
        return found;
    }

    public static string Info(IntPtr dlg)
    {
        int fmtCount = (int)SendMessageW(GetDlgItem(dlg, 104), 0x0146, IntPtr.Zero, IntPtr.Zero);
        int encCount = (int)SendMessageW(GetDlgItem(dlg, 122), 0x0146, IntPtr.Zero, IntPtr.Zero);
        int passStyle = GetWindowLongW(GetDlgItem(dlg, 120), -16);
        int encNameStyle = GetWindowLongW(GetDlgItem(dlg, 4016), -16);
        return "formats=" + fmtCount + " encryption_methods=" + encCount
            + " password_visible=" + ((passStyle & 0x10000000) != 0)
            + " encnames_visible=" + ((encNameStyle & 0x10000000) != 0);
    }
}
'@

Add-Type -TypeDefinition $src -Language CSharp

Stop-Process -Name 7zFM,7zG -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 300

$arc = Join-Path $root "tests\_probe.arc"
Remove-Item -Force $arc -ErrorAction SilentlyContinue
$g = Start-Process -FilePath $g7 -ArgumentList @("a", $arc, $Folder, "-tarc", "-ad", "-y") -PassThru
Start-Sleep -Seconds 3

$dlg = [IntPtr]::Zero
for ($k = 0; $k -lt 12 -and $dlg -eq [IntPtr]::Zero; $k++) {
    $dlg = [DlgProbeX]::FindDialog([uint32]$g.Id)
    if ($dlg -eq [IntPtr]::Zero) { Start-Sleep -Milliseconds 500 }
}
if ($dlg -eq [IntPtr]::Zero) { Write-Host "dialog not found"; Stop-Process -Id $g.Id -Force; Remove-Item -Force $arc -ErrorAction SilentlyContinue; exit 1 }

Write-Host ([DlgProbeX]::Info($dlg))

[void][DlgProbeX]::SendMessageW($dlg, 0x0111, [IntPtr]2, [IntPtr]::Zero)
Start-Sleep -Milliseconds 500
Stop-Process -Id $g.Id -Force -ErrorAction SilentlyContinue
Remove-Item -Force $arc -ErrorAction SilentlyContinue
