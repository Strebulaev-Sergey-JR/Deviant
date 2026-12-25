#ifndef _WIN32
// Only what tests need: English as it is written in America.
#include "languages.h"

namespace clr::sys {

bool localeByName(const std::string& name, Locale& out) {
    const auto alike = [&](const char* other) { return name.size() == strlen(other) && !strcasecmp(name.c_str(), other); };
    if (!alike("en") && !alike("en-US") && !alike("en-US-POSIX")) return false;
    out.neutral = name.size() == 2;
    out.name = out.neutral ? "en" : "en-US";
    out.english = out.native = out.neutral ? "English" : "English (United States)";
    out.iso2 = "en";
    out.iso3 = "eng";
    out.win3 = "ENU";
    out.number = out.neutral ? 9 : 0x409;
    out.parent = out.neutral ? 0x7F : 9;
    out.ansi = 1252;
    out.oem = 437;
    if (!out.neutral) out.territory = "US";
    out.region = 244;
    out.region3 = "USA";
    out.regionEnglish = out.regionNative = "United States";
    out.currency = "USD";
    out.currencySymbol = "$";
    out.currencyEnglish = out.currencyNative = "US Dollar";
    out.infinity = "\xE2\x88\x9E";
    out.minusInfinity = "-\xE2\x88\x9E";
    out.monthDay = "MMMM d";
    out.longTimes = {"h:mm:ss tt", "hh:mm:ss tt", "H:mm:ss", "HH:mm:ss"};
    out.shortTimes = {"h:mm tt", "hh:mm tt", "H:mm", "HH:mm"};
    out.longDates = {"dddd, MMMM d, yyyy", "MMMM d, yyyy", "dddd, d MMMM, yyyy", "d MMMM, yyyy"};
    out.shortDates = {"M/d/yyyy", "M/d/yy", "MM/dd/yy", "MM/dd/yyyy", "yy/MM/dd", "yyyy-MM-dd", "dd-MMM-yy"};
    out.yearMonths = {"MMMM yyyy"};
    out.days = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    out.shortDays = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    out.shortestDays = {"Su", "Mo", "Tu", "We", "Th", "Fr", "Sa"};
    out.months = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December", ""};
    out.shortMonths = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec", ""};
    return true;
}
std::string localeByNumber(i32 number) { return number == 0x409 ? "en-US" : number == 9 ? "en" : ""; }
std::string currentLocale() { return ""; }
std::vector<std::string> localeNames() { return {"en", "en-US"}; }

} // namespace clr::sys
#endif
