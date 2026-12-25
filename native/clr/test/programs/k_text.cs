// Text that is taken apart and put together, names on the internet, and types with a number.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.Runtime.InteropServices;
using System.Text;

[Guid("0F8FAD5B-D9CB-469F-A165-70867728950E")]
interface INumbered { }
[Guid("7c9e6679-7425-40de-944b-e07fc1f90ae7")]
class Numbered { }
class Plain { }

static class Program {
    static readonly NormalizationForm[] forms = { NormalizationForm.FormC, NormalizationForm.FormD, NormalizationForm.FormKC, NormalizationForm.FormKD };

    static string Codes(string text) {
        var all = new StringBuilder();
        foreach (char c in text) all.Append(((int)c).ToString("X4")).Append(' ');
        return all.ToString().Trim();
    }

    static void Main() {
        string[] samples = { "", "plain", "caf\u00e9", "cafe\u0301", "\u1e9b\u0323", "a\u0323\u0302", "a\u0302\u0323", "\uac01", "\u1100\u1161\u11a8", "\u212b", "\u0344x", "\u2460\u00bd", "\uf900", "\u0958", "q\u0307\u0323", "\u30ab\u3099", "\uff76\uff9e" };
        foreach (string text in samples) {
            Console.Write(Codes(text) + ":");
            foreach (var form in forms) Console.Write(" [" + Codes(text.Normalize(form)) + "]" + (text.IsNormalized(form) ? "=" : ""));
            Console.WriteLine();
        }
        // Every character by itself, a line for each group of them. Left out is what the reference has
        // wrong: it leaves U+FB01 whole, and changes others that stay as they are.
        for (int start = 0; start < 0x10000; start += 0x400) {
            if (start == 0x1800 || start == 0xA400 || start >= 0xD800 && start < 0xE000 || start == 0xF800) continue;
            int count = start < 0x2000 ? 4 : 2;
            Console.Write("{0:X4}", start);
            for (int n = 0; n < count; n++) {
                uint sum = 17;
                for (int code = start; code < start + 0x400; code++) {
                    if (code >= 0xFDD0 && code < 0xFDF0 || code >= 0xFFFE) continue;
                    foreach (char c in ((char)code).ToString().Normalize(forms[n])) sum = sum * 31 + c;
                }
                Console.Write(" {0:X8}", sum);
            }
            Console.WriteLine();
        }
        var names = new IdnMapping();
        foreach (string name in new[] { "example.org", "b\u00fccher.example", "\u65e5\u672c\u8a9e.example", "FA\u00c7ADE.example" }) {
            string ascii = names.GetAscii(name);
            Console.WriteLine(ascii + " " + Codes(names.GetUnicode(ascii)));
        }
        var address = new Uri("http://b\u00fccher.example:8080/a%20b/\u00fc?x=1&y=\u00e4#end");
        Console.WriteLine(address.IdnHost + " " + address.Port + " " + address.AbsolutePath + " " + address.Query + " " + address.Fragment);
        Console.WriteLine(new Uri(address, "../c/./d").AbsoluteUri);
        Console.WriteLine(typeof(INumbered).GUID + " " + typeof(Numbered).GUID);
        System.Diagnostics.Debugger.Log(1, "category", "message");
    }
}
