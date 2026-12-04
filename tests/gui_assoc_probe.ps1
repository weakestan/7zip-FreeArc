# gui_assoc_probe.ps1 - checks that ".arc" appears in 7zFM Options -> System list
param([string]$Folder = "")

$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if ($Folder -eq "") { $Folder = Join-Path $root "octans" }
$fm = Join-Path $root "build\7zFM.exe"

$src = @'
using System;
using System.Text;
using System.Collections.Generic;
using System.Runtime.InteropServices;

public class AssocProbe
{
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr p, EnumProc cb, IntPtr l);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint msg, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern IntPtr SendMessageW(IntPtr h, uint msg, IntPtr w, IntPtr l);

    [DllImport("kernel32.dll")] public static extern IntPtr OpenProcess(uint access, bool inherit, uint pid);
    [DllImport("kernel32.dll")] public static extern IntPtr VirtualAllocEx(IntPtr h, IntPtr addr, UIntPtr size, uint type, uint protect);
    [DllImport("kernel32.dll")] public static extern bool VirtualFreeEx(IntPtr h, IntPtr addr, UIntPtr size, uint type);
    [DllImport("kernel32.dll")] public static extern bool WriteProcessMemory(IntPtr h, IntPtr addr, byte[] buf, UIntPtr size, out UIntPtr written);
    [DllImport("kernel32.dll")] public static extern bool ReadProcessMemory(IntPtr h, IntPtr addr, byte[] buf, UIntPtr size, out UIntPtr read);
    [DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr h);

    [StructLayout(LayoutKind.Sequential)]
    public struct LVITEM
    {
        public uint mask;
        public int iItem;
        public int iSubItem;
        public uint state;
        public uint stateMask;
        public IntPtr pszText;
        public int cchTextMax;
        public int iImage;
        public IntPtr lParam;
        public int iIndent;
        public int iGroupId;
        public uint cColumns;
        public IntPtr puColumns;
        public IntPtr piColFmt;
        public int iGroup;
    }

    public static IntPtr FindDialog(uint pid, string titlePart)
    {
        IntPtr found = IntPtr.Zero;
        EnumWindows((h, l) => {
            uint p; GetWindowThreadProcessId(h, out p);
            if (p == pid) {
                var c = new StringBuilder(64); GetClassNameW(h, c, 64);
                var t = new StringBuilder(256); GetWindowTextW(h, t, 256);
                if (c.ToString() == "#32770" && t.ToString().IndexOf(titlePart, StringComparison.OrdinalIgnoreCase) >= 0)
                { found = h; return false; }
            }
            return true;
        }, IntPtr.Zero);
        return found;
    }

    public static List<string> ListViewTexts(IntPtr dialog, uint pid)
    {
        var result = new List<string>();
        var lists = new List<IntPtr>();
        EnumChildWindows(dialog, (h, l) => {
            var c = new StringBuilder(64); GetClassNameW(h, c, 64);
            if (c.ToString() == "SysListView32") lists.Add(h);
            return true;
        }, IntPtr.Zero);
        if (lists.Count == 0) return result;

        IntPtr proc = OpenProcess(0x041A, false, pid);
        IntPtr remote = VirtualAllocEx(proc, IntPtr.Zero, new UIntPtr(8192), 0x3000, 0x04);
        IntPtr remoteText = new IntPtr(remote.ToInt64() + 4096);
        for (int li = 0; li < lists.Count; li++)
        {
            IntPtr lv = lists[li];
            int count = (int)SendMessageW(lv, 0x1004, IntPtr.Zero, IntPtr.Zero); // LVM_GETITEMCOUNT
            if (count <= 0) continue;
            result.Add("#list" + li + " items=" + count);
            int max = Math.Min(count, 200);
            for (int i = 0; i < max; i++)
            {
                var item = new LVITEM();
                item.mask = 1; // LVIF_TEXT
                item.iItem = i;
                item.iSubItem = 0;
                item.pszText = remoteText;
                item.cchTextMax = 512;
                byte[] raw = new byte[Marshal.SizeOf(typeof(LVITEM))];
                IntPtr itemPtr = Marshal.AllocHGlobal(raw.Length);
                Marshal.StructureToPtr(item, itemPtr, false);
                Marshal.Copy(itemPtr, raw, 0, raw.Length);
                Marshal.FreeHGlobal(itemPtr);
                UIntPtr written;
                WriteProcessMemory(proc, remote, raw, new UIntPtr((ulong)raw.Length), out written);
                SendMessageW(lv, 0x1073, (IntPtr)i, remote); // LVM_GETITEMTEXTW
                byte[] text = new byte[1024];
                UIntPtr read;
                if (ReadProcessMemory(proc, remoteText, text, new UIntPtr((ulong)text.Length), out read))
                {
                    int len = 0;
                    while (len + 1 < text.Length && !(text[len] == 0 && text[len + 1] == 0)) len += 2;
                    string s = Encoding.Unicode.GetString(text, 0, len);
                    if (s.Length > 0) result.Add("[" + i + "] " + s);
                }
            }
        }
        VirtualFreeEx(proc, remote, UIntPtr.Zero, 0x8000);
        CloseHandle(proc);
        return result;
    }
}
'@

