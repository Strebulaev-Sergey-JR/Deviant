// What an interface does itself where no class does it: C# 8 writes this, which mcs cannot yet.
.assembly extern mscorlib {}
.assembly defaults {}

.class interface public abstract IShape {
    .method public newslot virtual instance int32 Sides() {
        ldc.i4.0
        ret
    }
    .method public newslot virtual instance bool Solid() {
        ldc.i4.1
        ret
    }
}
.class interface public abstract ISharp implements IShape {
    .method private newslot virtual final instance bool IShape.Solid() {
        .override IShape::Solid
        ldc.i4.0
        ret
    }
}
.class interface public abstract IHolds`1<T> {
    .method public newslot virtual instance string What() {
        ldtoken !0
        call class [mscorlib]System.Type [mscorlib]System.Type::GetTypeFromHandle(valuetype [mscorlib]System.RuntimeTypeHandle)
        callvirt instance string [mscorlib]System.Object::ToString()
        ret
    }
}

.class public Plain extends [mscorlib]System.Object implements IShape {
    .method public specialname rtspecialname instance void .ctor() {
        ldarg.0
        call instance void [mscorlib]System.Object::.ctor()
        ret
    }
}
.class public Three extends Plain implements IShape {
    .method public newslot virtual instance int32 Sides() {
        ldc.i4.3
        ret
    }
    .method public specialname rtspecialname instance void .ctor() {
        ldarg.0
        call instance void Plain::.ctor()
        ret
    }
}
.class public Edge extends [mscorlib]System.Object implements ISharp, class IHolds`1<string> {
    .method public specialname rtspecialname instance void .ctor() {
        ldarg.0
        call instance void [mscorlib]System.Object::.ctor()
        ret
    }
}
.class public sealed Square extends [mscorlib]System.ValueType implements IShape {
    .field public int32 unused
    .method public virtual instance int32 Sides() {
        ldc.i4.4
        ret
    }
}

.class public Program extends [mscorlib]System.Object {
    .method static void Tell(class IShape shape) {
        ldarg.0
        callvirt instance int32 IShape::Sides()
        call void [mscorlib]System.Console::WriteLine(int32)
        ldarg.0
        callvirt instance bool IShape::Solid()
        call void [mscorlib]System.Console::WriteLine(bool)
        ret
    }
    .method public static int32 Main() {
        .entrypoint
        .locals init (valuetype Square square)
        newobj instance void Plain::.ctor()
        call void Program::Tell(class IShape)
        newobj instance void Three::.ctor()
        call void Program::Tell(class IShape)
        newobj instance void Edge::.ctor()
        call void Program::Tell(class IShape)
        ldloc.0
        box Square
        call void Program::Tell(class IShape)
        ldloca.s 0
        constrained. Square
        callvirt instance bool IShape::Solid()
        call void [mscorlib]System.Console::WriteLine(bool)
        newobj instance void Edge::.ctor()
        callvirt instance string class IHolds`1<string>::What()
        call void [mscorlib]System.Console::WriteLine(string)
        ldc.i4.0
        ret
    }
}
