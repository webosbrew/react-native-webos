/*
 * What a control looks like when the app has not said.
 *
 * On iOS a bare <Switch> is a UISwitch and on Android it is a Material switch: the look
 * comes from the OS and costs the app nothing. A native app on webOS has no equivalent -
 * the television ships no control toolkit to bind to - so every pixel is drawn by this
 * port, and "unstyled" means whatever these numbers say.
 *
 * WHERE THEY COME FROM. LG's own applications are web apps built on Enact, and this set
 * carries Sandstone, its television theme, under
 * /usr/palm/applications/*\/node_modules/@enact. The values below are read out of the
 * compiled CSS of com.palm.app.settings rather than guessed, so an unstyled control here
 * looks like the rest of the television rather than like a phone.
 *
 * THE UNIT. Sandstone is written in `rem` and Enact sets the root size per screen. The
 * device says which: its own resolution table has
 *
 *     name:"fhd", pxPerRem:24, width:1920, height:1080
 *     name:"uhd", pxPerRem:48, width:3840, height:2160
 *
 * so at 1080p one rem is 24 pixels, and every number here is the rem value times 24. That
 * also means these are 1080p numbers: a 4K surface would want doubling, which is a
 * scaling question this port does not answer yet.
 *
 * BORROWED vs CHOSEN. Anything marked "Sandstone" is measured from that CSS. Anything
 * marked "chosen" is this port's own, because Sandstone had no equivalent - usually
 * because a web layout gets the answer from CSS that Yoga has to be told.
 */
#pragma once

#include <QtGui/QColor>

namespace facebook::react::webos::defaults {

// --- palette, measured from Sandstone -----------------------------------------------
//
// Note what is NOT here: pure white. Sandstone's foreground is #e6e6e6, by a wide margin
// its most used colour, because full white on a large emissive panel at three metres is
// harsh. Anything in this port that reaches for #ffffff is worth a second look.
inline const QColor kForeground = QColor(QStringLiteral("#e6e6e6"));  // text, 174 uses
inline const QColor kForegroundMuted = QColor(QStringLiteral("#abaeb3"));  // secondary
inline const QColor kForegroundDim = QColor(QStringLiteral("#7d848c"));   // placeholder
inline const QColor kSurface = QColor(QStringLiteral("#4c5059"));         // control body
inline const QColor kSurfaceRaised = QColor(QStringLiteral("#575e66"));
inline const QColor kSurfaceSunken = QColor(QStringLiteral("#2e3239"));
inline const QColor kAccent = QColor(QStringLiteral("#30ad6b"));  // selected, on
inline const QColor kDanger = QColor(QStringLiteral("#fb5656"));

// --- type scale, measured from Sandstone (rem x 24) ----------------------------------
inline constexpr float kFontSizeSmall = 18.0f;   // .75rem
inline constexpr float kFontSizeBody = 30.0f;    // 1.25rem, Sandstone's most common
inline constexpr float kFontSizeControl = 39.0f; // 1.625rem, button and input labels
inline constexpr float kFontSizeTitle = 54.0f;   // 2.25rem

// --- controls, measured from Sandstone -----------------------------------------------
// InputField: height 3.5rem, text 1.25rem, padding 0 .625rem, radius .25rem.
inline constexpr float kInputHeight = 84.0f;
inline constexpr float kInputPaddingX = 15.0f;
inline constexpr float kInputRadius = 6.0f;
// Button: height 3rem, radius .25rem, padding 0 1.25rem.
inline constexpr float kButtonHeight = 72.0f;

// Chosen, not borrowed: Sandstone's InputField is inline-flex and takes its width from the
// CSS around it, which Yoga cannot see. Without a minimum an empty field measures to
// nothing and is invisible, which is the bug this whole file came from - so an unstyled
// input is at least this wide.
inline constexpr float kInputMinWidth = 300.0f;

}  // namespace facebook::react::webos::defaults
