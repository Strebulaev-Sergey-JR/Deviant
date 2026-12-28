// Handles of all kinds give back what they hold.
using System;
using System.Runtime.InteropServices;

static class Program {
    static int Main() {
        var held = new object[] { 7, "text", new byte[] { 1, 2, 3 }, 9 };
        var handles = new GCHandle[4];
        for (int i = 0; i < 4; i++) handles[i] = GCHandle.Alloc(held[i], (GCHandleType)((i + 2) % 4));
        for (int i = 0; i < 4; i++) Console.WriteLine("{0} {1} {2}", handles[i].IsAllocated, handles[i].Target, GCHandle.FromIntPtr(GCHandle.ToIntPtr(handles[i])).Target == held[i]);
        var pinned = GCHandle.Alloc(held[2], GCHandleType.Pinned);
        Console.WriteLine("{0} {1}", pinned.Target == held[2], Marshal.ReadByte(pinned.AddrOfPinnedObject(), 1));
        var late = GCHandle.Alloc("late", GCHandleType.WeakTrackResurrection);
        Console.WriteLine(late.Target);
        late.Target = "other";
        Console.WriteLine(late.Target);
        late.Free();
        pinned.Free();
        return 0;
    }
}
