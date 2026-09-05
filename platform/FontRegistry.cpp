#include "FontRegistry.h"

#include "WebOSDefaults.h"

#include <glog/logging.h>

#include <QtCore/QByteArray>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QFileInfoList>
#include <QtCore/QStringList>
#include <QtGui/QFontDatabase>

#include <vector>

namespace facebook::react::webos::fonts {
namespace {

// Lower-cased one QChar at a time, which is TextSupport.cpp's mapCase and its reason: the
// 5.15 headers this compiles against make QString::toLower() an inline call to
// QString::toLower_helper, and webOS 1's Qt 5.0.0 exports no such symbol - only
// QChar::toLower(uint), which has been there since Qt 4. The two things per-character
// folding gives up, length-changing mappings and astral characters, cannot arise in a font
// family name.
QString foldCase(const QString &text) {
    QString folded;
    folded.reserve(text.length());
    for (const QChar character : text) {
        folded.append(character.toLower());
    }
    return folded;
}

// Spaces off both ends of one entry in a comma-separated stack. QString::trimmed() is the
// same trap as toLower(): trimmed_helper is absent from Qt 5.0.0.
QString trimSpace(const QString &text) {
    int first = 0;
    int last = text.length();
    while (first < last && text.at(first).isSpace()) ++first;
    while (last > first && text.at(last - 1).isSpace()) --last;
    return text.mid(first, last - first);
}

// One name an app may write, and the Qt family it means.
//
// A vector rather than a QHash because an app ships a handful of fonts at most - react-
// native-vector-icons' whole set is nineteen files, and two entries per file - so a linear
// scan is free, and insertion order is then the tie-break for a collision rather than
// whatever a hash happens to do.
struct Alias {
    QString folded;  // the name as the app might write it, case-folded
    QString family;  // what to hand QFont::setFamily
};

std::vector<Alias> &aliases() {
    static std::vector<Alias> table;
    return table;
}

// Written once, from registerApplicationFonts(), before the first frame; read afterwards
// from whichever thread is measuring or painting. No lock, because it is never written
// again - registerApplicationFonts() runs in ReactHost's constructor, and nothing measures
// text until React has a surface to measure it for.
void addAlias(const QString &name, const QString &family) {
    const QString folded = foldCase(trimSpace(name));
    if (folded.isEmpty()) {
        return;
    }
    for (const Alias &existing : aliases()) {
        if (existing.folded == folded) {
            // Two files claiming one name. First registered wins - which, given the sorted
            // scan below, is the alphabetically first file - and the loser is named,
            // because the symptom otherwise is one app's icons silently coming out of
            // another app's font.
            if (existing.family != family) {
                LOG(WARNING) << "[fonts] " << qPrintable(name) << " already means "
                             << qPrintable(existing.family) << ", not " << qPrintable(family);
            }
            return;
        }
    }
    aliases().push_back({folded, family});
}

// Every font file in one directory, or nothing if there is no such directory. Returns how
// many files Qt accepted.
int registerDirectory(const QString &path) {
    const QDir dir(path);
    if (!dir.exists()) {
        return 0;
    }

    int registered = 0;
    // Sorted, so that two runs over the same directory resolve a collision the same way.
    const QFileInfoList entries = dir.entryInfoList(QDir::Files, QDir::Name);
    for (const QFileInfo &entry : entries) {
        // The three containers `npx react-native-asset` will copy into an app. Matched
        // here rather than through QDir's name filters, which are case-insensitive on some
        // platforms and not others.
        const QString suffix = foldCase(entry.suffix());
        if (suffix != QLatin1String("ttf") && suffix != QLatin1String("otf") &&
            suffix != QLatin1String("ttc")) {
            continue;
        }

        const int id = QFontDatabase::addApplicationFont(entry.absoluteFilePath());
        if (id < 0) {
            LOG(WARNING) << "[fonts] " << qPrintable(entry.fileName()) << ": Qt refused it";
            continue;
        }
        const QStringList families = QFontDatabase::applicationFontFamilies(id);
        if (families.isEmpty()) {
            // Accepted and yet nameless. Nothing can ever ask for it, so say so rather
            // than leave an id nobody can reach.
            LOG(WARNING) << "[fonts] " << qPrintable(entry.fileName()) << ": no family name";
            continue;
        }

        // The iOS spelling: every family the file declares, under its own name.
        for (const QString &family : families) {
            addAlias(family, family);
        }
        // The Android spelling: the filename stem, pointing at the file's first family.
        // completeBaseName rather than baseName, so FontAwesome5_Solid.ttf keeps the
        // underscore half of its name.
        addAlias(entry.completeBaseName(), families.first());

        // Printed, because this line is the only place the filename-versus-family question
        // is answered with a fact rather than a guess: MaterialIcons.ttf prints
        // "Material Icons" here, and that is why the stem needs an alias at all.
        LOG(INFO) << "[fonts] " << qPrintable(entry.fileName()) << " -> "
                  << qPrintable(families.join(QStringLiteral(", ")));
        ++registered;
    }
    return registered;
}

// The registered family for one name, or the name unchanged when nothing was registered
// under it - in which case Qt's own matcher gets a look at it, since the television may
// have the font even though the app did not ship it.
QString resolve(const QString &name) {
    const QString folded = foldCase(name);
    for (const Alias &alias : aliases()) {
        if (alias.folded == folded) {
            return alias.family;
        }
    }
    return name;
}

}  // namespace

void registerApplicationFonts() {
    // ReactHost is constructed once per process on every entry point that exists, but the
    // class does not promise that, and registering a font file twice gives Qt two ids for
    // one family.
    static bool done = false;
    if (done) {
        return;
    }
    done = true;

    // What an ipk carries. applicationDirPath and not the working directory, for
    // ImageLoader's reason (platform/WebOSImageView.h): SAM starts an app from wherever it
    // pleases, and the app's own files are next to the executable.
    registerDirectory(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("fonts")));

