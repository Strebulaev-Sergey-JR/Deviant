// Values that native code takes in a shape of their own: a marshaler of the program, an array that
// comes back as long as an argument says, and a value that goes by its address.
using System;
using System.Runtime.InteropServices;
using System.Text;

sealed class Utf8 : ICustomMarshaler {
    static readonly Utf8 one = new Utf8();
    public static int cleaned;
    public static ICustomMarshaler GetInstance(string cookie) { return one; }
    public IntPtr MarshalManagedToNative(object value) {
        var bytes = Encoding.UTF8.GetBytes((string)value + "\0");
        var at = Marshal.AllocHGlobal(bytes.Length);
        Marshal.Copy(bytes, 0, at, bytes.Length);
        return at;
    }
    public object MarshalNativeToManaged(IntPtr at) {
        int length = 0;
        while (Marshal.ReadByte(at, length) != 0) length++;
        var bytes = new byte[length];
        Marshal.Copy(at, bytes, 0, length);
        return "<" + Encoding.UTF8.GetString(bytes) + ">";
    }
    public void CleanUpNativeData(IntPtr at) { Marshal.FreeHGlobal(at); cleaned++; }
    public void CleanUpManagedData(object value) {}
    public int GetNativeDataSize() { return -1; }
}

// Not laid out outside as it is here, and returned by value.
[StructLayout(LayoutKind.Sequential)] struct Divided { public int quotient; [MarshalAs(UnmanagedType.Bool)] public bool rest; }

static class Program {
    [DllImport("libc")] static extern Divided div(int a, int b);
    [DllImport("libc")] static extern IntPtr strlen([MarshalAs(UnmanagedType.CustomMarshaler, MarshalTypeRef = typeof(Utf8))] string text);
    [DllImport("libc")] [return: MarshalAs(UnmanagedType.CustomMarshaler, MarshalTypeRef = typeof(Utf8))] static extern string strdup(string text);
    [DllImport("libc")] [return: MarshalAs(UnmanagedType.LPArray, SizeParamIndex = 1)] static extern byte[] strndup(string text, int count);
    [DllImport("libc")] static extern int memcmp([MarshalAs(UnmanagedType.LPStruct)] Guid one, ref Guid other, IntPtr count);

    static void Main() {
        Console.WriteLine(strlen("żółw").ToInt64());
        Console.WriteLine(strdup("copied"));
        Console.WriteLine(Utf8.cleaned >= 2);
        var bytes = strndup("abcdefgh", 3);
        Console.WriteLine(bytes.Length + " " + bytes[0] + " " + bytes[2]);
        var guid = new Guid("0000010c-0000-0000-c000-000000000046");
        var same = guid;
        Console.WriteLine(memcmp(guid, ref same, new IntPtr(16)));
        same = Guid.Empty;
        Console.WriteLine(memcmp(guid, ref same, new IntPtr(16)) != 0);
        var divided = div(7, 2);
        Console.WriteLine(divided.quotient + " " + divided.rest);
    }
}
