// Methods that programs write while they run, as libraries for JSON and for rules do.
using System;
using System.Collections.Generic;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.InteropServices;

class Thing {
    public int Number { get; set; }
    public string Name;
    public double Weight { get; private set; }
    public Thing() { Weight = 1.5; }
    public Thing(int number, string name) { Number = number; Name = name; }
    public virtual string Say(string to) { return to + " " + Name + Number; }
    public static int Count(params object[] all) { return all.Length; }
}
struct Pair { public int A; public long B; public Pair(int a, long b) { A = a; B = b; } public long Sum() { return A + B; } }

[UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate int Whole(int n);

static class Program {
    static int Twice(int n) { return n * 2; }
    static T Make<T>(DynamicMethod method) where T : class { return (T)(object)method.CreateDelegate(typeof(T)); }

    static Func<object> Constructor(Type type) {
        var method = new DynamicMethod("Make" + type.Name, typeof(object), Type.EmptyTypes, typeof(Program).Module, true);
        ILGenerator il = method.GetILGenerator();
        if (type.IsValueType) {
            LocalBuilder local = il.DeclareLocal(type);
            il.Emit(OpCodes.Ldloca, local); il.Emit(OpCodes.Initobj, type); il.Emit(OpCodes.Ldloc, local); il.Emit(OpCodes.Box, type);
        } else il.Emit(OpCodes.Newobj, type.GetConstructor(Type.EmptyTypes));
        il.Emit(OpCodes.Ret);
        return Make<Func<object>>(method);
    }
    static Func<object, object> Getter(PropertyInfo property) {
        var method = new DynamicMethod("Get" + property.Name, typeof(object), new[] { typeof(object) }, property.DeclaringType, true);
        ILGenerator il = method.GetILGenerator();
        il.Emit(OpCodes.Ldarg_0); il.Emit(OpCodes.Castclass, property.DeclaringType); il.Emit(OpCodes.Callvirt, property.GetGetMethod(true));
        if (property.PropertyType.IsValueType) il.Emit(OpCodes.Box, property.PropertyType);
        il.Emit(OpCodes.Ret);
        return Make<Func<object, object>>(method);
    }
    static Action<object, object> Setter(FieldInfo field) {
        var method = new DynamicMethod("Set" + field.Name, null, new[] { typeof(object), typeof(object) }, field.DeclaringType, true);
        ILGenerator il = method.GetILGenerator();
        il.Emit(OpCodes.Ldarg_0); il.Emit(OpCodes.Castclass, field.DeclaringType); il.Emit(OpCodes.Ldarg_1); il.Emit(OpCodes.Unbox_Any, field.FieldType); il.Emit(OpCodes.Stfld, field); il.Emit(OpCodes.Ret);
        return Make<Action<object, object>>(method);
    }
    static void Main() {
        var thing = (Thing)Constructor(typeof(Thing))(); Console.WriteLine(thing.Weight); Console.WriteLine(((Pair)Constructor(typeof(Pair))()).Sum());
        Setter(typeof(Thing).GetField("Name"))(thing, "named"); thing.Number = 7;
        Console.WriteLine(Getter(typeof(Thing).GetProperty("Number"))(thing) + " " + Getter(typeof(Thing).GetProperty("Weight"))(thing) + " " + thing.Say("hello"));

        // Loops, exceptions, a call of itself, texts, tokens.
        var factorial = new DynamicMethod("Factorial", typeof(long), new[] { typeof(long) }); ILGenerator g = factorial.GetILGenerator(); Label end = g.DefineLabel();
        g.Emit(OpCodes.Ldarg_0); g.Emit(OpCodes.Ldc_I4_1); g.Emit(OpCodes.Conv_I8); g.Emit(OpCodes.Ble, end); g.Emit(OpCodes.Ldarg_0); g.Emit(OpCodes.Ldarg_0); g.Emit(OpCodes.Ldc_I8, 1L); g.Emit(OpCodes.Sub); g.Emit(OpCodes.Call, factorial); g.Emit(OpCodes.Mul); g.Emit(OpCodes.Ret); g.MarkLabel(end); g.Emit(OpCodes.Ldc_I8, 1L); g.Emit(OpCodes.Ret);
        Console.WriteLine(Make<Func<long, long>>(factorial)(15)); Console.WriteLine(factorial.Invoke(null, new object[] { 5L }));
        var careful = new DynamicMethod("Careful", typeof(string), new[] { typeof(int), typeof(int) }, typeof(Program)); g = careful.GetILGenerator(); LocalBuilder result = g.DeclareLocal(typeof(string)), quotient = g.DeclareLocal(typeof(int));
        g.BeginExceptionBlock(); g.BeginExceptionBlock(); g.Emit(OpCodes.Ldarg_0); g.Emit(OpCodes.Ldarg_1); g.Emit(OpCodes.Div); g.Emit(OpCodes.Stloc, quotient); g.Emit(OpCodes.Ldstr, "fine "); g.Emit(OpCodes.Stloc, result);
        g.BeginCatchBlock(typeof(DivideByZeroException)); g.Emit(OpCodes.Callvirt, typeof(Exception).GetMethod("GetType", Type.EmptyTypes)); g.Emit(OpCodes.Callvirt, typeof(MemberInfo).GetProperty("Name").GetGetMethod()); g.Emit(OpCodes.Stloc, result); g.EndExceptionBlock();
        g.BeginFinallyBlock(); g.Emit(OpCodes.Ldloc, result); g.Emit(OpCodes.Ldstr, "!"); g.Emit(OpCodes.Call, typeof(string).GetMethod("Concat", new[] { typeof(string), typeof(string) })); g.Emit(OpCodes.Stloc, result); g.EndExceptionBlock(); g.Emit(OpCodes.Ldloc, result); g.Emit(OpCodes.Ret);
        var division = Make<Func<int, int, string>>(careful); Console.WriteLine(division(6, 3) + " " + division(1, 0));
        var held = new DynamicMethod("Held", typeof(string), new[] { typeof(Thing), typeof(string) }, typeof(Thing)); g = held.GetILGenerator(); g.Emit(OpCodes.Ldarg_0); g.Emit(OpCodes.Ldarg_1); g.Emit(OpCodes.Callvirt, typeof(Thing).GetMethod("Say")); g.Emit(OpCodes.Ldtoken, typeof(Dictionary<string, int>)); g.Emit(OpCodes.Call, typeof(Type).GetMethod("GetTypeFromHandle")); g.Emit(OpCodes.Call, typeof(string).GetMethod("Concat", new[] { typeof(object), typeof(object) })); g.Emit(OpCodes.Ret);
        Console.WriteLine(((Func<string, string>)held.CreateDelegate(typeof(Func<string, string>), thing))("bound"));

        // Calls by an address, of ours and of the system.
        var byAddress = new DynamicMethod("ByAddress", typeof(int), new[] { typeof(int), typeof(IntPtr) }, typeof(Program).Module, true); g = byAddress.GetILGenerator();
        g.Emit(OpCodes.Ldarg_0); g.Emit(OpCodes.Ldftn, typeof(Program).GetMethod("Twice", BindingFlags.Static | BindingFlags.NonPublic)); g.EmitCalli(OpCodes.Calli, CallingConventions.Standard, typeof(int), new[] { typeof(int) }, null);
        g.Emit(OpCodes.Ldarg_1); g.EmitCalli(OpCodes.Calli, CallingConvention.Cdecl, typeof(int), new[] { typeof(int) }); g.Emit(OpCodes.Ret);
        Whole outward = n => n + 1; Console.WriteLine(Make<Func<int, IntPtr, int>>(byAddress)(4, Marshal.GetFunctionPointerForDelegate(outward))); GC.KeepAlive(outward);

        // Formulas put together and compiled.
        ParameterExpression x = Expression.Parameter(typeof(int), "x"), y = Expression.Parameter(typeof(int), "y");
        Console.WriteLine(Expression.Lambda<Func<int, int, int>>(Expression.Add(Expression.Multiply(x, x), y), x, y).Compile()(5, 6));
        Expression<Func<Thing, string>> name = t => t.Number > 3 ? t.Name.ToUpper() + t.Number : "small"; Console.WriteLine(name.Compile()(thing) + " " + name);
        int outside = 10; Expression<Func<int, int>> closed = n => n * outside; Func<int, int> run = closed.Compile(); outside = 20; Console.WriteLine(run(3));
        Expression<Func<int, string, Thing>> make = (n, s) => new Thing(n, s) { Name = s + "!" }; Console.WriteLine(make.Compile()(4, "made").Say("a"));
        ParameterExpression i = Expression.Variable(typeof(int)), sum = Expression.Variable(typeof(int)); LabelTarget stop = Expression.Label(typeof(int));
        Console.WriteLine(Expression.Lambda<Func<int, int>>(Expression.Block(new[] { i, sum }, Expression.Assign(i, x), Expression.Loop(Expression.IfThenElse(Expression.GreaterThan(i, Expression.Constant(0)), Expression.AddAssign(sum, Expression.PostDecrementAssign(i)), Expression.Break(stop, sum)), stop)), x).Compile()(100));
        Expression<Func<int, Func<int, int>>> nested = a => b => a * b; Console.WriteLine(nested.Compile()(6)(7));
        Console.WriteLine(Expression.Lambda<Func<int>>(Expression.TryCatch(Expression.Divide(Expression.Constant(1), Expression.Constant(0)), Expression.Catch(typeof(DivideByZeroException), Expression.Constant(-1)))).Compile()());
        Console.WriteLine(new DynamicMethod("Shown", typeof(int), new[] { typeof(string) }));
    }
}
