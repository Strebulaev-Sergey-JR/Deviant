using System;
using System.Collections.Generic;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;

[AttributeUsage(AttributeTargets.All, AllowMultiple = true)] class NoteAttribute : Attribute { public string Text; public int Level { get; set; } public Type Of; public NoteAttribute(string t) { Text = t; } public NoteAttribute(params int[] all) { Text = string.Join("+", all); } }
[Note("class", Level = 3, Of = typeof(List<int>))] public class Target { [Note("field")] public int Number = 5; private string hidden = "h"; public static double Real = 2.5; public const string Constant = "c";
    [Note("prop")] public string Text { get; set; } public int this[int i] { get { return i * 2; } } public event Action Changed;
    public Target() { } public Target(int n, string t) { Number = n; Text = t; }
    [Note(1, 2, 3)] public int Add(int a, [Note("param")] int b = 7) { return a + b + Number; } public static string Join(string a, object b) { return a + b; } T Generic<T>(T v) where T : new() { return v; } void Fail() { throw new InvalidOperationException("inside"); } public void Out(out int a, ref string b) { a = 9; b += "!"; }
    public class Nested { public enum Kind { A, B } } public override string ToString() { return "Target " + Number + Text + hidden + (Changed == null); } }
interface ISome<T> { void Do(T t); } class Some : ISome<string>, ISome<int> { public void Do(string t) { Console.WriteLine("string " + t); } void ISome<int>.Do(int t) { Console.WriteLine("int " + t); } }
[StructLayout(LayoutKind.Sequential, Pack = 4)] struct Native { public byte a; public long b; [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 8)] public string c; [MarshalAs(UnmanagedType.ByValArray, SizeConst = 3)] public int[] d; public bool e; }
[StructLayout(LayoutKind.Explicit)] struct Union { [FieldOffset(0)] public int i; [FieldOffset(0)] public float f; [FieldOffset(2)] public byte b; }

