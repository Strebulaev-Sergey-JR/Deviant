#ifdef _WIN32
// What Windows knows of a language, in the words of the class library.
#include "languages.h"

#include <windows.h>

namespace clr::sys {

namespace {

std::wstring wide(const std::string& text) {
    const std::u16string all = toUtf16(text);
    return std::wstring(reinterpret_cast<const wchar_t*>(all.data()), all.size());
}
std::string narrow(const wchar_t* text) { return toUtf8(reinterpret_cast<const char16*>(text), wcslen(text)); }
std::string ask(const std::wstring& name, LCTYPE what) {
    wchar_t text[256] = {};
    return GetLocaleInfoEx(name.c_str(), what, text, 256) ? narrow(text) : "";
}
i32 number(const std::wstring& name, LCTYPE what, i32 otherwise) {
    DWORD value;
    return GetLocaleInfoEx(name.c_str(), what | LOCALE_RETURN_NUMBER, reinterpret_cast<wchar_t*>(&value), sizeof(value) / sizeof(wchar_t)) ? i32(value) : otherwise;
}
// "3;2;0" says how many digits stand together.
void grouping(const std::string& text, i32 (&out)[2]) {
    out[0] = out[1] = -1;
    int count = 0;
    for (size_t at = 0; at < text.size() && count < 2; at++) if (text[at] >= '1' && text[at] <= '9') out[count++] = text[at] - '0';
    if (!count) out[0] = 0;
}
BOOL CALLBACK gather(LPWSTR text, LPARAM all) { reinterpret_cast<std::vector<std::string>*>(all)->push_back(narrow(text)); return TRUE; }
BOOL CALLBACK gatherDates(LPWSTR text, CALID, LPARAM all) { return gather(text, all); }
std::vector<std::string> dates(const std::wstring& name, DWORD which, LCTYPE usual) {
    std::vector<std::string> all;
    EnumDateFormatsExEx(gatherDates, name.c_str(), which, reinterpret_cast<LPARAM>(&all));
    // The one that is used goes first.
    const std::string first = ask(name, usual);
    if (!first.empty()) { std::erase(all, first); all.insert(all.begin(), first); }
    return all;
}
std::vector<std::string> times(const std::wstring& name, DWORD which, LCTYPE usual) {
    std::vector<std::string> all;
    EnumTimeFormatsEx(gather, name.c_str(), which, reinterpret_cast<LPARAM>(&all));
    const std::string first = ask(name, usual);
    if (!first.empty()) { std::erase(all, first); all.insert(all.begin(), first); }
    return all;
}

} // namespace

bool localeByName(const std::string& asked, Locale& out) {
    const std::wstring name = wide(asked);
    if (asked.empty() || !IsValidLocaleName(name.c_str())) return false;
    out.name = ask(name, LOCALE_SNAME);
    if (out.name.empty()) return false;
    out.neutral = number(name, LOCALE_INEUTRAL, 0) == 1;
    out.english = ask(name, LOCALE_SENGLISHDISPLAYNAME);
    out.native = ask(name, LOCALE_SNATIVEDISPLAYNAME);
    out.iso2 = ask(name, LOCALE_SISO639LANGNAME);
    out.iso3 = ask(name, LOCALE_SISO639LANGNAME2);
    out.win3 = ask(name, LOCALE_SABBREVLANGNAME);
    out.number = number(name, LOCALE_ILANGUAGE, 0x1000);
    const std::string parent = ask(name, LOCALE_SPARENT);
    out.parent = parent.empty() ? 0x7F : i32(LocaleNameToLCID(wide(parent).c_str(), LOCALE_ALLOW_NEUTRAL_NAMES));
    out.ansi = number(name, LOCALE_IDEFAULTANSICODEPAGE, 1252);
    out.oem = number(name, LOCALE_IDEFAULTCODEPAGE, 850);
    out.mac = number(name, LOCALE_IDEFAULTMACCODEPAGE, 10000);
    out.ebcdic = number(name, LOCALE_IDEFAULTEBCDICCODEPAGE, 37);
    out.rightToLeft = number(name, LOCALE_IREADINGLAYOUT, 0) == 1;
    if (!out.neutral) out.territory = ask(name, LOCALE_SISO3166CTRYNAME);
    out.region = number(name, LOCALE_IGEOID, 244);
    out.region3 = ask(name, LOCALE_SISO3166CTRYNAME2);
    out.regionEnglish = ask(name, LOCALE_SENGLISHCOUNTRYNAME);
    out.regionNative = ask(name, LOCALE_SNATIVECOUNTRYNAME);
    out.currencySymbol = ask(name, LOCALE_SCURRENCY);
    out.currency = ask(name, LOCALE_SINTLSYMBOL);
    out.currencyEnglish = ask(name, LOCALE_SENGCURRNAME);
    out.currencyNative = ask(name, LOCALE_SNATIVECURRNAME);
    out.listSeparator = ask(name, LOCALE_SLIST);

    const auto text = [&](std::string& place, LCTYPE what) { if (std::string said = ask(name, what); !said.empty()) place = std::move(said); };
    text(out.decimal, LOCALE_SDECIMAL);
    text(out.group, LOCALE_STHOUSAND);
    text(out.currencyDecimal, LOCALE_SMONDECIMALSEP);
    text(out.currencyGroup, LOCALE_SMONTHOUSANDSEP);
    text(out.minus, LOCALE_SNEGATIVESIGN);
    text(out.plus, LOCALE_SPOSITIVESIGN);
    text(out.percent, LOCALE_SPERCENT);
    text(out.perMille, LOCALE_SPERMILLE);
    text(out.nan, LOCALE_SNAN);
    text(out.infinity, LOCALE_SPOSINFINITY);
    text(out.minusInfinity, LOCALE_SNEGINFINITY);
    out.digits = number(name, LOCALE_IDIGITS, 2);
    out.currencyDigits = number(name, LOCALE_ICURRDIGITS, 2);
    grouping(ask(name, LOCALE_SGROUPING), out.groups);
    grouping(ask(name, LOCALE_SMONGROUPING), out.currencyGroups);
    out.negative = number(name, LOCALE_INEGNUMBER, 1);
    out.currencyNegative = number(name, LOCALE_INEGCURR, 0);
    out.currencyPositive = number(name, LOCALE_ICURRENCY, 0);
    out.percentNegative = number(name, LOCALE_INEGATIVEPERCENT, 0);
    out.percentPositive = number(name, LOCALE_IPOSITIVEPERCENT, 0);

    out.am = ask(name, LOCALE_SAM);
    out.pm = ask(name, LOCALE_SPM);
    text(out.timeSeparator, LOCALE_STIME);
    text(out.monthDay, LOCALE_SMONTHDAY);
    out.longTimes = times(name, 0, LOCALE_STIMEFORMAT);
    out.shortTimes = times(name, TIME_NOSECONDS, LOCALE_SSHORTTIME);
    out.longDates = dates(name, DATE_LONGDATE, LOCALE_SLONGDATE);
    out.shortDates = dates(name, DATE_SHORTDATE, LOCALE_SSHORTDATE);
    out.yearMonths = dates(name, DATE_YEARMONTH, LOCALE_SYEARMONTH);
    // Windows begins a week with Monday, the class library with Sunday.
    for (int n = 0; n < 7; n++) {
        const LCTYPE day = LCTYPE((n + 6) % 7);
        out.days.push_back(ask(name, LOCALE_SDAYNAME1 + day));
        out.shortDays.push_back(ask(name, LOCALE_SABBREVDAYNAME1 + day));
        out.shortestDays.push_back(ask(name, LOCALE_SSHORTESTDAYNAME1 + day));
    }
    bool apart = false;
    for (int n = 0; n < 13; n++) {
        const LCTYPE whole = n < 12 ? LOCALE_SMONTHNAME1 + LCTYPE(n) : LOCALE_SMONTHNAME13, brief = n < 12 ? LOCALE_SABBREVMONTHNAME1 + LCTYPE(n) : LOCALE_SABBREVMONTHNAME13;
        out.months.push_back(ask(name, whole));
        out.shortMonths.push_back(ask(name, brief));
        out.monthsInDates.push_back(ask(name, whole | LOCALE_RETURN_GENITIVE_NAMES));
        out.shortMonthsInDates.push_back(ask(name, brief | LOCALE_RETURN_GENITIVE_NAMES));
        apart |= out.months.back() != out.monthsInDates.back() || out.shortMonths.back() != out.shortMonthsInDates.back();
    }
    if (!apart) { out.monthsInDates.clear(); out.shortMonthsInDates.clear(); }
    out.firstDay = (number(name, LOCALE_IFIRSTDAYOFWEEK, 6) + 1) % 7;
    out.firstWeek = number(name, LOCALE_IFIRSTWEEKOFYEAR, 0);
    return true;
}
std::string localeByNumber(i32 number) {
    wchar_t name[LOCALE_NAME_MAX_LENGTH] = {};
    return LCIDToLocaleName(LCID(number), name, LOCALE_NAME_MAX_LENGTH, LOCALE_ALLOW_NEUTRAL_NAMES) ? narrow(name) : "";
}
std::string currentLocale() {
    wchar_t name[LOCALE_NAME_MAX_LENGTH] = {};
    return GetUserDefaultLocaleName(name, LOCALE_NAME_MAX_LENGTH) ? narrow(name) : "";
}
std::vector<std::string> localeNames() {
    std::vector<std::string> all;
    EnumSystemLocalesEx([](LPWSTR name, DWORD, LPARAM to) -> BOOL { if (*name) gather(name, to); return TRUE; }, LOCALE_WINDOWS | LOCALE_NEUTRALDATA, reinterpret_cast<LPARAM>(&all), nullptr);
    return all;
}

} // namespace clr::sys
#endif
