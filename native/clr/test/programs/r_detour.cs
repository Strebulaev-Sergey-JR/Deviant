// A mod loader puts another body in a method's place by writing a jump over its code. A method that
// only throws is such a place: once it holds another body it returns, and what follows its call has
// to be there. The jump is of x86 in 32-bit code and of ARM64 in the engine's
// code for that processor, which tells mod loaders so. Elsewhere the other body is called in the
// ordinary way, to say the same.
using System;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

static class P {
    static int sum;

    [DllImport("libgcc_s.so.1")]
    static extern void __clear_cache(IntPtr from, IntPtr to);
    [DllImport("kernel32")]
    static extern bool FlushInstructionCache(IntPtr process, IntPtr from, IntPtr size);
    [DllImport("kernel32")]
    static extern bool VirtualProtect(IntPtr at, IntPtr size, int protection, out int before);

    [MethodImpl(MethodImplOptions.NoInlining)]
    static void Place(int n) { throw new NotImplementedException("nothing is here yet " + n); }

    [MethodImpl(MethodImplOptions.NoInlining)]
    static void Body(int n) { sum += n; }

    // Never run before it holds the other body.
    [MethodImpl(MethodImplOptions.NoInlining)]
    static void Other(int n) { throw new NotImplementedException("nothing is here yet " + n); }

    [MethodImpl(MethodImplOptions.NoInlining)]
    static void Call(int n) {
        Place(n);
        Console.WriteLine("back from the call with {0}", sum);
    }

    static IntPtr CodeOf(string name) {
        var method = typeof(P).GetMethod(name, BindingFlags.NonPublic | BindingFlags.Static);
        RuntimeHelpers.PrepareMethod(method.MethodHandle);
        return method.MethodHandle.GetFunctionPointer();
    }

    static void Main() {
        try { Call(1); }
        catch (NotImplementedException e) { Console.WriteLine(e.Message); }
        if (IntPtr.Size != 4) {
            PortableExecutableKinds kind; ImageFileMachine machine;
            typeof(object).Module.GetPEKind(out kind, out machine);
            if ((int)machine == 0x1C4) {
                // As MonoMod writes it for ARM64: ldr x15, .+8; br x15; the address.
                IntPtr from = CodeOf("Other"), to = CodeOf("Body");
                int before;
                if (Environment.OSVersion.Platform == PlatformID.Win32NT) VirtualProtect(from, new IntPtr(16), 0x40, out before);
                Marshal.WriteInt32(from, 0, 0x5800004F);
                Marshal.WriteInt32(from, 4, unchecked((int)0xD61F01E0));
                Marshal.WriteInt64(from, 8, to.ToInt64());
                // A processor of ARM may still hold what stood there, as a real one does when the
                // code around it has run: it is told, as MonoMod tells it.
                if (Environment.OSVersion.Platform == PlatformID.Win32NT) FlushInstructionCache(new IntPtr(-1), from, new IntPtr(16));
                else __clear_cache(from, new IntPtr(from.ToInt64() + 16));
                Other(2);
                Console.WriteLine("back from the call with {0}", sum);
                return;
            }
            Body(2);
            Console.WriteLine("back from the call with {0}", sum);
            return;
        }
        IntPtr place = CodeOf("Place"), body = CodeOf("Body");
        Marshal.WriteByte(place, 0xE9);
        Marshal.WriteInt32(place, 1, unchecked((int)(body.ToInt64() - place.ToInt64() - 5)));
        Call(2);
    }
}
