// How languages write numbers, days and money, and what somebody wrote is read.
using System;
using System.Globalization;
using System.Linq;
using System.Text;

static class Program {
    static void Main() {
        Console.WriteLine(CultureInfo.CurrentCulture.Name + "|" + CultureInfo.CurrentUICulture.Name + "|" + CultureInfo.InstalledUICulture.Name + "|" + Encoding.Default.WebName + "|" + Console.OutputEncoding.WebName + "|" + RegionInfo.CurrentRegion.Name);
        var when = new DateTime(2026, 3, 9, 17, 5, 8);
        foreach (string name in new[] { "", "en-US", "en-GB", "de-DE", "fr-FR", "es-ES", "it-IT", "pt-BR", "ru-RU", "pl-PL", "tr-TR", "ja-JP", "ko-KR", "zh-CN", "zh-TW", "ar-SA", "th-TH", "uk-UA", "cs-CZ", "sv-SE" }) {
            var culture = new CultureInfo(name);
            NumberFormatInfo n = culture.NumberFormat;
            DateTimeFormatInfo d = culture.DateTimeFormat;
            Func<string, string> plain = text => string.Concat(text.Select(c => c > 126 || c < 32 ? "\\u" + ((int) c).ToString("X4") : c.ToString()));
            Console.WriteLine(plain(name + "|" + culture.EnglishName + "|" + culture.TwoLetterISOLanguageName + "|" + culture.ThreeLetterISOLanguageName + "|" + culture.LCID.ToString("X") + "|" + culture.Parent.Name + "|" + culture.TextInfo.ListSeparator + "|" + culture.TextInfo.IsRightToLeft));
            Console.WriteLine(plain("  " + (-1234567.891).ToString("N", culture) + "|" + 1234.5.ToString(culture) + "|" + 0.256.ToString("P1", culture) + "|" + (-0.256).ToString("P1", culture) + "|" + 1234.5m.ToString("C", culture) + "|" + (-1234.5m).ToString("C", culture) + "|" + n.PositiveInfinitySymbol + "|" + n.NegativeInfinitySymbol + "|" + n.NaNSymbol + "|" + n.PerMilleSymbol + "|" + string.Join(",", n.NumberGroupSizes)));
            Console.WriteLine(plain("  " + d.ShortDatePattern + "|" + d.LongDatePattern + "|" + d.ShortTimePattern + "|" + d.LongTimePattern + "|" + d.MonthDayPattern + "|" + d.YearMonthPattern + "|" + d.FirstDayOfWeek + "|" + d.CalendarWeekRule + "|" + d.AMDesignator + "|" + d.PMDesignator + "|" + d.DateSeparator + "|" + d.TimeSeparator));
            Console.WriteLine(plain("  " + when.ToString(culture) + "|" + when.ToString("D", culture) + "|" + when.ToString("ddd MMM", culture) + "|" + d.GetShortestDayName(DayOfWeek.Monday)));
            Console.WriteLine("  " + double.Parse(1234.5.ToString("N1", culture), culture) .ToString(CultureInfo.InvariantCulture) + "|" + DateTime.Parse(when.ToString(culture), culture).ToString("s"));
        }
    }
}
