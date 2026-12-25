// Languages: what the class library asks the engine about them.
#include <map>

#include "icalls.h"
#include "languages.h"

namespace clr {

namespace {

std::mutex cultureLock;
std::vector<Locale*> locales;      // the library remembers them by their place here
std::map<std::string, int> places;

std::string lower(std::string text) { for (char& c : text) if (c >= 'A' && c <= 'Z') c = char(c + 32); return text; }

int localeAt(const std::string& name) {
    const std::lock_guard guard(cultureLock);
    const auto found = places.find(lower(name));
    if (found != places.end()) return found->second;
    auto* const locale = new Locale();
    if (!sys::localeByName(name, *locale)) { delete locale; return -1; }
    locales.push_back(locale);
    places[lower(name)] = int(locales.size()) - 1;
    return int(locales.size()) - 1;
}
const Locale& locale(int at) {
    const std::lock_guard guard(cultureLock);
    if (at < 0 || size_t(at) >= locales.size()) fatal("a culture that is not known: %d", at);
    return *locales[size_t(at)];
}

void set(Object* object, const char* field, const std::string& text) { store(&object->at<Object*>(fieldOf(object->cls(), field)->offset), static_cast<Object*>(newString(text))); }
void set(Object* object, const char* field, const std::vector<std::string>& texts) {
    Array* const all = newArray(known.string, texts.size());
    store(&object->at<Object*>(fieldOf(object->cls(), field)->offset), static_cast<Object*>(all));
    for (size_t n = 0; n < texts.size(); n++) store(&all->items<Object*>()[n], static_cast<Object*>(newString(texts[n])));
}
void set(Object* object, const char* field, i32 value) { object->at<i32>(fieldOf(object->cls(), field)->offset) = value; }

struct TextData { i32 ansi, ebcdic, mac, oem; bool rightToLeft; u8 listSeparator; };

bool fillCulture(Object* culture, int at) {
    if (at < 0) return false;
    const Locale& from = locale(at);
    set(culture, "cultureID", from.number);
    set(culture, "parent_lcid", from.parent);
    set(culture, "datetime_index", at);
    set(culture, "number_index", at);
    set(culture, "default_calendar_type", from.calendar);
    set(culture, "m_name", from.name);
    set(culture, "englishname", from.english);
    set(culture, "nativename", from.native);
    set(culture, "iso3lang", from.iso3);
    set(culture, "iso2lang", from.iso2);
    set(culture, "win3lang", from.win3);
    if (!from.territory.empty()) set(culture, "territory", from.territory);
    set(culture, "native_calendar_names", std::vector<std::string>{"Gregorian Calendar"});
    auto* const data = new TextData{from.ansi, from.ebcdic, from.mac, from.oem, from.rightToLeft, u8(from.listSeparator.empty() ? ',' : from.listSeparator[0])};
    culture->at<const void*>(fieldOf(culture->cls(), "textinfo_data")->offset) = data;
    return true;
}

struct NumberData {
    i32 currencyDigits, currencyDecimal, currencyGroup, currencyGroups[2], currencyNegative, currencyPositive, currencySymbol, nan, minusInfinity, minus, digits, decimal, group, groups[2], negative,
        perMille, percentNegative, percentPositive, percent, infinity, plus;
};
const char* fillNumbers(int at, NumberData* out) {
    const Locale& from = locale(at);
    // The texts one behind the other, each told by where it starts.
    static std::map<int, std::string*> kept;
    const std::lock_guard guard(cultureLock);
    std::string*& texts = kept[at];
    std::string fresh(1, '\0');
    const auto add = [&](const std::string& text) { const i32 start = i32(fresh.size()); fresh += text; fresh += '\0'; return start; };
    *out = {from.currencyDigits, add(from.currencyDecimal), add(from.currencyGroup), {from.currencyGroups[0], from.currencyGroups[1]}, from.currencyNegative, from.currencyPositive, add(from.currencySymbol), add(from.nan),
        add(from.minusInfinity), add(from.minus), from.digits, add(from.decimal), add(from.group), {from.groups[0], from.groups[1]}, from.negative, add(from.perMille), from.percentNegative, from.percentPositive,
        add(from.percent), add(from.infinity), add(from.plus)};
    if (!texts) texts = new std::string(fresh);
    return texts->data();
}

i32 compareTexts(const char16* a, i32 lengthA, const char16* b, i32 lengthB, u32 options) {
    const bool ordinal = options & 0x40000000, ignoreCase = options & 0x10000001;
    const auto fold = [](char16 c) { return c >= 'A' && c <= 'Z' ? char16(c + 32) : c; };
    for (i32 n = 0; n < lengthA && n < lengthB; n++) {
        const char16 x = a[n], y = b[n];
        if (x == y || (ignoreCase && fold(x) == fold(y))) continue;
        if (!ordinal && fold(x) == fold(y)) return x > y ? -1 : 1;     // small letters come first
        return ordinal ? (x < y ? -1 : 1) : fold(x) < fold(y) ? -1 : 1;
    }
    return lengthA == lengthB ? 0 : lengthA < lengthB ? -1 : 1;
}

const Internal all[] = {
    INTERNAL("System.Globalization.CompareInfo::internal_compare_icall", (const char16* a, i32 lengthA, const char16* b, i32 lengthB, u32 options) -> i32 { return compareTexts(a, lengthA, b, lengthB, options); }),
    INTERNAL("System.Globalization.CompareInfo::internal_index_icall", (const char16* text, i32 start, i32 count, const char16* what, i32 length, bool first) -> i32 {
        if (first) { for (i32 at = start; at + length <= start + count; at++) if (!memcmp(text + at, what, size_t(length) * 2)) return at; }
        else for (i32 at = start - length + 1; at > start - count; at--) if (at >= 0 && !memcmp(text + at, what, size_t(length) * 2)) return at;
        return -1;
    }),
    INTERNAL("System.Globalization.CultureInfo::construct_internal_locale_from_lcid", (Object* culture, i32 number) -> bool {
        const std::string name = sys::localeByNumber(number);
        return !name.empty() && fillCulture(culture, localeAt(name));
    }),
    INTERNAL("System.Globalization.CultureInfo::construct_internal_locale_from_name", (Object* culture, String* name) -> bool { return fillCulture(culture, localeAt(text(name))); }),
    INTERNAL("System.Globalization.CultureInfo::get_current_locale_name", () -> Object* { return newString(sys::currentLocale()); }),
    INTERNAL("System.Globalization.CultureInfo::internal_get_cultures", (bool neutral, bool specific, bool) -> Object* {
        Class* const cls = KNOWN("System.Globalization", "CultureInfo");
        std::vector<int> found;
        for (const std::string& name : sys::localeNames()) if (const int at = localeAt(name); at >= 0 && (locale(at).neutral ? neutral : specific)) found.push_back(at);
        // In front of them is a place for the one of no language, which the library fills itself.
        const size_t front = neutral ? 1 : 0;
        Array* const array = newArray(cls, found.size() + front);
        for (size_t n = 0; n < found.size(); n++) {
            Object* const culture = newObject(cls);
            store(&array->items<Object*>()[n + front], culture);
            fillCulture(culture, found[n]);
            culture->at<bool>(fieldOf(cls, "m_useUserOverride")->offset) = true;
        }
        return array;
    }),
    INTERNAL("System.Globalization.CultureData::fill_culture_data", (Object* data, i32 at) -> void {
        const Locale& from = locale(at);
        set(data, "sAM1159", from.am);
        set(data, "sPM2359", from.pm);
        set(data, "sTimeSeparator", from.timeSeparator);
        set(data, "saLongTimes", from.longTimes);
        set(data, "saShortTimes", from.shortTimes);
        set(data, "iFirstDayOfWeek", from.firstDay);
        set(data, "iFirstWeekOfYear", from.firstWeek);
    }),
    INTERNAL("System.Globalization.CultureData::fill_number_data", (i32 at, NumberData* out) -> const char* { return fillNumbers(at, out); }),
    INTERNAL("System.Globalization.CalendarData::fill_calendar_data", (Object* data, String* name, i32) -> bool {
        const int at = localeAt(text(name));
        if (at < 0) return false;
        const Locale& from = locale(at);
        set(data, "sNativeName", std::string("Gregorian Calendar"));
        set(data, "saShortDates", from.shortDates);
        set(data, "saYearMonths", from.yearMonths);
        set(data, "saLongDates", from.longDates);
        set(data, "sMonthDay", from.monthDay);
        set(data, "saDayNames", from.days);
        set(data, "saAbbrevDayNames", from.shortDays);
        set(data, "saSuperShortDayNames", from.shortestDays);
        set(data, "saMonthNames", from.months);
        set(data, "saAbbrevMonthNames", from.shortMonths);
        set(data, "saMonthGenitiveNames", from.monthsInDates.empty() ? from.months : from.monthsInDates);
        set(data, "saAbbrevMonthGenitiveNames", from.shortMonthsInDates.empty() ? from.shortMonths : from.shortMonthsInDates);
        return true;
    }),
    INTERNAL("System.Globalization.RegionInfo::construct_internal_region_from_name", (Object* region, String* name) -> bool {
        const std::string wanted = text(name);
        for (const std::string& each : wanted.size() == 2 ? sys::localeNames() : std::vector<std::string>{wanted}) {
            if (wanted.size() == 2 && (each.size() < 3 || lower(each.substr(each.size() - 2)) != lower(wanted) || each[each.size() - 3] != '-')) continue;
            const int at = localeAt(each);
            if (at < 0 || locale(at).territory.empty()) continue;
            const Locale& from = locale(at);
            set(region, "regionId", from.region);
            set(region, "iso2Name", from.territory);
            set(region, "iso3Name", from.region3);
            set(region, "win3Name", from.region3);
            set(region, "englishName", from.regionEnglish);
            set(region, "nativeName", from.regionNative);
            set(region, "currencySymbol", from.currencySymbol);
            set(region, "isoCurrencySymbol", from.currency);
            set(region, "currencyEnglishName", from.currencyEnglish);
            set(region, "currencyNativeName", from.currencyNative);
            return true;
        }
        return false;
    }),
};

} // namespace

void addCultureInternals() { addInternals(all, std::size(all)); }

} // namespace clr
