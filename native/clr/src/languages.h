// How a language writes numbers, days and money.
#pragma once
#include "base.h"

namespace clr {

struct Locale {
    std::string name, english, native, iso2, iso3, win3, territory;       // territory: of its region, in two letters
    std::string regionEnglish, regionNative, region3, currencySymbol, currency, currencyEnglish, currencyNative;
    i32 number = 0x1000, parent = 0x7F, region = 0;
    i32 ansi = 1252, oem = 850, mac = 10000, ebcdic = 37;
    bool rightToLeft = false, neutral = false;
    std::string listSeparator = ",";
    // Numbers.
    std::string decimal = ".", group = ",", currencyDecimal = ".", currencyGroup = ",", minus = "-", plus = "+", percent = "%", perMille = "\xE2\x80\xB0", nan = "NaN", infinity = "Infinity", minusInfinity = "-Infinity";
    i32 digits = 2, currencyDigits = 2, groups[2] = {3, -1}, currencyGroups[2] = {3, -1}, negative = 1, currencyNegative = 0, currencyPositive = 0, percentNegative = 0, percentPositive = 0;
    // Days.
    std::string am = "AM", pm = "PM", timeSeparator = ":", monthDay = "MMMM dd";
    std::vector<std::string> longTimes, shortTimes, longDates, shortDates, yearMonths, days, shortDays, shortestDays, months, shortMonths, monthsInDates, shortMonthsInDates;
    i32 firstDay = 0, firstWeek = 0, calendar = 0x101;    // the calendar of today, in the words of the language
};

namespace sys {
bool localeByName(const std::string& name, Locale& out);
std::string localeByNumber(i32 number);                 // its name, empty when there is none
std::string currentLocale();
std::vector<std::string> localeNames();
}

} // namespace clr
