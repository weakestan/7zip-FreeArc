# dll_formats.ps1 - list formats and their flags from a 7z.dll
param([string]$Dll = "")

$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if ($Dll -eq "") { $Dll = Join-Path $root "build\7z.dll" }
if (-not (Test-Path $Dll)) { throw "dll not found: $Dll" }

$src = @'
using System;
using System.Runtime.InteropServices;

[StructLayout(LayoutKind.Explicit, Size = 24)]
public struct Pv
{
    [FieldOffset(0)] public ushort vt;
    [FieldOffset(8)] public IntPtr bstrVal;
    [FieldOffset(8)] public short boolVal;
    [FieldOffset(8)] public uint uintVal;
}

public class FmtList
{
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr LoadLibraryW(string p);
    [DllImport("kernel32.dll")] public static extern IntPtr GetProcAddress(IntPtr h, string n);
    [DllImport("kernel32.dll")] public static extern bool FreeLibrary(IntPtr h);
    [DllImport("oleaut32.dll")] public static extern void SysFreeString(IntPtr b);

    delegate int FnGetNum(out uint n);
    delegate int FnGetProp2(uint index, uint propId, out Pv pv);

    public static string Dump(string path)
    {
        IntPtr h = LoadLibraryW(path);
        if (h == IntPtr.Zero) return "load failed: " + Marshal.GetLastWin32Error();
        var getNum = (FnGetNum)Marshal.GetDelegateForFunctionPointer(GetProcAddress(h, "GetNumberOfFormats"), typeof(FnGetNum));
        var getProp = (FnGetProp2)Marshal.GetDelegateForFunctionPointer(GetProcAddress(h, "GetHandlerProperty2"), typeof(FnGetProp2));
        uint n;
        getNum(out n);
        var sb = new System.Text.StringBuilder();
        sb.AppendLine("count=" + n);
        for (uint i = 0; i < n; i++)
        {
            Pv namePv;
            getProp(i, 0, out namePv);
            string name = "";
            if (namePv.vt == 8 && namePv.bstrVal != IntPtr.Zero)
            {
                name = Marshal.PtrToStringBSTR(namePv.bstrVal);
                SysFreeString(namePv.bstrVal);
            }
            Pv updPv; getProp(i, 4, out updPv);
            bool upd = updPv.vt == 11 && updPv.boolVal != 0;
            Pv keepPv; getProp(i, 5, out keepPv);
            bool keep = keepPv.vt == 11 && keepPv.boolVal != 0;
            Pv flagsPv; getProp(i, 11, out flagsPv);
            uint flags = flagsPv.vt == 19 ? flagsPv.uintVal : 0;
            sb.AppendLine(i + ": name='" + name + "' update=" + upd + " keepname=" + keep + " flags=0x" + flags.ToString("X"));
        }
        FreeLibrary(h);
        return sb.ToString();
    }
}
'@

Add-Type -TypeDefinition $src -Language CSharp
Write-Host ([FmtList]::Dump($Dll))
