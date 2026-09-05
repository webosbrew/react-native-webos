/*
 * The fonts an app ships, and the two names each of them answers to.
 *
 * React Native has no font-loading API: an app declares `fontFamily: 'MaterialIcons'` on a
 * <Text> and expects the platform to already know what that means. iOS and Android make it
 * mean something in two DIFFERENT ways, and a font file is usually only right for one of
 * them:
 *
 *   iOS      matches the family recorded INSIDE the file - MaterialIcons.ttf calls itself
 *            "Material Icons", with a space
 *   Android  ignores the file's contents and matches the FILENAME STEM - the same file is
 *            "MaterialIcons", because it is assets/fonts/MaterialIcons.ttf
 *
 * react-native-vector-icons lives on that split. Its createIconSet() takes both spellings
 * and picks per platform (Platform.select({android: basename, default: family})), so on a
 * platform it has never heard of - Platform.OS === 'webos' - it falls to `default` and asks
 * for the iOS one. But an app ported from Android, or one that hardcodes the basename, asks
 * for the other. Both spellings are correct and neither is a mistake, so both resolve here.
 *
 * Qt has no opinion on either. QFontDatabase::addApplicationFont returns an id and
 * applicationFontFamilies(id) gives back only the families the file declares - the iOS
 * spelling. The filename never enters Qt at all, so the Android spelling has to be an alias
 * this file keeps.
 *
 * The mechanism is on every set: addApplicationFont, addApplicationFontFromData and
 * applicationFontFamilies are exported by all fourteen firmware dumps, webOS 3.23 through
 * 43.21 - so nothing here is gated on the television's generation.
 *
 * WHAT IS NOT RESOLVED, and the reason in each case:
 *
 *   the PostScript name    MaterialIcons.ttf's is "MaterialIcons-Regular", and iOS accepts
 *                          it where this does not. Qt 5 will not give it up -
 *                          applicationFontFamilies returns families, QFontDatabase has no
 *                          PostScript accessor at all - so answering it would mean parsing
 *                          the file's name table here. Nothing asks for it: every one of
 *                          react-native-vector-icons' nineteen fonts is reached by its
 *                          family or its stem.
 *   two files, one family  FontAwesome5_Regular.ttf and FontAwesome5_Solid.ttf both call
 *                          themselves "Font Awesome 5 Free" and differ only in STYLE name.
 *                          Their stems are distinct and both resolve, but both land on the
 *                          one family, and picking between them would need
 *                          QFont::setStyleName - which is a second value this cannot
 *                          return, since a family stack is one string. An app wanting the
 *                          solid face gets the regular one.
 */
#pragma once

#include <QtCore/QString>

namespace facebook::react::webos::fonts {

// Registers every font file the app ships, once per process.
//
// Two directories, in order:
//
//   <applicationDirPath>/fonts   what an ipk carries - scripts/package-webos.js copies the
//                                app's assets/fonts there, and applicationDirPath is the
//                                app's own directory both on a television and under the
//                                desktop host
//   $RN_WEBOS_FONTS              an override, which is how `rn-host --fonts <dir>` reaches
//                                this without the host having to link into the Qt layer's
//                                ABI seam. Additive, not a replacement.
//
// Must run after QGuiApplication exists (QFontDatabase needs a platform integration) and
// before anything measures text. ReactHost's constructor is both, and is the one place
// every entry point passes through - the television app, the desktop host and the tests.
void registerApplicationFonts();

// What to hand QFont::setFamily for a `fontFamily` an app asked for.
//
// Comma-separated, because that is the only font STACK this platform can express:
// QFont::setFamilies is Qt 5.13 and no firmware exports it, while QFontDatabase splits
// setFamily's string on commas on every generation - the trick WebOSDefaults.h's
// kFontFamily already rests on.
//
// Every name the app gave is resolved through the registration table and kept in order,
// and defaults::kFontFamily is appended behind them. That last step is the deliberate
// answer to "what happens when fontFamily names something nobody has": the text falls back
// to the same face unstyled text gets, rather than to whatever fontconfig happens to prefer
// - which on webOS 3 is Miso, a condensed clock face 24% narrower than the one LG's own UI
// reads in. Before this, naming a missing font and naming no font gave two different faces.
QString familyStackFor(const QString &fontFamily);

}  // namespace facebook::react::webos::fonts