static class Reflection {
    const BindingFlags ALL = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static;
    static void Main() {
        Type t = typeof(Target);
        Console.WriteLine(t + " " + t.BaseType + " " + t.IsClass + " " + t.Assembly.GetName().Name + " " + typeof(Target.Nested.Kind) + " " + typeof(int[,]).Name + " " + typeof(Dictionary<,>) + " " + typeof(Dictionary<string, List<int>>).ToString());
        foreach (var m in t.GetMethods(ALL | BindingFlags.DeclaredOnly).OrderBy(m => m.Name)) Console.WriteLine("  " + m);
        foreach (var f in t.GetFields(ALL).OrderBy(f => f.Name)) Console.WriteLine("  " + f + " " + f.Attributes);
        foreach (var p in t.GetProperties().OrderBy(p => p.Name)) Console.WriteLine("  " + p + " " + p.CanWrite);
        foreach (var c in t.GetConstructors()) Console.WriteLine("  " + c + " " + c.GetParameters().Length);
        object o = Activator.CreateInstance(t, 8, "text");
        Console.WriteLine(o + " " + t.GetMethod("Add").Invoke(o, new object[] { 1, 2 }) + " " + t.GetMethod("Join").Invoke(null, new object[] { "a", 5 }));
        t.GetField("hidden", ALL).SetValue(o, "changed"); t.GetProperty("Text").SetValue(o, "T"); t.GetField("Real").SetValue(null, 7.5);
        Console.WriteLine(o + " " + Target.Real + " " + t.GetField("Number").GetValue(o) + " " + t.GetField("Constant").GetRawConstantValue() + " " + t.GetProperty("Item").GetValue(o, new object[] { 21 }));
        Console.WriteLine(t.GetMethod("Generic", ALL).MakeGenericMethod(typeof(int)).Invoke(o, new object[] { 77 }) + " " + t.GetMethod("Generic", ALL).IsGenericMethodDefinition);
        try { t.GetMethod("Fail", ALL).Invoke(o, null); } catch (TargetInvocationException e) { Console.WriteLine(e.InnerException.Message); }
        try { t.GetMethod("Add").Invoke(null, new object[] { 1, 2 }); } catch (Exception e) { Console.WriteLine(e.GetType().Name); }
        var given = new object[] { null, "b" }; t.GetMethod("Out").Invoke(o, given); Console.WriteLine(given[0] + " " + given[1]);
        foreach (NoteAttribute a in t.GetCustomAttributes(typeof(NoteAttribute), false)) Console.WriteLine(a.Text + a.Level + a.Of);
        foreach (string name in new[] { "Number", "Add", "Text" }) Console.WriteLine(((NoteAttribute)t.GetMember(name)[0].GetCustomAttributes(false)[0]).Text);
        ParameterInfo parameter = t.GetMethod("Add").GetParameters()[1]; Console.WriteLine(parameter.Name + " " + parameter.DefaultValue + " " + parameter.IsOptional + " " + parameter.GetCustomAttribute<NoteAttribute>().Text);
        Console.WriteLine(t.GetCustomAttributesData()[0]);
        Type list = typeof(List<>).MakeGenericType(typeof(DateTime)); var made = (System.Collections.IList)Activator.CreateInstance(list); made.Add(new DateTime(2000, 1, 1)); Console.WriteLine(made.Count + " " + list + " " + list.GetGenericTypeDefinition() + " " + list.GetGenericArguments()[0]);
        Console.WriteLine(Type.GetType("System.Int32") + " " + (Type.GetType("Nothing") == null) + " " + Type.GetType("System.Collections.Generic.Dictionary`2[System.String,System.Int32]") + " " + typeof(List<int>).FullName.Substring(0, 50) + " " + Type.GetType(typeof(Target.Nested).AssemblyQualifiedName).Name);
        Console.WriteLine(typeof(IComparable).IsAssignableFrom(typeof(int)) + " " + typeof(IEnumerable<object>).IsAssignableFrom(typeof(List<string>)) + " " + typeof(Target).IsSubclassOf(typeof(object)) + " " + string.Join(" ", typeof(Some).GetInterfaces().Select(i => i.ToString()).OrderBy(n => n)));
        ISome<string> some = new Some(); some.Do("s"); ((ISome<int>)some).Do(4);
        var add = (Func<int, int, int>)Delegate.CreateDelegate(typeof(Func<int, int, int>), o, "Add"); Console.WriteLine(add(1, 1) + " " + add.Method.Name + " " + add.DynamicInvoke(2, 2));
        var open = (Func<Target, int, int, int>)Delegate.CreateDelegate(typeof(Func<Target, int, int, int>), t.GetMethod("Add")); Console.WriteLine(open((Target)o, 5, 5));
        Console.WriteLine(Marshal.SizeOf(typeof(Native)) + " " + Marshal.OffsetOf(typeof(Native), "d") + " " + Marshal.SizeOf(typeof(Union)));
        IntPtr memory = Marshal.AllocHGlobal(64); Marshal.StructureToPtr(new Native { a = 1, b = 2, c = "abc", d = new[] { 4, 5, 6 }, e = true }, memory, false);
        var back = (Native)Marshal.PtrToStructure(memory, typeof(Native)); Console.WriteLine(back.a + " " + back.b + " " + back.c + " " + back.d[2] + " " + back.e + " " + Marshal.ReadInt32(memory, 4)); Marshal.FreeHGlobal(memory);
        Union u = new Union { f = 1 }; Console.WriteLine(u.i + " " + u.b);
        Console.WriteLine(MethodBase.GetCurrentMethod().Name + " " + Assembly.GetExecutingAssembly().GetTypes().Length + " " + (Assembly.GetEntryAssembly() ?? Assembly.GetExecutingAssembly()).EntryPoint.Name);
        IntPtr text = Marshal.StringToHGlobalAnsi("ansi é"); Console.WriteLine(strlen(text) + " " + Marshal.PtrToStringAnsi(text)); Marshal.FreeHGlobal(text);
        Console.WriteLine(strlen2("hello") + " " + abs(-5) + " " + sqrt(16) + " " + getenv("CLR_NOTHING"));
        int[] numbers = { 5, 3, 9, 1 }; qsort(numbers, (IntPtr)4, (IntPtr)4, (ref int a, ref int b) => a.CompareTo(b)); Console.WriteLine(string.Join(",", numbers));
        try { nothing(); } catch (EntryPointNotFoundException) { Console.WriteLine("no such function"); } try { nowhere(); } catch (DllNotFoundException) { Console.WriteLine("no such library"); }
        var handle = GCHandle.Alloc(numbers, GCHandleType.Pinned); Console.WriteLine(Marshal.ReadInt32(handle.AddrOfPinnedObject(), 8)); handle.Free();
    }
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate int Compare(ref int a, ref int b);
    [DllImport("libc")] static extern IntPtr strlen(IntPtr s); [DllImport("libc", EntryPoint = "strlen")] static extern IntPtr strlen2(string s); [DllImport("libc")] static extern int abs(int n); [DllImport("libm.so.6")] static extern double sqrt(double d); [DllImport("libc")] static extern string getenv(string name);
    [DllImport("libc")] static extern void qsort([In, Out] int[] all, IntPtr count, IntPtr size, Compare compare); [DllImport("libc")] static extern void nothing(); [DllImport("nowhere")] static extern void nowhere();
}
