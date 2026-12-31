// Languages: what the class library asks the engine about them.
#include <algorithm>

#include "icalls.h"
#include "system.h"

namespace clr {

namespace {

// The tables give the names of these and the order of what is in them. A number stands for the place
// where a text begins.
struct DateTimeFormatEntry {
    u16 monthDay, am, pm, days[7], shortDays[7], shortestDays[7], months[13], monthsInDates[13], shortMonths[13], shortMonthsInDates[13];
    i8 firstWeek, firstDay;
    u16 dateSeparator, timeSeparator, shortDates[14], longDates[10], shortTimes[12], longTimes[9], yearMonths[8];
};
struct NumberFormatEntry {
    u16 currencyDecimal, currencyGroup, decimal, group, currencySymbol, percent, nan, perMille, minusInfinity, infinity, minus, plus;
    i8 currencyNegative, currencyPositive, percentNegative, percentPositive, negative, currencyDigits, digits;
    i32 currencyGroups[2], groups[2];
};
struct TextInfoEntry { i32 ansi, ebcdic, mac, oem; bool rightToLeft; char listSeparator; };      // the library reads it as it is here
struct CultureInfoEntry {
    i16 number, parent, calendar, region;
    u16 name, english, native, win3, iso3, iso2, territory, calendars[4];
    i16 dates, numbers;
    TextInfoEntry text;
};
struct CultureInfoNameEntry { u16 name; i16 at; };
struct RegionInfoEntry { i16 number; u16 iso2, iso3, win3, english, native, currencySymbol, currency, currencyEnglish, currencyNative; };
struct RegionInfoNameEntry { u16 name; i16 at; };

#include "culture-info-tables.h"

const char* word(u16 at) { return locale_strings + at; }

// Cuts the rest in half until it is found. A few languages share a number, and which of them is taken
// comes from where the cuts are: Unity's engine cuts at the same places.
template <class Entry, size_t length, class Compare> const Entry* find(const Entry (&all)[length], Compare compare) {
    const Entry* from = all;
    for (size_t count = length; count; count /= 2) {
        const Entry* const middle = from + count / 2;
        const i32 way = compare(*middle);
        if (!way) return middle;
        if (way < 0) continue;
        from = middle + 1;
        count--;
    }
    return nullptr;
}
template <class Entry, size_t length> const Entry* byName(const Entry (&all)[length], const std::string& name) {
    return find(all, [&](const Entry& entry) { return name.compare(word(entry.name)); });
}
const CultureInfoEntry* cultureOf(const std::string& name) {
    const CultureInfoNameEntry* const found = byName(culture_name_entries, name);
    return found ? &culture_entries[found->at] : nullptr;
}

void set(Object* object, const char* field, const char* text) { store(&object->at<Object*>(fieldOf(object->cls(), field)->offset), static_cast<Object*>(newString(text))); }
void set(Object* object, const char* field, i32 value) { object->at<i32>(fieldOf(object->cls(), field)->offset) = value; }
void set(Object* object, const char* field, const char* texts, const u16* places, size_t count) {
    Array* const all = newArray(known.string, count);
    store(&object->at<Object*>(fieldOf(object->cls(), field)->offset), static_cast<Object*>(all));
    for (size_t n = 0; n < count; n++) store(&all->items<Object*>()[n], static_cast<Object*>(newString(texts + places[n])));
}
template <size_t count> void setNames(Object* object, const char* field, const u16 (&places)[count]) { set(object, field, datetime_strings, places, count); }
// Of ways to write there are as many as come before the first 0.
template <size_t count> void setWays(Object* object, const char* field, const u16 (&places)[count]) { set(object, field, patterns, places, size_t(std::find(places, places + count, 0) - places)); }

bool fillCulture(Object* culture, const CultureInfoEntry* from) {
    if (!from) return false;
    set(culture, "cultureID", from->number);
    set(culture, "parent_lcid", from->parent);
    set(culture, "datetime_index", from->dates);
    set(culture, "number_index", from->numbers);
    set(culture, "default_calendar_type", from->calendar);
    set(culture, "m_name", word(from->name));
    set(culture, "englishname", word(from->english));
    set(culture, "nativename", word(from->native));
    set(culture, "iso3lang", word(from->iso3));
    set(culture, "iso2lang", word(from->iso2));
    set(culture, "win3lang", word(from->win3));
    if (from->territory) set(culture, "territory", word(from->territory));
    setNames(culture, "native_calendar_names", from->calendars);
    culture->at<const void*>(fieldOf(culture->cls(), "textinfo_data")->offset) = &from->text;
    return true;
}

void fillNumbers(Object* info, const NumberFormatEntry& from) {
    const auto sizes = [&](const char* field, const auto& groups) {
        const size_t count = groups[0] < 0 ? 0 : groups[1] < 0 ? 1 : 2;
        Array* const all = newArray(known.i4, count);
        store(&info->at<Object*>(fieldOf(info->cls(), field)->offset), static_cast<Object*>(all));
        for (size_t n = 0; n < count; n++) reinterpret_cast<i32*>(all->data)[n] = i32(groups[n]);
    };
    set(info, "currencyDecimalDigits", i32(from.currencyDigits));
    set(info, "currencyDecimalSeparator", word(from.currencyDecimal));
    set(info, "currencyGroupSeparator", word(from.currencyGroup));
    sizes("currencyGroupSizes", from.currencyGroups);
    set(info, "currencyNegativePattern", i32(from.currencyNegative));
    set(info, "currencyPositivePattern", i32(from.currencyPositive));
    set(info, "currencySymbol", word(from.currencySymbol));
    set(info, "nanSymbol", word(from.nan));
    set(info, "negativeInfinitySymbol", word(from.minusInfinity));
    set(info, "negativeSign", word(from.minus));
    set(info, "numberDecimalDigits", i32(from.digits));
    set(info, "numberDecimalSeparator", word(from.decimal));
    set(info, "numberGroupSeparator", word(from.group));
    sizes("numberGroupSizes", from.groups);
    set(info, "numberNegativePattern", i32(from.negative));
    set(info, "perMilleSymbol", word(from.perMille));
    set(info, "percentNegativePattern", i32(from.percentNegative));
    set(info, "percentPositivePattern", i32(from.percentPositive));
    set(info, "percentSymbol", word(from.percent));
    set(info, "positiveInfinitySymbol", word(from.infinity));
    set(info, "positiveSign", word(from.plus));
}

struct NumberData {
    i32 currencyDigits, currencyDecimal, currencyGroup, currencyGroups[2], currencyNegative, currencyPositive, currencySymbol, nan, minusInfinity, minus, digits, decimal, group, groups[2], negative,
        perMille, percentNegative, percentPositive, percent, infinity, plus;
};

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

i32 indexIn(const char16* text, i32 start, i32 count, const char16* what, i32 length, bool first) {
    if (first) { for (i32 at = start; at + length <= start + count; at++) if (!memcmp(text + at, what, size_t(length) * 2)) return at; }
    else for (i32 at = start - length + 1; at > start - count; at--) if (at >= 0 && !memcmp(text + at, what, size_t(length) * 2)) return at;
    return -1;
}

const Internal all[] = {
    INTERNAL("System.Globalization.CompareInfo::internal_compare_icall", (const char16* a, i32 lengthA, const char16* b, i32 lengthB, u32 options) -> i32 { return compareTexts(a, lengthA, b, lengthB, options); }),
    INTERNAL("System.Globalization.CompareInfo::internal_index_icall", (const char16* text, i32 start, i32 count, const char16* what, i32 length, bool first) -> i32 { return indexIn(text, start, count, what, length, first); }),
    INTERNAL("System.Globalization.CompareInfo::internal_compare", (Object*, String* a, i32 atA, i32 lengthA, String* b, i32 atB, i32 lengthB, u32 options) -> i32 { return compareTexts(a->chars + atA, lengthA, b->chars + atB, lengthB, options); }),
    INTERNAL("System.Globalization.CompareInfo::internal_index(string,int,int,string,System.Globalization.CompareOptions,bool)", (Object*, String* source, i32 start, i32 count, String* what, u32, bool first) -> i32 { return indexIn(source->chars, start, count, what->chars, what->length, first); }),
    INTERNAL("System.Globalization.CompareInfo::internal_index(string,int,int,char,System.Globalization.CompareOptions,bool)", (Object*, String* source, i32 start, i32 count, char16 what, u32, bool first) -> i32 { return indexIn(source->chars, start, count, &what, 1, first); }),
    INTERNAL("System.Globalization.CultureInfo::construct_internal_locale_from_lcid", (Object* culture, i32 number) -> bool {
        return fillCulture(culture, find(culture_entries, [&](const CultureInfoEntry& entry) { return number - entry.number; }));
    }),
    // The library gives names in small letters here, and those of regions in large ones.
    INTERNAL("System.Globalization.CultureInfo::construct_internal_locale_from_name", (Object* culture, String* name) -> bool { return fillCulture(culture, cultureOf(text(name))); }),
    INTERNAL("System.Globalization.CultureInfo::get_current_locale_name", () -> Object* {
        std::string name = sys::currentLocale();
        for (char& c : name) if (c >= 'A' && c <= 'Z') c = char(c + 32);
        return newString(name);
    }),
    INTERNAL("System.Globalization.CultureInfo::internal_get_cultures", (bool neutral, bool specific, bool) -> Object* {
        Class* const cls = KNOWN("System.Globalization", "CultureInfo");
        const auto wanted = [&](const CultureInfoEntry& entry) { return entry.territory ? specific : neutral; };
        // In front of them is a place for the one of no language, which the library fills itself.
        size_t place = neutral ? 1 : 0;
        Array* const array = newArray(cls, size_t(std::count_if(std::begin(culture_entries), std::end(culture_entries), wanted)) + place);
        for (const CultureInfoEntry& entry : culture_entries) {
            if (!wanted(entry)) continue;
            Object* const culture = newObject(cls);
            store(&array->items<Object*>()[place++], culture);
            fillCulture(culture, &entry);
            culture->at<bool>(fieldOf(cls, "constructed")->offset) = culture->at<bool>(fieldOf(cls, "m_useUserOverride")->offset) = true;
        }
        return array;
    }),
    INTERNAL("System.Globalization.CultureData::fill_culture_data", (Object* data, i32 at) -> void {
        const DateTimeFormatEntry& from = datetime_format_entries[at];
        set(data, "sAM1159", word(from.am));
        set(data, "sPM2359", word(from.pm));
        set(data, "sTimeSeparator", word(from.timeSeparator));
        setWays(data, "saLongTimes", from.longTimes);
        setWays(data, "saShortTimes", from.shortTimes);
        set(data, "iFirstDayOfWeek", from.firstDay);
        set(data, "iFirstWeekOfYear", from.firstWeek);
    }),
    INTERNAL("System.Globalization.CultureData::fill_number_data", (i32 at, NumberData* out) -> const char* {
        const NumberFormatEntry& from = number_format_entries[at];
        *out = {from.currencyDigits, from.currencyDecimal, from.currencyGroup, {from.currencyGroups[0], from.currencyGroups[1]}, from.currencyNegative, from.currencyPositive, from.currencySymbol, from.nan,
            from.minusInfinity, from.minus, from.digits, from.decimal, from.group, {from.groups[0], from.groups[1]}, from.negative, from.perMille, from.percentNegative, from.percentPositive,
            from.percent, from.infinity, from.plus};
        return locale_strings;
    }),
    INTERNAL("System.Globalization.CultureData::fill_number_data(System.Globalization.NumberFormatInfo,int)", (Object* info, i32 at) -> void { fillNumbers(info, number_format_entries[at]); }),
    INTERNAL("System.Globalization.CalendarData::fill_calendar_data", (Object* data, String* name, i32) -> bool {
        const CultureInfoEntry* const culture = cultureOf(text(name));
        if (!culture) return false;
        const DateTimeFormatEntry& from = datetime_format_entries[culture->dates];
        set(data, "sNativeName", word(culture->native));
        setWays(data, "saShortDates", from.shortDates);
        setWays(data, "saYearMonths", from.yearMonths);
        setWays(data, "saLongDates", from.longDates);
        set(data, "sMonthDay", patterns + from.monthDay);
        setNames(data, "saDayNames", from.days);
        setNames(data, "saAbbrevDayNames", from.shortDays);
        setNames(data, "saSuperShortDayNames", from.shortestDays);
        setNames(data, "saMonthNames", from.months);
        setNames(data, "saAbbrevMonthNames", from.shortMonths);
        setNames(data, "saMonthGenitiveNames", from.monthsInDates);
        setNames(data, "saAbbrevMonthGenitiveNames", from.shortMonthsInDates);
        return true;
    }),
    INTERNAL("System.Globalization.RegionInfo::construct_internal_region_from_name", (Object* region, String* name) -> bool {
        const RegionInfoNameEntry* const found = byName(region_name_entries, text(name));
        if (!found) return false;
        const RegionInfoEntry& from = region_entries[found->at];
        set(region, "regionId", from.number);
        set(region, "iso2Name", word(from.iso2));
        set(region, "iso3Name", word(from.iso3));
        set(region, "win3Name", word(from.win3));
        set(region, "englishName", word(from.english));
        set(region, "nativeName", word(from.native));
        set(region, "currencySymbol", word(from.currencySymbol));
        set(region, "isoCurrencySymbol", word(from.currency));
        set(region, "currencyEnglishName", word(from.currencyEnglish));
        set(region, "currencyNativeName", word(from.currencyNative));
        return true;
    }),
};

} // namespace

void addCultureInternals() { addInternals(all, std::size(all)); }

} // namespace clr
