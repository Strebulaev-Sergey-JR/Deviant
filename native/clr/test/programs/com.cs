// An object of COM whose table is made here, of delegates: it is asked for its interfaces, called
// through one of them, and let go of. The distribution's Mono has COM only for Windows, so what is
// right is written down.
using System;
using System.Runtime.InteropServices;

[ComImport, Guid("5d3a1c9e-2f44-4b8e-9a51-0c2d7e6f8a10"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface ICalculator {
    int Add(int a, int b);
    [PreserveSig] int Length(string text);
    void Fail();
}

[ComImport, Guid("99999999-2f44-4b8e-9a51-0c2d7e6f8a10"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IMissing { void Do(); }

delegate int Query(IntPtr self, IntPtr wanted, out IntPtr found);
delegate int Count(IntPtr self);
delegate int AddCall(IntPtr self, int a, int b, out int result);
delegate int LengthCall(IntPtr self, IntPtr text);
delegate int FailCall(IntPtr self);

static class Program {
    static int references = 1;
    static readonly Guid unknown = new Guid("00000000-0000-0000-c000-000000000046");

    static int QueryInterface(IntPtr self, IntPtr wanted, out IntPtr found) {
        var id = (Guid)Marshal.PtrToStructure(wanted, typeof(Guid));
        found = IntPtr.Zero;
        if (id != unknown && id != typeof(ICalculator).GUID) return unchecked((int)0x80004002);
        references++;
        found = self;
        return 0;
    }
    static int AddRef(IntPtr self) { return ++references; }
    static int Release(IntPtr self) { return --references; }
    static int Add(IntPtr self, int a, int b, out int result) { result = a + b; return 0; }
    static int Length(IntPtr self, IntPtr text) { return Marshal.PtrToStringBSTR(text).Length; }
    static int Fail(IntPtr self) { return unchecked((int)0x80070057); }

    static void Main() {
        var all = new Delegate[] { new Query(QueryInterface), new Count(AddRef), new Count(Release), new AddCall(Add), new LengthCall(Length), new FailCall(Fail) };
        var table = Marshal.AllocHGlobal(all.Length * IntPtr.Size);
        for (int n = 0; n < all.Length; n++) Marshal.WriteIntPtr(table, n * IntPtr.Size, Marshal.GetFunctionPointerForDelegate(all[n]));
        var pointer = Marshal.AllocHGlobal(IntPtr.Size);
        Marshal.WriteIntPtr(pointer, table);

        var made = Marshal.GetObjectForIUnknown(pointer);
        Console.WriteLine(Marshal.IsComObject(made));
        Console.WriteLine(ReferenceEquals(made, Marshal.GetObjectForIUnknown(pointer)));
        Console.WriteLine(made is ICalculator);
        Console.WriteLine(made is IMissing);
        var calculator = (ICalculator)made;
        Console.WriteLine(calculator.Add(40, 2));
        Console.WriteLine(calculator.Length("four"));
        try { calculator.Fail(); } catch (ArgumentException) { Console.WriteLine("refused"); }
        Marshal.ReleaseComObject(made);
        Console.WriteLine(references);
        try { calculator.Add(1, 1); } catch (InvalidComObjectException) { Console.WriteLine("gone"); }
        GC.KeepAlive(all);
    }
}