    // The desktop host's --fonts, and a way to point a television build at a directory that
    // is not the one the ipk built. An environment variable rather than an argument because
    // this side of the process is inside a compat build's ABI seam and main() is not - the
    // same reason every other diagnostic switch in app/main.cpp is a qputenv.
    const QByteArray override = qgetenv("RN_WEBOS_FONTS");
    if (!override.isEmpty()) {
        const QString path = QString::fromLocal8Bit(override);
        if (registerDirectory(path) == 0) {
            // Worth a line: the failure this catches is a mistyped path, and its symptom is
            // every fontFamily falling back, which looks exactly like the bug this file
            // exists to fix.
            LOG(WARNING) << "[fonts] RN_WEBOS_FONTS=" << qPrintable(path) << ": no fonts there";
        }
    }
}

QString familyStackFor(const QString &fontFamily) {
    QString stack;
    // Split on commas by hand. QString::split's only overload the firmware exports takes
    // QString::SplitBehavior, which the 5.15 headers deprecate in favour of a
    // Qt::SplitBehavior overload that resolves to a symbol webOS 1 does not have; the loop
    // costs less than the workaround would.
    const int length = fontFamily.length();
    int start = 0;
    for (int i = 0; i <= length; ++i) {
        if (i != length && fontFamily.at(i) != QLatin1Char(',')) {
            continue;
        }
        const QString name = trimSpace(fontFamily.mid(start, i - start));
        start = i + 1;
        if (name.isEmpty()) {
            continue;
        }
        if (!stack.isEmpty()) {
            stack.append(QStringLiteral(", "));
        }
        stack.append(resolve(name));
    }

    if (stack.isEmpty()) {
        return defaults::kFontFamily;
    }
    stack.append(QStringLiteral(", "));
    stack.append(defaults::kFontFamily);
    return stack;
}

}  // namespace facebook::react::webos::fonts
