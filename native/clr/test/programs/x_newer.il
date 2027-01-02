// What C# of .NET 5 and later writes, and mcs cannot: static methods of interfaces, called for the
// type that generic code was made for, and methods that give more than the one they stand in for and
// so have a slot of their own, here with the same type as before.
// The distribution's Mono knows neither, so what is right is written down.
.assembly extern mscorlib {}
.assembly x_newer {}

.class public System.Runtime.CompilerServices.PreserveBaseOverridesAttribute extends [mscorlib]System.Attribute {
    .method public specialname rtspecialname instance void .ctor() {
        ldarg.0
        call instance void [mscorlib]System.Attribute::.ctor()
        ret
    }
}

.class interface public abstract INamed {
    .method public static abstract virtual string Name() {}
    .method public static virtual string Kind() {
        ldstr "any"
        ret
    }
}

// By its own name alike.
.class public Alike extends [mscorlib]System.Object implements INamed {
    .method public static string Name() {
        ldstr "alike"
        ret
    }
}
// Named for it, and with a kind of its own.
.class public Told extends [mscorlib]System.Object implements INamed {
    .method private static string INamed.Name() {
        .override INamed::Name
        ldstr "told"
        ret
    }
    .method public static string Kind() {
        ldstr "its own"
        ret
    }
}
// A parent's serves.
.class public Below extends Alike {}

.class public Base extends [mscorlib]System.Object {
    .method public specialname rtspecialname instance void .ctor() {
        ldarg.0
        call instance void [mscorlib]System.Object::.ctor()
        ret
    }
    .method public newslot virtual instance object Made() {
        ldstr "base"
        ret
    }
}
.class public Middle extends Base {
    .method public specialname rtspecialname instance void .ctor() {
        ldarg.0
        call instance void Base::.ctor()
        ret
    }
    .method public newslot virtual instance object Made() {
        .override Base::Made
        .custom instance void System.Runtime.CompilerServices.PreserveBaseOverridesAttribute::.ctor() = (01 00 00 00)
        ldstr "middle"
        ret
    }
}
.class public Last extends Middle {
    .method public specialname rtspecialname instance void .ctor() {
        ldarg.0
        call instance void Middle::.ctor()
        ret
    }
    .method public virtual instance object Made() {
        ldstr "last"
        ret
    }
}

.class public Program extends [mscorlib]System.Object {
    .method static void Ask<(INamed) T>() {
        .maxstack 2
        constrained. !!T
        call string INamed::Name()
        call void [mscorlib]System.Console::WriteLine(string)
        constrained. !!T
        call string INamed::Kind()
        call void [mscorlib]System.Console::WriteLine(string)
        ret
    }
    .method static void Made(class Base one) {
        ldarg.0
        callvirt instance object Base::Made()
        callvirt instance string [mscorlib]System.Object::ToString()
        call void [mscorlib]System.Console::WriteLine(string)
        ret
    }
    .method static void Main() {
        .entrypoint
        call void Program::Ask<class Alike>()
        call void Program::Ask<class Told>()
        call void Program::Ask<class Below>()
        newobj instance void Base::.ctor()
        call void Program::Made(class Base)
        newobj instance void Middle::.ctor()
        call void Program::Made(class Base)
        newobj instance void Last::.ctor()
        call void Program::Made(class Base)
        ret
    }
}
