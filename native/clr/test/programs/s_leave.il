// A mod loader's copy of an iterator leaves its fault block with a leave instead of endfault (HarmonyX
// does). The block runs while an exception is on its way. Ours goes on with the exception from there,
// as the iterator meant it; the distribution's Mono drops it, so what is right is written down. Either
// way the engine's list of the blocks it runs has to be left as it was.
.assembly extern mscorlib {}
.assembly s_leave {}

.class public abstract sealed P extends [mscorlib]System.Object
{
    .method static void Faulty(int32 n) cil managed
    {
        .maxstack 4
        .try
        {
            newobj instance void [mscorlib]System.InvalidOperationException::.ctor()
            throw
        }
        fault
        {
            ldarg.0
            call void [mscorlib]System.Console::WriteLine(int32)
            leave after
        }
    after:
        ret
    }

    .method static void Main() cil managed
    {
        .entrypoint
        .maxstack 4
        .locals init (int32 n)
    again:
        .try
        {
            ldloc n
            call void P::Faulty(int32)
            ldstr "the exception is lost"
            call void [mscorlib]System.Console::WriteLine(string)
            leave next
        }
        catch [mscorlib]System.InvalidOperationException
        {
            pop
            ldstr "caught"
            call void [mscorlib]System.Console::WriteLine(string)
            leave next
        }
    next:
        ldloc n
        ldc.i4.1
        add
        stloc n
        ldloc n
        ldc.i4.5
        blt again
        ret
    }
}
