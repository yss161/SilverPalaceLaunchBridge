param(
    [Parameter(Mandatory = $true)] [string] $SourceExe,
    [Parameter(Mandatory = $true)] [string] $DestinationIco
)

$ErrorActionPreference = 'Stop'
$native = @'
using System;
using System.Collections.Generic;
using System.IO;
using System.Runtime.InteropServices;

public static class ExeIconExtractor
{
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern IntPtr LoadLibraryEx(string path, IntPtr file, uint flags);
    [DllImport("kernel32.dll")]
    private static extern bool FreeLibrary(IntPtr module);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    private static extern IntPtr FindResource(IntPtr module, IntPtr name, IntPtr type);
    [DllImport("kernel32.dll")]
    private static extern IntPtr LoadResource(IntPtr module, IntPtr resource);
    [DllImport("kernel32.dll")]
    private static extern IntPtr LockResource(IntPtr resource);
    [DllImport("kernel32.dll")]
    private static extern uint SizeofResource(IntPtr module, IntPtr resource);
    [DllImport("kernel32.dll")]
    private static extern bool EnumResourceNames(IntPtr module, IntPtr type, EnumResNameProc callback, IntPtr param);
    private delegate bool EnumResNameProc(IntPtr module, IntPtr type, IntPtr name, IntPtr param);

    private static byte[] ReadResource(IntPtr module, IntPtr name, IntPtr type)
    {
        IntPtr resource = FindResource(module, name, type);
        if (resource == IntPtr.Zero) throw new InvalidOperationException("Icon resource not found.");
        int length = (int)SizeofResource(module, resource);
        IntPtr pointer = LockResource(LoadResource(module, resource));
        if (pointer == IntPtr.Zero) throw new InvalidOperationException("Unable to read icon resource.");
        byte[] bytes = new byte[length];
        Marshal.Copy(pointer, bytes, 0, length);
        return bytes;
    }

    public static int Extract(string sourceExe, string destinationIco)
    {
        IntPtr module = LoadLibraryEx(sourceExe, IntPtr.Zero, 2);
        if (module == IntPtr.Zero) throw new InvalidOperationException("Unable to load EXE resources: " + sourceExe);
        try
        {
            List<IntPtr> names = new List<IntPtr>();
            EnumResNameProc callback = (m, t, n, p) => { names.Add(n); return true; };
            EnumResourceNames(module, (IntPtr)3, callback, IntPtr.Zero);
            if (names.Count == 0) throw new InvalidOperationException("EXE has no icon images.");
            names.Sort((a, b) => a.ToInt64().CompareTo(b.ToInt64()));

            List<byte[]> images = new List<byte[]>();
            List<byte[]> headers = new List<byte[]>();
            foreach (IntPtr name in names)
            {
                byte[] image = ReadResource(module, name, (IntPtr)3);
                int width, height, bitCount, planes;
                if (image.Length >= 24 && image[0] == 0x89 && image[1] == 0x50 && image[2] == 0x4E && image[3] == 0x47)
                {
                    width = (image[16] << 24) | (image[17] << 16) | (image[18] << 8) | image[19];
                    height = (image[20] << 24) | (image[21] << 16) | (image[22] << 8) | image[23];
                    bitCount = image[24] * 4;
                    planes = 1;
                }
                else
                {
                    if (image.Length < 40) continue;
                    width = BitConverter.ToInt32(image, 4);
                    height = BitConverter.ToInt32(image, 8) / 2;
                    planes = BitConverter.ToUInt16(image, 12);
                    bitCount = BitConverter.ToUInt16(image, 14);
                }
                using (MemoryStream headerStream = new MemoryStream())
                using (BinaryWriter header = new BinaryWriter(headerStream))
                {
                    header.Write((byte)(width >= 256 ? 0 : width));
                    header.Write((byte)(height >= 256 ? 0 : height));
                    header.Write((byte)0);
                    header.Write((byte)0);
                    header.Write((ushort)planes);
                    header.Write((ushort)bitCount);
                    header.Write((uint)image.Length);
                    headers.Add(headerStream.ToArray());
                }
                images.Add(image);
            }
            if (images.Count == 0) throw new InvalidOperationException("EXE has no usable icon images.");
            using (FileStream stream = File.Create(destinationIco))
            using (BinaryWriter writer = new BinaryWriter(stream))
            {
                writer.Write((ushort)0);
                writer.Write((ushort)1);
                writer.Write((ushort)images.Count);
                uint offset = (uint)(6 + 16 * images.Count);
                for (int i = 0; i < images.Count; i++)
                {
                    writer.Write(headers[i]);
                    writer.Write(offset);
                    offset += (uint)images[i].Length;
                }
                foreach (byte[] image in images) writer.Write(image);
            }
            return images.Count;
        }
        finally { FreeLibrary(module); }
    }
}
'@

Add-Type $native
[void][ExeIconExtractor]::Extract($SourceExe, $DestinationIco)