// A value written as a whole is what its parts are read from afterwards.
using System;
using System.IO;
using System.Xml;

struct Pair { public int left, right; }
class Holder { public Pair pair; public bool? maybe; }

static class Program {
    static bool? kept;
    static Pair pair;

    static bool Read(ref bool into) { return false; }

    // As the XML of the class library asks for one of its settings.
    static bool Ask() {
        if (kept.HasValue) return kept.Value;
        bool setting = false;
        if (!Read(ref setting)) Read(ref setting);
        kept = setting;
        return kept.Value;
    }

    static int Turns(Holder holder) {
        int sum = 0;
        for (int i = 1; i <= 4; i++) {
            sum += pair.left + holder.pair.right;
            var next = new Pair { left = i, right = i * 10 };
            pair = next;
            holder.pair = next;
            sum += pair.left + holder.pair.right;
        }
        return sum;
    }

    static int Main() {
        Console.WriteLine(Ask());
        Console.WriteLine(Ask());

        int before = pair.left;
        pair = new Pair { left = 5, right = 6 };
        Console.WriteLine("{0} {1} {2}", before, pair.left, pair.right);

        var holder = new Holder();
        bool had = holder.maybe.HasValue;
        holder.maybe = true;
        Console.WriteLine("{0} {1} {2}", had, holder.maybe.HasValue, holder.maybe.Value);
        Console.WriteLine(Turns(holder));

        var reader = XmlReader.Create(new StringReader("<a b='1'/>"));
        reader.Read();
        Console.WriteLine(reader.Name);
        return 0;
    }
}