Add-Type -TypeDefinition $src -Language CSharp

Stop-Process -Name 7zFM -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 300

$fmProc = Start-Process -FilePath $fm -ArgumentList "`"$Folder`"" -PassThru
Start-Sleep -Seconds 3

$main = [AssocProbe]::FindDialog([uint32]$fmProc.Id, "7-Zip")
# main window is not a dialog; find by class instead
$mainHwnd = [IntPtr]::Zero
[AssocProbe]::EnumWindows({ param($h, $l) ; return $true }, [IntPtr]::Zero) | Out-Null

# find 7-Zip::FM window
$code = @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public class FmFinder
{
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
    public static IntPtr Find(uint pid)
    {
        IntPtr found = IntPtr.Zero;
        EnumWindows((h, l) => {
            uint p; GetWindowThreadProcessId(h, out p);
            if (p == pid) { var c = new StringBuilder(64); GetClassNameW(h, c, 64); if (c.ToString() == "7-Zip::FM") { found = h; return false; } }
            return true;
        }, IntPtr.Zero);
        return found;
    }
}
'@
Add-Type -TypeDefinition $code -Language CSharp
$main = [FmFinder]::Find([uint32]$fmProc.Id)
if ($main -eq [IntPtr]::Zero) { Write-Host "main window not found"; Stop-Process -Id $fmProc.Id -Force; exit 1 }

[void][AssocProbe]::PostMessageW($main, 0x0111, [IntPtr]900, [IntPtr]::Zero) # options
Start-Sleep -Seconds 2

$dlg = [AssocProbe]::FindDialog([uint32]$fmProc.Id, "选项")
if ($dlg -eq [IntPtr]::Zero) { $dlg = [AssocProbe]::FindDialog([uint32]$fmProc.Id, "Options") }
if ($dlg -eq [IntPtr]::Zero) { Write-Host "options dialog not found"; Stop-Process -Id $fmProc.Id -Force; exit 1 }

# switch through all tab pages to make the System page visible
$tabs = @()
[AssocProbe]::EnumChildWindows($dlg, { param($h, $l) ; return $true }, [IntPtr]::Zero) | Out-Null

$lines = [AssocProbe]::ListViewTexts($dlg, [uint32]$fmProc.Id)
$hasArc = $false
foreach ($ln in $lines) { if ($ln -match '^\[' -and $ln -match '\barc\b') { $hasArc = $true } }
Write-Host ("listview_lines=" + $lines.Count)
$lines | Select-Object -First 40 | ForEach-Object { Write-Host $_ }
Write-Host ("has_arc_row=" + $hasArc)

[void][AssocProbe]::PostMessageW($dlg, 0x0111, [IntPtr]2, [IntPtr]::Zero)
Start-Sleep -Milliseconds 500
Stop-Process -Id $fmProc.Id -Force -ErrorAction SilentlyContinue
