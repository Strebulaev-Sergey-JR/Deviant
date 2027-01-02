// Values that native code takes in a shape of their own: a marshaler of the program, a value that
// goes by its address and a struct that is returned. Only functions that Windows has under the same
// name as Linux; arrays that come back are in com_values.cs. What is right is written down.
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

sealed class Utf8 : ICustomMarshaler {
    static readonly Utf8 one = new Utf8();
    public static int cleaned;
    // Only what was made here is freed: what comes back may point into it.
    static readonly List<IntPtr> made = new List<IntPtr>();
    public static ICustomMarshaler GetInstance(string cookie) { return one; }
    public IntPtr MarshalManagedToNative(object value) {
        var bytes = Encoding.UTF8.GetBytes((string)value + "\0");
        var at = Marshal.AllocHGlobal(bytes.Length);
        Marshal.Copy(bytes, 0, at, bytes.Length);
        made.Add(at);
        return at;
    }
    public object MarshalNativeToManaged(IntPtr at) {
        int length = 0;
        while (Marshal.ReadByte(at, length) != 0) length++;
        var bytes = new byte[length];
        Marshal.Copy(at, bytes, 0, length);
        return "<" + Encoding.UTF8.GetString(bytes) + ">";
    }
    public void CleanUpNativeData(IntPtr at) {
        if (made.Remove(at)) Marshal.FreeHGlobal(at);
        cleaned++;
    }
    public void CleanUpManagedData(object value) {}
    public int GetNativeDataSize() { return -1; }
}

// Not laid out outside as it is here, and returned by value.
[StructLayout(LayoutKind.Sequential)] struct Divided { public int quotient; [MarshalAs(UnmanagedType.Bool)] public bool rest; }

static class Program {
    [DllImport("libc")] static extern Divided div(int a, int b);
    [DllImport("libc")] static extern IntPtr strlen([MarshalAs(UnmanagedType.CustomMarshaler, MarshalTypeRef = typeof(Utf8))] string text);
    [DllImport("libc")] [return: MarshalAs(UnmanagedType.CustomMarshaler, MarshalTypeRef = typeof(Utf8))]
    static extern string strchr([MarshalAs(UnmanagedType.CustomMarshaler, MarshalTypeRef = typeof(Utf8))] string text, int wanted);
    [DllImport("libc")] static extern int memcmp([MarshalAs(UnmanagedType.LPStruct)] Guid one, ref Guid other, IntPtr count);

    static void Main() {
        Console.WriteLine(strlen("żółw").ToInt64());
        Console.WriteLine(strchr("copied", 'p'));
        Console.WriteLine(Utf8.cleaned >= 2);
        var guid = new Guid("0000010c-0000-0000-c000-000000000046");
        var same = guid;
        Console.WriteLine(memcmp(guid, ref same, new IntPtr(16)));
        same = Guid.Empty;
        Console.WriteLine(memcmp(guid, ref same, new IntPtr(16)) != 0);
        var divided = div(7, 2);
        Console.WriteLine(divided.quotient + " " + divided.rest);
    }
}
