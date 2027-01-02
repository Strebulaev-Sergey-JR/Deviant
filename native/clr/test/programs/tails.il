// A method that hands itself over to another one with jmp, and methods that call themselves as the
// last thing they do, so often that a frame for each call would not fit on the stack.
.assembly extern mscorlib {}
.assembly tails {}

.class public abstract sealed P extends [mscorlib]System.Object
{
    .method static int32 Add(int32 a, int32 b) cil managed
    {
        .maxstack 2
        ldarg.0
        ldarg.1
        add
        ret
    }

    .method static int32 Handed(int32 a, int32 b) cil managed
    {
        .maxstack 2
        ldarg.0
        ldc.i4.1
        add
        starg.s a
        jmp int32 P::Add(int32, int32)
    }

    // The two arguments change places each time, and a local starts at zero each time.
    .method static int64 Sum(int64 n, int64 sum, int32 one, int32 other) cil managed
    {
        .maxstack 5
        .locals init (int32 seen)
        ldloc.0
        ldc.i4.1
        add
        stloc.0
        ldarg.0
        brtrue.s more
        ldarg.1
        ldarg.2
        ldc.i4 10
        mul
        ldarg.3
        add
        conv.i8
        add
        ret
    more:
        ldarg.0
        ldc.i4.1
        conv.i8
        sub
        ldarg.1
        ldloc.0
        conv.i8
        add
        ldarg.3
        ldarg.2
        tail.
        call int64 P::Sum(int64, int64, int32, int32)
        ret
    }

    .method static void Main() cil managed
    {
        .entrypoint
        .maxstack 4
        ldc.i4.5
        ldc.i4.7
        call int32 P::Handed(int32, int32)
        call void [mscorlib]System.Console::WriteLine(int32)
        ldc.i8 3000001
        ldc.i8 0
        ldc.i4.1
        ldc.i4.2
        call int64 P::Sum(int64, int64, int32, int32)
        call void [mscorlib]System.Console::WriteLine(int64)
        ret
    }
}
