# gui_probe.ps1 - inspect a running 7-Zip GUI process (menus/dialog texts)
# Usage:
#   .\tests\gui_probe.ps1 -ProcessName 7zFM -CommandId 961
# Command IDs: 900 = Options, 961 = About

param(
    [string]$ProcessName = "7zFM",
    [int]$CommandId = 0
)

$src = @'
using System;
using System.Text;
using System.Collections.Generic;
using System.Runtime.InteropServices;

public class GuiProbe
{
    public delegate bool EnumProc(IntPtr h, IntPtr l);

    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr h, EnumProc cb, IntPtr l);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern IntPtr GetMenu(IntPtr h);
    [DllImport("user32.dll")] public static extern int GetMenuItemCount(IntPtr m);
    [DllImport("user32.dll")] public static extern IntPtr GetSubMenu(IntPtr m, int pos);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetMenuStringW(IntPtr m, uint id, StringBuilder s, int n, uint flags);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint msg, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern IntPtr SendMessageW(IntPtr h, uint msg, IntPtr w, IntPtr l);

    public static IntPtr FindMain(uint pid0, string cls)
    {
        IntPtr found = IntPtr.Zero;
        EnumWindows((h, l) => {
            uint pid; GetWindowThreadProcessId(h, out pid);
            if (pid == pid0) {
                var c = new StringBuilder(128); GetClassNameW(h, c, 128);
                if (c.ToString() == cls) { found = h; return false; }
            }
            return true;
        }, IntPtr.Zero);
        return found;
    }

    public static List<string> DumpMenus(uint pid0)
    {
        var res = new List<string>();
        EnumWindows((h, l) => {
            uint pid; GetWindowThreadProcessId(h, out pid);
            if (pid == pid0) {
                IntPtr m = GetMenu(h);
                if (m != IntPtr.Zero) {
                    int n = GetMenuItemCount(m);
                    for (int i = 0; i < n; i++) {
                        var sb = new StringBuilder(256);
                        GetMenuStringW(m, (uint)i, sb, 256, 0x400);
                        res.Add("MENU[" + i + "] = " + sb);
                        IntPtr sub = GetSubMenu(m, i);
                        if (sub != IntPtr.Zero) {
                            int sn = GetMenuItemCount(sub);
                            for (int j = 0; j < sn && j < 40; j++) {
                                var ss = new StringBuilder(256);
                                GetMenuStringW(sub, (uint)j, ss, 256, 0x400);
                                if (ss.Length > 0) res.Add("   " + ss);
                            }
                        }
                    }
                }
            }
            return true;
        }, IntPtr.Zero);
        return res;
    }

    public static List<string> DumpDialogs(uint pid0)
    {
        var res = new List<string>();
        EnumWindows((h, l) => {
            uint pid; GetWindowThreadProcessId(h, out pid);
            if (pid == pid0) {
                var c = new StringBuilder(256); GetClassNameW(h, c, 256);
                var t = new StringBuilder(512); GetWindowTextW(h, t, 512);
                if (c.ToString() == "#32770" && t.Length > 0) res.Add("DIALOG [" + t + "]");
                if (c.ToString() == "SysListView32") {
                    IntPtr cnt = SendMessageW(h, 0x1004, IntPtr.Zero, IntPtr.Zero);
                    res.Add("LISTVIEW items=" + cnt);
                }
                EnumChildWindows(h, (ch, cl) => {
                    var ct = new StringBuilder(512); GetWindowTextW(ch, ct, 512);
                    var cc = new StringBuilder(256); GetClassNameW(ch, cc, 256);
                    string cls = cc.ToString();
                    if (ct.Length > 0 && (cls == "Button" || cls == "Static" || cls == "SysTabControl32" || cls == "msctls_statusbar32"))
                        res.Add("   " + cls + " [" + ct + "]");
                    return true;
                }, IntPtr.Zero);
            }
            return true;
        }, IntPtr.Zero);
        return res;
    }
}
'@

Add-Type -TypeDefinition $src -Language CSharp

$proc = Get-Process -Name $ProcessName -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $proc) { Write-Host "process '$ProcessName' is not running"; exit 1 }

Write-Host "PID=$($proc.Id) responding=$($proc.Responding)"

if ($CommandId -ne 0) {
    $main = [GuiProbe]::FindMain([uint32]$proc.Id, "7-Zip::FM")
    if ($main -eq [IntPtr]::Zero) { Write-Host "main window not found"; exit 1 }
    [GuiProbe]::PostMessageW($main, 0x111, [IntPtr]$CommandId, [IntPtr]::Zero) | Out-Null
    Start-Sleep -Seconds 2
}

Write-Host "--- menus ---"
[GuiProbe]::DumpMenus([uint32]$proc.Id) | Select-Object -First 40
Write-Host "--- dialogs / controls ---"
[GuiProbe]::DumpDialogs([uint32]$proc.Id) | Select-Object -First 30
