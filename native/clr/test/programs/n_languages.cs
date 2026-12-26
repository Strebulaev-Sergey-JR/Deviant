// How languages write numbers, days and money, and that what somebody wrote is read. A game reads what
// it saved with the usual engine, so all of it has to be the same.
using System;
using System.Globalization;
using System.Linq;
using System.Text;

static class Program {
    // The distribution's engine is older than what Unity added: Tatar, and another name for simplified
    // Chinese. Next to that engine these are left out, next to Unity's they are compared.
    static readonly bool older = Environment.GetEnvironmentVariable("OLDER_REFERENCE") != null;
    static string ParentOf(CultureInfo culture) { return older && culture.Name.StartsWith("zh") ? "" : culture.Parent.Name; }

    static void Main() {
        Console.WriteLine(CultureInfo.CurrentCulture.Name + "|" + CultureInfo.CurrentUICulture.Name + "|" + CultureInfo.InstalledUICulture.Name + "|" + Encoding.Default.WebName + "|" + Console.OutputEncoding.WebName + "|" + (RegionInfo.CurrentRegion == null ? "" : RegionInfo.CurrentRegion.Name));
        var when = new DateTime(2026, 3, 9, 17, 5, 8);
        foreach (string name in new[] { "", "en-US", "en-GB", "de-DE", "fr-FR", "es-ES", "it-IT", "pt-BR", "ru-RU", "pl-PL", "tr-TR", "ja-JP", "ko-KR", "zh-CN", "zh-TW", "ar-SA", "th-TH", "uk-UA", "cs-CZ", "sv-SE" }) {
            var culture = new CultureInfo(name);
            NumberFormatInfo n = culture.NumberFormat;
            DateTimeFormatInfo d = culture.DateTimeFormat;
            Func<string, string> plain = text => string.Concat(text.Select(c => c > 126 || c < 32 ? "\\u" + ((int) c).ToString("X4") : c.ToString()));
            Console.WriteLine(plain(name + "|" + culture.EnglishName + "|" + culture.TwoLetterISOLanguageName + "|" + culture.ThreeLetterISOLanguageName + "|" + culture.LCID.ToString("X") + "|" + ParentOf(culture) + "|" + culture.TextInfo.ListSeparator + "|" + culture.TextInfo.IsRightToLeft));
            Console.WriteLine(plain("  " + (-1234567.891).ToString("N", culture) + "|" + 1234.5.ToString(culture) + "|" + 0.256.ToString("P1", culture) + "|" + (-0.256).ToString("P1", culture) + "|" + 1234.5m.ToString("C", culture) + "|" + (-1234.5m).ToString("C", culture) + "|" + n.PositiveInfinitySymbol + "|" + n.NegativeInfinitySymbol + "|" + n.NaNSymbol + "|" + n.PerMilleSymbol + "|" + string.Join(",", n.NumberGroupSizes)));
            Console.WriteLine(plain("  " + d.ShortDatePattern + "|" + d.LongDatePattern + "|" + d.ShortTimePattern + "|" + d.LongTimePattern + "|" + d.MonthDayPattern + "|" + d.YearMonthPattern + "|" + d.FirstDayOfWeek + "|" + d.CalendarWeekRule + "|" + d.AMDesignator + "|" + d.PMDesignator + "|" + d.DateSeparator + "|" + d.TimeSeparator));
            Console.WriteLine(plain("  " + when.ToString(culture) + "|" + when.ToString("D", culture) + "|" + when.ToString("ddd MMM", culture) + "|" + d.GetShortestDayName(DayOfWeek.Monday)));
            Console.WriteLine("  " + double.Parse(1234.5.ToString("N1", culture), culture) .ToString(CultureInfo.InvariantCulture) + "|" + DateTime.Parse(when.ToString(culture), culture).ToString("s"));
        }

        // All there are, each kind of what is known about them as one number.
        CultureInfo[] all = CultureInfo.GetCultures(CultureTypes.AllCultures);
        if (!older) Console.WriteLine(all.Length + " " + CultureInfo.GetCultures(CultureTypes.NeutralCultures).Length + " " + CultureInfo.GetCultures(CultureTypes.SpecificCultures).Length);
        foreach (CultureInfo culture in all.OrderBy(one => one.Name, StringComparer.Ordinal)) {
            if (older && culture.Name.StartsWith("tt")) continue;
            NumberFormatInfo n = culture.NumberFormat;
            TextInfo t = culture.TextInfo;
            string line = culture.Name + " " + culture.LCID.ToString("X") + " " + ParentOf(culture) + (culture.IsNeutralCulture ? " neutral" : "") + " " + Known(culture.EnglishName, culture.NativeName, culture.DisplayName, culture.ThreeLetterISOLanguageName, culture.TwoLetterISOLanguageName, culture.ThreeLetterWindowsLanguageName) +
                " " + Known(t.ANSICodePage, t.OEMCodePage, t.MacCodePage, t.EBCDICCodePage, t.ListSeparator, t.IsRightToLeft) +
                " " + Known(n.CurrencyDecimalDigits, n.CurrencyDecimalSeparator, n.CurrencyGroupSeparator, string.Join(",", n.CurrencyGroupSizes), n.CurrencyNegativePattern, n.CurrencyPositivePattern, n.CurrencySymbol, n.NaNSymbol, n.NegativeInfinitySymbol, n.NegativeSign, n.NumberDecimalDigits, n.NumberDecimalSeparator,
                    n.NumberGroupSeparator, string.Join(",", n.NumberGroupSizes), n.NumberNegativePattern, n.PercentDecimalSeparator, n.PercentNegativePattern, n.PercentPositivePattern, n.PercentSymbol, n.PerMilleSymbol, n.PositiveInfinitySymbol, n.PositiveSign);
            try {
                DateTimeFormatInfo d = culture.DateTimeFormat;
                line += " " + d.Calendar.GetType().Name + " " + Known(d.AMDesignator, d.PMDesignator, d.TimeSeparator, d.DateSeparator, d.FirstDayOfWeek, d.CalendarWeekRule, d.MonthDayPattern, d.NativeCalendarName) + " " + Known(d.GetAllDateTimePatterns()) +
                    " " + Known(d.DayNames.Concat(d.AbbreviatedDayNames).Concat(d.ShortestDayNames).ToArray()) + " " + Known(d.MonthNames.Concat(d.AbbreviatedMonthNames).Concat(d.MonthGenitiveNames).Concat(d.AbbreviatedMonthGenitiveNames).ToArray());
            } catch (Exception e) { line += " " + e.GetType().Name; }
            if (!culture.IsNeutralCulture && culture.Name != "") try {
                var region = new RegionInfo(culture.Name);
                line += " " + region.Name + " " + region.GeoId + " " + Known(region.EnglishName, region.NativeName, region.DisplayName, region.CurrencySymbol, region.ISOCurrencySymbol, region.CurrencyEnglishName, region.CurrencyNativeName, region.TwoLetterISORegionName, region.ThreeLetterISORegionName, region.ThreeLetterWindowsRegionName, region.IsMetric);
            } catch (Exception e) { line += " " + e.GetType().Name; }
            Console.WriteLine(line);
        }
        foreach (string none in new[] { "xx-YY", "english", "en-us", "EN" }) try { Console.WriteLine(new CultureInfo(none).Name); } catch (Exception e) { Console.WriteLine(e.GetType().Name); }
        foreach (int number in new[] { 0x409, 9, 0x7F, 0x419, 0x1234 }) try { Console.WriteLine(new CultureInfo(number).Name); } catch (Exception e) { Console.WriteLine(e.GetType().Name); }
        foreach (string place in new[] { "US", "de", "QQ" }) try { Console.WriteLine(new RegionInfo(place).EnglishName); } catch (Exception e) { Console.WriteLine(e.GetType().Name); }
    }
    static string Known(params object[] all) {
        uint sum = 2166136261;
        foreach (object one in all) foreach (char c in one + "\n") sum = (sum ^ c) * 16777619;
        return sum.ToString("X8");
    }
}
