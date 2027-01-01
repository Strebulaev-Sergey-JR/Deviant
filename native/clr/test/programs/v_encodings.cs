using System;
using System.Text;

static class Program {
    static void Main() {
        foreach (var name in new[] { "utf-8", "utf-16", "us-ascii", "iso-8859-1", "windows-1250", "windows-1251", "windows-1252", "ibm437", "ibm850", "ibm852", "ibm866", "koi8-r", "shift_jis", "gb2312", "big5", "ks_c_5601-1987", "CP1252", "CP437", "CP850" }) Try(name, () => Encoding.GetEncoding(name));
        foreach (var page in new[] { 437, 850, 866, 932, 936, 949, 950, 1250, 1251, 1252, 28591, 65001 }) Try(page.ToString(), () => Encoding.GetEncoding(page));
        Console.WriteLine(Encoding.Default.WebName);
    }
    static void Try(string what, Func<Encoding> get) {
        try {
            var e = get();
            var bytes = e.GetBytes("A\u00e9\u20ac\u042f\u2591\u5b57");
            Console.WriteLine("{0}: {1} {2} {3} {4}", what, e.CodePage, e.WebName, BitConverter.ToString(bytes), e.GetString(new byte[] { 65, 0x80, 0xC0, 0xE9, 0xFF }).Length);
        } catch (Exception x) { Console.WriteLine("{0}: {1}", what, x.GetType().Name); }
    }
}
