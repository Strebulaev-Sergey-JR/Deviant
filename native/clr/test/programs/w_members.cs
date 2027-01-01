// Which members reflection finds of a type, and in which order: games pick methods and fields by it.
using System;
using System.Collections.Generic;
using System.Linq;
using System.Reflection;

public class Base {
    public int a; protected int b; int c; public static int s; static int hidden;
    public int Value { get; set; }
    public virtual string Name { get { return "b"; } }
    private int Secret { get; set; }
    public int this[int n] { get { return n; } }
    public event Action Changed; protected event Action Inner;
    public virtual void Run() {} public void Run(int x) {} public void Move(float x) {} public static void Make() {} static void Own() {} void Mine() {} protected void Theirs() {}
    public virtual void Gen<T>(T t) {} public void Tell(object o) {} public class Nested {} private class Private {}
}
public class Middle : Base {
    public new int a; public new string Value { get; set; }
    public override string Name { get { return "m"; } }
    public new void Move(float x) {} public override void Run() {} public void Tell(string s) {} public new event Action Changed;
    public override void Gen<T>(T t) {}
}
public class Leaf : Middle, IComparable<Leaf>, IDisposable {
    public float d; public int this[string n] { get { return 0; } }
    public int CompareTo(Leaf other) { return 0; } void IDisposable.Dispose() {} public void Run(string x) {} public void Run(int x, int y = 2) {}
    public void Give(out int x) { x = 0; } public void Take(params int[] x) {}
}
public class Box<T> : List<T> { public T First; public T Get() { return First; } public void Add(T a, int times) {} }

static class Program {
    const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static;
    static void Show(string what, IEnumerable<MemberInfo> all) { Console.WriteLine("{0}: {1}", what, string.Join("; ", all.Select(m => m.DeclaringType.Name + "." + m + (m.ReflectedType == m.DeclaringType ? "" : "^")).ToArray())); }
    static void Try(string what, Func<object> get) {
        try { var r = get(); Console.WriteLine("{0}: {1}", what, r == null ? "none" : r is MemberInfo ? ((MemberInfo)r).DeclaringType.Name + " " + r : r.ToString()); }
        catch (Exception e) { Console.WriteLine("{0}: {1}", what, e.GetType().Name); }
    }
    static void Main() {
        foreach (var type in new[] { typeof(Leaf), typeof(Box<int>) }) {
            foreach (var flags in new[] { BindingFlags.Public | BindingFlags.Instance, All, All | BindingFlags.DeclaredOnly, All | BindingFlags.FlattenHierarchy }) {
                Console.WriteLine("== {0} {1}", type.Name, (int)flags);
                Show("methods", type.GetMethods(flags).Where(m => m.DeclaringType != typeof(object)));
                Show("fields", type.GetFields(flags));
                Show("properties", type.GetProperties(flags));
                Show("events", type.GetEvents(flags));
                Show("nested", type.GetNestedTypes(flags).Cast<MemberInfo>());
            }
            Show("constructors", type.GetConstructors());
            Console.WriteLine(string.Join(",", type.GetInterfaces().Select(t => t.Name).OrderBy(n => n, StringComparer.Ordinal).ToArray()));
        }
        var leaf = typeof(Leaf);
        foreach (var name in new[] { "Run", "Move", "Tell", "Gen", "Value", "Name", "a", "Item", "Make", "Theirs", "Changed", "CompareTo" }) {
            Try("method " + name, () => leaf.GetMethod(name));
            Try("method all " + name, () => leaf.GetMethod(name, All));
            Try("property " + name, () => leaf.GetProperty(name));
            Try("field " + name, () => leaf.GetField(name, All));
            Try("member " + name, () => string.Join("; ", leaf.GetMember(name, All).Select(m => m.DeclaringType.Name + "." + m).ToArray()));
        }
        Try("Run()", () => leaf.GetMethod("Run", Type.EmptyTypes));
        Try("Run(int)", () => leaf.GetMethod("Run", new[] { typeof(int) }));
        Try("Move(int)", () => leaf.GetMethod("Move", new[] { typeof(int) }));
        Try("Tell(string)", () => leaf.GetMethod("Tell", new[] { typeof(string) }));
        Try("Tell(Type)", () => leaf.GetMethod("Tell", new[] { typeof(Type) }));
        Try("Value int", () => leaf.GetProperty("Value", typeof(int)));
        Try("Item int", () => leaf.GetProperty("Item", new[] { typeof(int) }));
        Try("invoke Run", () => leaf.InvokeMember("Run", BindingFlags.InvokeMethod | BindingFlags.Public | BindingFlags.Instance, null, new Leaf(), new object[] { 1 }));
        Try("invoke Move", () => leaf.InvokeMember("Move", BindingFlags.InvokeMethod | BindingFlags.Public | BindingFlags.Instance, null, new Leaf(), new object[] { 1 }));
        Try("set a", () => { leaf.InvokeMember("d", BindingFlags.SetField | BindingFlags.Public | BindingFlags.Instance, null, new Leaf(), new object[] { 1 }); return "ok"; });
        Try("delegate", () => Delegate.CreateDelegate(typeof(Action<int>), new Leaf(), "Run"));
        Try("delegate case", () => Delegate.CreateDelegate(typeof(Action), new Leaf(), "run", true, false));
        Try("static delegate", () => Delegate.CreateDelegate(typeof(Action), leaf, "Make", false, false));
        Try("value of Name", () => typeof(Base).GetProperty("Name").GetValue(new Leaf(), null));
        Try("base definition", () => leaf.GetMethod("Run", Type.EmptyTypes).GetBaseDefinition());
        Try("parameters", () => string.Join(",", leaf.GetMethod("Run", new[] { typeof(int), typeof(int) }).GetParameters().Select(p => p.Name + "=" + p.DefaultValue + p.IsOptional).ToArray()));
        Try("map", () => string.Join(";", leaf.GetInterfaceMap(typeof(IDisposable)).TargetMethods.Select(m => m.Name).ToArray()));
        Try("generic", () => typeof(Box<>).GetMethod("Get").ReturnType.Name + typeof(Box<string>).GetMethod("Get").ReturnType.Name);
        Try("by definition", () => typeof(List<int>).GetMethod("IndexOf", new[] { typeof(int) }));
        Try("sort", () => typeof(List<>).MakeGenericType(typeof(Leaf)).GetMethod("Sort", Type.EmptyTypes));
    }
}
