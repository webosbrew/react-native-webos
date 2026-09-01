/*
 * Case and trimming for ASCII text, because Qt's own are not on the televisions.
 *
 * QByteArray::toLower(), QByteArray::trimmed() and QString::toUpper() compile, against the
 * 5.15 headers this port builds with, into calls to toLower_helper, trimmed_helper and
 * toUpper_helper. Those symbols do not exist on webOS 2.2.3, 3.4.0 or 3.9.2 - they were
 * inline in the headers of that era, so the library exported nothing for them, and unlike
 * QString::toUtf8_helper and its neighbours in QtOldSymbols.cpp there is no older exported
 * function to forward to: `_ZNK7QString7toUpperEv` and `_ZNK10QByteArray7toLowerEv` are
 * missing from those dumps too. Checked, not assumed.
 *
 * The linker is happy either way - it binds them lazily - so this is invisible until the
 * firmware symbol check runs, or until a television reaches that line and the app dies.
 * It cost a red Build after exactly that: header parsing and an HTTP method reached for
 * three of them at once. platform/TextSupport.cpp's mapCase carries the same scar for
 * QString::toUpper().
 *
 * ASCII-only is not a compromise here, it is the correct semantics. Every caller is
 * handling an HTTP token - a method, a header name, a media type - and RFC 9110 defines
 * those as ASCII, case-insensitively. Locale-aware casing would be WRONG: in a Turkish
 * locale `toUpper("id")` gives "ID" with a dotted I, and a header named "ıd" matches
 * nothing. Qt's own QByteArray::toLower() is ASCII-only for the same reason.
 */
#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QString>

namespace facebook::react::webos {

inline QByteArray asciiLower(const QByteArray &text) {
    QByteArray out;
    out.reserve(text.size());
    for (int i = 0; i < text.size(); ++i) {
        const char c = text.at(i);
        out.append(c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c);
    }
    return out;
}

inline QByteArray asciiUpper(const QByteArray &text) {
    QByteArray out;
    out.reserve(text.size());
    for (int i = 0; i < text.size(); ++i) {
        const char c = text.at(i);
        out.append(c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c);
    }
    return out;
}

// The same set QByteArray::trimmed() removes: space, \t, \n, \v, \f, \r.
inline bool isAsciiSpace(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r';
}

inline QByteArray asciiTrimmed(const QByteArray &text) {
    int begin = 0;
    int end = text.size();
    while (begin < end && isAsciiSpace(text.at(begin))) {
        ++begin;
    }
    while (end > begin && isAsciiSpace(text.at(end - 1))) {
        --end;
    }
    return text.mid(begin, end - begin);
}

}  // namespace facebook::react::webos
