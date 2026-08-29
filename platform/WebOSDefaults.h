/*
 * What a control looks like when the app has not said.
 *
 * On iOS a bare <Switch> is a UISwitch and on Android it is a Material switch: the look
 * comes from the OS and costs the app nothing. A native app on webOS has no equivalent -
 * the television ships no control toolkit to bind to - so every pixel is drawn by this
 * port, and "unstyled" means whatever these numbers say.
 *
 * WHERE THEY COME FROM. LG's television UI is Enact, and its current theme is Limestone
 * (github.com/enactjs/limestone), whose colours are semantic tokens resolved out of
 * @enovaui/webos-tokens. The values below are the resolved dark-theme tokens, not guesses.
 * Sandstone, the previous theme, is on this set under /usr/palm/applications and is quoted
 * where it disagrees or where Limestone had no inline equivalent.
 *
 * THE UNIT, and the one trap in all of this. Limestone is written in ABSOLUTE PIXELS at
 * UHD: --primitive-font-size-78 is 78px, --primitive-radius-36 is 36px. Sandstone was
 * written in rem at 1080p, where the device's own resolution table says
 *
 *     name:"fhd", pxPerRem:24, width:1920, height:1080
 *     name:"uhd", pxPerRem:48, width:3840, height:2160
 *
 * so a Limestone pixel is half a Sandstone one, and the two agree exactly once you halve:
 * Limestone's 78px input text is Sandstone's 1.625rem. Everything here is 1080p, which is
 * what this port renders at. A 4K surface would want doubling, and nothing here does that
 * yet.
 *
 * THE OTHER HALF. js/theme.webos.js holds the same palette for the widgets built in
 * JavaScript - Switch, ActivityIndicator, Alert. The split is not arbitrary: a default that
 * changes LAYOUT has to be a style, because Yoga only sees what JavaScript sends it, while
 * one that only changes PAINT can stay here. Both files quote the same Limestone tokens, so
 * a value changed in one should be changed in the other.
 *
 * BORROWED vs CHOSEN. Every value says where it came from. "Limestone" and "Sandstone" are
 * measured. "Chosen" is this port's own, and each says why - usually because a web layout
 * gets an answer from CSS that Yoga has to be told instead.
 */
#pragma once

#include <QtGui/QColor>

namespace facebook::react::webos::defaults {

// --- palette: Limestone dark, resolved through @enovaui/webos-tokens ------------------
//
// Worth knowing if you have read Sandstone: Limestone went BACK to pure white. Sandstone's
// foreground was #e6e6e6, softened for an emissive panel; Limestone's on-background-main
// is plain #ffffff and it carries contrast by making surfaces lighter (#5b5d66 against
// Sandstone's #4c5059) rather than by dimming the text.
inline const QColor kForeground = QColor(QStringLiteral("#ffffff"));      // on-background-main
inline const QColor kForegroundSub = QColor(QStringLiteral("#b3b3b3"));   // on-background-sub
inline const QColor kSurface = QColor(QStringLiteral("#5b5d66"));         // surface-default
inline const QColor kSurfaceTrack = QColor(QStringLiteral("#696969"));    // surface-default-track
inline const QColor kError = QColor(QStringLiteral("#ff6e42"));  // on-background-default-error
inline const QColor kSpinnerSurface = QColor(QStringLiteral("#42444a"));  // surface-spinner

// Focus is not an outline on either theme. The control INVERTS: its surface goes white and
// its label goes near-black, with a drop shadow underneath it. Sandstone does the same with
// its own values. Nothing here draws that yet - WebOSView still paints a 4px white ring -
// and these are the two colours it would need.
inline const QColor kSurfaceFocused = QColor(QStringLiteral("#ffffff"));   // surface-default-focused
inline const QColor kOnSurfaceFocused = QColor(QStringLiteral("#262626")); // on-surface-main-focused

// --- metrics --------------------------------------------------------------------------

// Limestone: --semantic-radius-button is --primitive-radius-36, 36px at UHD.
inline constexpr float kControlRadius = 18.0f;

// Limestone's InputField, MEASURED rather than read: it states no height - the box comes
// from its padding and line box - so it was captured on the set and came out at 68. The 84
// here before was Sandstone's 3.5rem, which is the previous theme's answer to the same
// question and 16 too tall.
inline constexpr float kInputHeight = 68.0f;
inline constexpr float kInputPaddingX = 15.0f;

// Sandstone's InputField text is 1.25rem. Limestone's equivalent is --primitive-font-size-78,
// which is 39px here, and that is DELIBERATELY not taken: 39px overflows a box an app has
// sized itself, which is most of them, and React Native's own default is 14. This sits
// between the two - large enough to read at three metres, small enough not to break a
// layout that was written for a phone. It is the one number here chosen rather than copied.
inline constexpr float kInputFontSize = 30.0f;

// Focus. Neither Enact theme draws an outline - both set `outline:none` and INVERT the
// control, its surface going pale and its label near-black, lifted on a soft shadow.
// Inverting is right for a control and wrong for an arbitrary <View>, which is what most
// focusable things here are: painting a container's surface white would obliterate whatever
// it contains. So this port keeps a ring for the general case and takes the half of the
// treatment that composes with anything - the lift.
//
// Limestone's @lime-spotlight-focus-shadow is 0 24px 36px at UHD over a shadow colour of
// black at 0.35, so halved: down 12, blurred 18. CSS blur is two standard deviations.
inline const QColor kFocusRing = QColor(QStringLiteral("#ffffff"));  // surface-default-focused
inline constexpr float kFocusRingWidth = 4.0f;  // chosen: neither theme has a ring to copy
inline constexpr float kFocusShadowOffsetY = 12.0f;
inline constexpr float kFocusShadowBlur = 18.0f;
inline const QColor kFocusShadowColor = QColor(0, 0, 0, 89);  // black at 0.35

// Chosen, and derived rather than picked: an empty field has no text to measure, and
// without a floor it collapses to its padding and is invisible - the bug this file came
// from. Ten characters of the field's own font, so it scales with the text rather than
// being a magic width that only suits one size.
inline constexpr int kInputMinCharacters = 10;

}  // namespace facebook::react::webos::defaults
