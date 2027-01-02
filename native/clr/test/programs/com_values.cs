// What travels to an object of COM and back: arrays whose length another argument says (to the
// method, made of a delegate, from outside, and back from it), VARIANTs, a struct of another shape
// outside, and a pointer to an interface. What is right is written down, as the distribution's Mono has COM only for Windows.
using System;
using System.Runtime.InteropServices;

[StructLayout(LayoutKind.Sequential)] struct Pair { public int number; [MarshalAs(UnmanagedType.Bool)] public bool flag; }

// As COM has it: 16 bytes on a PC of 32 bits, 24 on one of 64.
[StructLayout(LayoutKind.Sequential)] struct Variant { public short kind, one, two, three; public IntPtr value, more; }

[ComImport, Guid("6e4b2d10-3f55-4c9f-8b62-1d3e8f709b21"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IValues {
    int Sum([MarshalAs(UnmanagedType.LPArray, SizeParamIndex = 1)] int[] all, int count);
    object Echo(object value);
    Pair Make(int number);
    IValues Itself();
    [return: MarshalAs(UnmanagedType.LPArray, SizeParamIndex = 0)] byte[] Copy(int count);
}

delegate int Query(IntPtr self, IntPtr wanted, out IntPtr found);
delegate int Count(IntPtr self);
delegate int SumCall(IntPtr self, [MarshalAs(UnmanagedType.LPArray, SizeParamIndex = 2)] int[] all, int count, out int result);
delegate int EchoCall(IntPtr self, Variant value, IntPtr result);
delegate int CopyCall(IntPtr self, int count, out IntPtr result);
delegate int MakeCall(IntPtr self, int number, IntPtr result);
delegate int ItselfCall(IntPtr self, out IntPtr result);

static class Program {
    static int references = 1;

    static int QueryInterface(IntPtr self, IntPtr wanted, out IntPtr found) { references++; found = self; return 0; }
    static int AddRef(IntPtr self) { return ++references; }
    static int Release(IntPtr self) { return --references; }
    static int Sum(IntPtr self, int[] all, int count, out int result) {
        result = all.Length * 1000;
        foreach (var one in all) result += one;
        return 0;
    }
    static int Echo(IntPtr self, Variant value, IntPtr result) {
        // A text belongs to one VARIANT: the answer gets its own.
        if (value.kind == 8) value.value = Marshal.StringToBSTR(Marshal.PtrToStringBSTR(value.value));
        Marshal.StructureToPtr(value, result, false);
        return 0;
    }
    static int Copy(IntPtr self, int count, out IntPtr result) {
        result = Marshal.AllocCoTaskMem(count);
        for (int n = 0; n < count; n++) Marshal.WriteByte(result, n, (byte)(n * 3));
        return 0;
    }
    static int Make(IntPtr self, int number, IntPtr result) {
        Marshal.WriteInt32(result, 0, number);
        Marshal.WriteInt32(result, 4, 1);
        return 0;
    }
    static int Itself(IntPtr self, out IntPtr result) { references++; result = self; return 0; }

    static void Main() {
        var all = new Delegate[] { new Query(QueryInterface), new Count(AddRef), new Count(Release), new SumCall(Sum), new EchoCall(Echo), new MakeCall(Make), new ItselfCall(Itself), new CopyCall(Copy) };
        var table = Marshal.AllocHGlobal(all.Length * IntPtr.Size);
        for (int n = 0; n < all.Length; n++) Marshal.WriteIntPtr(table, n * IntPtr.Size, Marshal.GetFunctionPointerForDelegate(all[n]));
        var pointer = Marshal.AllocHGlobal(IntPtr.Size);
        Marshal.WriteIntPtr(pointer, table);

        var values = (IValues)Marshal.GetObjectForIUnknown(pointer);
        Console.WriteLine(values.Sum(new[] { 1, 2, 3 }, 3));
        foreach (var one in new object[] { 5, "text", 2.5, true, (short)7, null }) {
            var back = values.Echo(one);
            Console.WriteLine(back == null ? "nothing" : back.GetType().Name + " " + back);
        }
        var pair = values.Make(9);
        Console.WriteLine(pair.number + " " + pair.flag);
        Console.WriteLine(ReferenceEquals(values.Itself(), values));
        var copy = values.Copy(4);
        Console.WriteLine(copy.Length + " " + copy[2]);
        GC.KeepAlive(all);
    }
}
