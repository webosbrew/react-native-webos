#include "PropAudit.h"

#include <QtCore/QtGlobal>

#include <glog/logging.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>

namespace facebook::react::webos {

namespace {

// Why a prop is not reported as a gap.
//
// `Handled` means the app gets the behaviour, not that this renderer is what provides it.
// React Native's own C++ does more above the renderer than is obvious - onLayout is emitted
// by the shadow tree, zIndex becomes paint order before any mutation is produced, and
// collapsable removes views entirely - so a prop can be absent from platform/ and still
// work. Assuming otherwise is how a duplicate onLayout got written - and the second event
// was not merely redundant, it was WRONG: it carried the frame origin the mounting layer
// has, which is the position after view flattening, (30, 30) for a view whose wrapper had
// been flattened away, where React Native reports the position relative to the parent in
// the SHADOW tree, which was (0, 0). The implementation that already existed was correct.
enum class Status {
    Handled,        // the renderer reads it
    Missing,        // it does not, and it should
    // The prop cannot arrive or cannot be delivered, for a reason outside this renderer -
    // React Native declares it only in a branch of a view config this platform does not
    // take, or the television offers nothing to deliver it through. Distinct from Missing,
    // because no amount of work here fixes it, and distinct from NotApplicable, because
    // the prop is perfectly meaningful on a television and an app is right to set it.
    Unreachable,
    NotApplicable,  // meaningless on a television, and saying so beats silence
};

struct Finding {
    std::string component;
    std::string prop;
    Status status;

    bool operator<(const Finding &o) const {
        return component != o.component ? component < o.component : prop < o.prop;
    }
};

// Deliberately leaked. The report runs from std::atexit, and an atexit handler registered
// before a static is constructed runs AFTER that static's destructor - so a set with normal
// storage duration is already destroyed by the time it would be printed, and the strings
// come out as garbage. Never destroying it is the fix, and the process is ending anyway.
std::set<Finding> &findings() {
    static auto *set = new std::set<Finding>();
    return *set;
}

void record(const char *component, const char *prop, Status status) {
    if (status == Status::Handled) {
        return;
    }
    findings().insert(Finding{component != nullptr ? component : "?", prop, status});
}

// Whether a field differs from the default a fresh instance carries.
//
// Float needs its own answer, and this is not a nicety: TextAttributes gives most of its
// numbers a default of quiet_NaN, and NaN compares unequal to everything including itself.
// A plain `!(a == b)` therefore reports every unset font size, line height and letter
// spacing on every text node in the app - a report that says everything is set says
// nothing at all.
template <typename T>
bool changed(const T &value, const T &fallback) {
    return !(value == fallback);
}

inline bool changed(Float value, Float fallback) {
    if (std::isnan(value) && std::isnan(fallback)) {
        return false;
    }
    return !(value == fallback);
}

// Compares one field against the same field of a default-constructed instance. A field that
// still holds its default was never set by the app, so it is not evidence of anything.
#define AUDIT(field, status)                                    \
    do {                                                        \
        if (changed(props.field, defaults.field)) {             \
            record(component, #field, status);                  \
        }                                                       \
    } while (false)

// The same, for a nested attribute bundle rather than the props themselves. Nesting is
// where this tool went blind: `textAttributes` and `paragraphAttributes` were each a single
// AUDIT line saying Handled, and a line like that is a claim about TWENTY-FIVE fields. It
// is how textShadowOffset, textShadowRadius and textShadowColor could be set by an app,
// read by nothing, and never once appear in a report from the tool built to find exactly
// that. Anything that is a struct of its own gets a function of its own now.
#define AUDIT_IN(object, field, status)                         \
    do {                                                        \
        if (changed(object.field, defaults.field)) {            \
            record(component, #field, status);                  \
        }                                                       \
    } while (false)

// Defined below, beside the other text auditing, but needed by <TextInput> which comes
// first in this file - both components carry the same two attribute bundles.
void auditTextAttributes(const char *component, const TextAttributes &attributes);
void auditParagraphAttributes(const char *component, const ParagraphAttributes &attributes);

}  // namespace

bool propAuditEnabled() {
    // Registered on first use rather than at a call site, so that the report happens
    // however the process ends - the host target exits straight after --grab, and an app
    // on a television is closed by SAM.
    static const bool enabled = [] {
        const bool on = qEnvironmentVariableIsSet("RN_WEBOS_PROPS");
        if (on) {
            std::atexit(reportPropAudit);
        }
        return on;
    }();
    return enabled;
}

void auditViewProps(const char *component, const ViewProps &props) {
    static const ViewProps defaults{};

    // Drawn.
    AUDIT(backgroundColor, Status::Handled);
    AUDIT(borderColors, Status::Handled);
    AUDIT(borderRadii, Status::Handled);
    AUDIT(boxShadow, Status::Handled);
    AUDIT(backgroundImage, Status::Handled);
    AUDIT(filter, Status::Handled);
    AUDIT(shadowColor, Status::Handled);
    AUDIT(shadowOffset, Status::Handled);
    AUDIT(shadowOpacity, Status::Handled);
    AUDIT(shadowRadius, Status::Handled);
    AUDIT(opacity, Status::Handled);
    AUDIT(transform, Status::Handled);
    AUDIT(pointerEvents, Status::Handled);
    AUDIT(collapsable, Status::Handled);
    AUDIT(events, Status::Handled);

    // Not drawn.
    // Would need a 3-D rotation to mean anything, and the transform decomposition here
    // keeps only rotation about z - a view can never face away.
    AUDIT(backfaceVisibility, Status::Missing);
    // React Native puts only gradients in backgroundImage, and these three describe how a
    // raster background is tiled and placed. Nothing can arrive for them to act on.
    AUDIT(backgroundPosition, Status::NotApplicable);
    AUDIT(backgroundRepeat, Status::NotApplicable);
    AUDIT(backgroundSize, Status::NotApplicable);
    AUDIT(borderCurves, Status::Missing);
    AUDIT(borderStyles, Status::Handled);
    // View flattening, decided in ViewShadowNode - a renderer never sees the views it
    // removes.
    AUDIT(collapsableChildren, Status::Handled);
    AUDIT(cursor, Status::NotApplicable);  // a remote has no cursor to change
    AUDIT(hitSlop, Status::Handled);
    AUDIT(isolation, Status::Handled);
    AUDIT(mixBlendMode, Status::Handled);
    // Emitted by React Native's own shadow tree, not by this renderer:
    // ShadowTree::emitLayoutEvents (ShadowTree.cpp:574) checks viewProps.onLayout and calls
    // the event emitter itself. Which is why it sat in this table as missing until someone
    // implemented it a second time and got two events per layout.
    AUDIT(onLayout, Status::Handled);
    AUDIT(outlineColor, Status::Handled);
    AUDIT(outlineOffset, Status::Handled);
    AUDIT(outlineStyle, Status::Handled);
    AUDIT(outlineWidth, Status::Handled);
    AUDIT(removeClippedSubviews, Status::Missing);
    AUDIT(shouldRasterize, Status::Missing);
    // React Native's, not this renderer's: resolveTransform bakes the origin into the
    // matrix as a translation relative to the centre, which is the origin QQuickItem
    // already rotates about. Measured against theory to within 0.2 of a pixel.
    AUDIT(transformOrigin, Status::Handled);
    // Also React Native's: ConcreteViewShadowNode sets orderIndex_ from zIndex and the
    // shadow tree sorts before it emits mutations, so the paint order arrives correct.
    AUDIT(zIndex, Status::Handled);

    // Accessibility. `accessible` is what makes an app navigable by remote, so it earns its
    // keep; the rest is unread.
    AUDIT(accessible, Status::Handled);
    AUDIT(accessibilityActions, Status::Unreachable);
    AUDIT(accessibilityElementsHidden, Status::Handled);
    AUDIT(accessibilityHint, Status::Unreachable);
    AUDIT(accessibilityLabel, Status::Unreachable);
    AUDIT(accessibilityLabelledBy, Status::Missing);
    AUDIT(accessibilityLanguage, Status::Unreachable);
    AUDIT(accessibilityLiveRegion, Status::Unreachable);
    AUDIT(accessibilityOrder, Status::Missing);
    AUDIT(accessibilityRole, Status::Handled);
    AUDIT(accessibilityState, Status::Handled);
    AUDIT(accessibilityValue, Status::Unreachable);
    AUDIT(accessibilityViewIsModal, Status::Handled);
    AUDIT(importantForAccessibility, Status::Handled);
    AUDIT(onAccessibilityAction, Status::Unreachable);
    AUDIT(onAccessibilityEscape, Status::Missing);
    AUDIT(onAccessibilityTap, Status::Missing);
    AUDIT(role, Status::Missing);
    AUDIT(testId, Status::Handled);
    AUDIT(accessibilityIgnoresInvertColors, Status::NotApplicable);
    AUDIT(accessibilityLargeContentTitle, Status::NotApplicable);
    AUDIT(accessibilityRespondsToUserInteraction, Status::NotApplicable);
    AUDIT(accessibilityShowsLargeContentViewer, Status::NotApplicable);
    AUDIT(accessibilityTraits, Status::NotApplicable);  // iOS's own spelling
    AUDIT(onAccessibilityMagicTap, Status::NotApplicable);
}

void auditImageProps(const char *component, const ImageProps &props) {
    static const ImageProps defaults{};

    AUDIT(sources, Status::Handled);
    AUDIT(resizeMode, Status::Handled);
    AUDIT(tintColor, Status::Handled);
    AUDIT(blurRadius, Status::Handled);

    // A nine-slice: WebOSImageView::buildQuads draws nine quads when this is set, so the
    // corners of a stretched button background keep their size. It was Missing.
    AUDIT(capInsets, Status::Handled);
    AUDIT(defaultSource, Status::Handled);
    // Both were Unreachable for the reason the note gave - Android-only in React Native's
    // view config, so they never arrived. js/ImageViewNativeComponent.webos.js declares
    // them itself now, which was the view-config change that note was asking for.
    AUDIT(fadeDuration, Status::Handled);
    AUDIT(loadingIndicatorSource, Status::Handled);
    // Deliberately not declared, rather than merely absent: overlayColor exists because
    // Android cannot mask a rounded image and composites it over a colour instead. This
    // renderer masks the corners for real, so there is nothing for it to do. See the note
    // in js/ImageViewNativeComponent.webos.js.
    AUDIT(overlayColor, Status::Unreachable);
    // Android-only in React Native's view config, and this platform takes the iOS branch
    // where a renderer is expected to emit unconditionally - which it now does.
    AUDIT(shouldNotifyLoadEvents, Status::Unreachable);
    AUDIT(internal_analyticTag, Status::NotApplicable);
    AUDIT(progressiveRenderingEnabled, Status::NotApplicable);
    AUDIT(resizeMethod, Status::NotApplicable);
    AUDIT(resizeMultiplier, Status::NotApplicable);
}

void auditTextInputProps(const char *component, const WebOSTextInputProps &props) {
    static const WebOSTextInputProps defaults{};

    AUDIT(text, Status::Handled);
    AUDIT(placeholder, Status::Handled);
    AUDIT(placeholderTextColor, Status::Handled);
    AUDIT(editable, Status::Handled);
    AUDIT(multiline, Status::Handled);
    auditTextAttributes(component, props.textAttributes);
    auditParagraphAttributes(component, props.paragraphAttributes);

    AUDIT(autoCapitalize, Status::Handled);
    AUDIT(autoFocus, Status::Handled);
    AUDIT(cursorColor, Status::Handled);
    // Resolved in JavaScript: TextInput.webos.js sends `value ?? defaultValue` as `text`,
    // so it never reaches C++ as itself.
    AUDIT(defaultValue, Status::Handled);
    AUDIT(maxLength, Status::Handled);
    // Read by WebOSTextInputView::applyTextInputProps, which refuses an incoming `text`
    // whose count is behind the changes the field has already emitted. Handled in the sense
    // the enum above means it - the renderer acts on it - and specifically NOT a claim that
    // a controlled field has been watched losing a race on a television. The one burst this
    // desktop can produce (rn-host --type, delivered in a single synchronous loop) does not
    // lose it: React batches all six keys into one render, and because every change event
    // carries the whole value rather than a delta, the value that render sends back is
    // already the final one. This is a guard against the shapes that DO race - an app
    // re-rendering from a timer or a network reply while the viewer is typing - and it is
    // honest to record it as untested under load rather than as a bug that was seen.
    AUDIT(mostRecentEventCount, Status::Handled);
    AUDIT(readOnly, Status::Handled);
    AUDIT(selectionColor, Status::Handled);
    AUDIT(submitBehavior, Status::Handled);

    AUDIT(acceptDragAndDropTypes, Status::NotApplicable);
    AUDIT(disableKeyboardShortcuts, Status::NotApplicable);
    AUDIT(selectionHandleColor, Status::NotApplicable);
    AUDIT(underlineColorAndroid, Status::NotApplicable);

    // --- and the webOS-side props, which are the whole of issue #29 -----------------
    //
    // Every one of these was absent from BaseTextInputProps, absent from
    // js/TextInput.webos.js's validAttributes, and therefore absent from this report as
    // well - a report that cannot see a prop cannot say it is missing, so nineteen traits
    // and a plaintext password field looked, from here, like an input with nothing wrong
    // with it. They are carried in WebOSTextInputProps now whether this renderer acts on
    // them or not, precisely so that the ones it cannot act on say so out loud.

    // Read by WebOSTextInputView. The keyboard-facing four are Handled in the sense this
    // enum means it - the renderer reads them and states them as Qt input method hints -
    // and not in the sense that anyone has watched LG's keyboard obey. That far end is
    // another process on a television and cannot be checked from a desktop; see the note
    // in WebOSTextInputView::inputHints.
    AUDIT(secureTextEntry, Status::Handled);
    AUDIT(keyboardType, Status::Handled);
    AUDIT(inputMode, Status::Handled);
    AUDIT(returnKeyType, Status::Handled);
    AUDIT(enterKeyHint, Status::Handled);
    AUDIT(autoCorrect, Status::Handled);
    AUDIT(spellCheck, Status::Handled);
    AUDIT(caretHidden, Status::Handled);
    AUDIT(selectTextOnFocus, Status::Handled);
    AUDIT(clearTextOnFocus, Status::Handled);
    AUDIT(showSoftInputOnFocus, Status::Handled);
    AUDIT(enablesReturnKeyAutomatically, Status::Handled);
    AUDIT(rows, Status::Handled);

    // Autofill, in all three of its spellings. Unreachable rather than NotApplicable: a
    // television is a perfectly reasonable place to want a password filled in - it is the
    // device where typing one is worst - and an app is right to ask. There is simply
    // nothing at this end to ask. webOS has no autofill provider, no keychain a third-party
    // app may read, and an on-screen keyboard that fills nothing. Implementing these here
    // would mean inventing a credential store, which is not a renderer's business.
    AUDIT(autoComplete, Status::Unreachable);
    AUDIT(textContentType, Status::Unreachable);
    AUDIT(importantForAutofill, Status::Unreachable);

    // Four iOS affordances with no counterpart here, named rather than left silent so that
    // nobody implements them and nobody wonders why they were skipped.
    //
    // contextMenuHidden hides a cut/copy/paste menu that needs a selection gesture a remote
    // does not have - the same reason <TextInput> has no selection at all: no shift to hold
    // with an arrow, no drag over glyphs, and no long-press convention for text on a
    // television. clearButtonMode places a button inside the field, and
    // inputAccessoryViewID pins a view above the keyboard: both are pressed with a finger,
    // and neither is reachable by the only input a television has. keyboardAppearance picks
    // between a light and a dark keyboard, and LG's has one appearance.
    AUDIT(contextMenuHidden, Status::NotApplicable);
    AUDIT(clearButtonMode, Status::NotApplicable);
    AUDIT(inputAccessoryViewID, Status::NotApplicable);
    AUDIT(keyboardAppearance, Status::NotApplicable);
}

namespace {

// Every field of the bundle that carries how text LOOKS. Called for <Text> and for
// <TextInput>, which both have one.
void auditTextAttributes(const char *component, const TextAttributes &attributes) {
    static const TextAttributes defaults{};

    AUDIT_IN(attributes, foregroundColor, Status::Handled);
    AUDIT_IN(attributes, backgroundColor, Status::Handled);
    AUDIT_IN(attributes, fontFamily, Status::Handled);
    AUDIT_IN(attributes, fontSize, Status::Handled);
    AUDIT_IN(attributes, fontSizeMultiplier, Status::Handled);
    AUDIT_IN(attributes, fontWeight, Status::Handled);
    AUDIT_IN(attributes, fontStyle, Status::Handled);
    AUDIT_IN(attributes, letterSpacing, Status::Handled);
    AUDIT_IN(attributes, alignment, Status::Handled);
    AUDIT_IN(attributes, textDecorationLineType, Status::Handled);
    // Applied before layout, in the helper both toQString and formatsFor use.
    AUDIT_IN(attributes, textTransform, Status::Handled);
    // The height of the line BOX, imposed by hand - Qt has no such setting. Passed to
    // measuring and painting from one place, since it changes how tall the text is.
    AUDIT_IN(attributes, lineHeight, Status::Handled);
    // The three this whole audit exists to have caught. Drawn now - a second geometry node
    // under the glyphs, blurred by the same pass the box shadow uses.
    AUDIT_IN(attributes, textShadowOffset, Status::Handled);
    AUDIT_IN(attributes, textShadowRadius, Status::Handled);
    AUDIT_IN(attributes, textShadowColor, Status::Handled);

    // Read by nothing here. Stated one field at a time, because "textAttributes: Handled"
    // is what hid the shadow for as long as it was hidden.
    AUDIT_IN(attributes, opacity, Status::Missing);
    AUDIT_IN(attributes, fontVariant, Status::Missing);

    AUDIT_IN(attributes, baseWritingDirection, Status::Missing);
    AUDIT_IN(attributes, lineBreakMode, Status::Missing);
    AUDIT_IN(attributes, textDecorationColor, Status::Missing);
    AUDIT_IN(attributes, textDecorationStyle, Status::Missing);
    AUDIT_IN(attributes, isPressable, Status::Missing);
    AUDIT_IN(attributes, layoutDirection, Status::Missing);
    AUDIT_IN(attributes, accessibilityRole, Status::Missing);
    AUDIT_IN(attributes, role, Status::Missing);

    // Nothing here supplies a system text scale for these to gate or bound - the multiplier
    // that is applied is the app's own, unconditionally - so an app setting them gets the
    // same result either way rather than a missing behaviour.
    AUDIT_IN(attributes, allowFontScaling, Status::NotApplicable);
    AUDIT_IN(attributes, maxFontSizeMultiplier, Status::NotApplicable);
    AUDIT_IN(attributes, dynamicTypeRamp, Status::NotApplicable);  // iOS Dynamic Type
    AUDIT_IN(attributes, lineBreakStrategy, Status::NotApplicable);  // an iOS typesetter
    // Selection, which needs a gesture a remote does not have. Same reason as isSelectable.
    AUDIT_IN(attributes, isHighlighted, Status::NotApplicable);
}

// And the bundle that carries how it is BROKEN INTO LINES - the same nesting, the same
// blind spot. Only maximumNumberOfLines was ever read.
void auditParagraphAttributes(const char *component, const ParagraphAttributes &attributes) {
    static const ParagraphAttributes defaults{};

    AUDIT_IN(attributes, maximumNumberOfLines, Status::Handled);
    // Acts only when maximumNumberOfLines actually cut the text short, which is also when
    // React Native means it to.
    AUDIT_IN(attributes, ellipsizeMode, Status::Handled);


    AUDIT_IN(attributes, textBreakStrategy, Status::Missing);
    AUDIT_IN(attributes, textAlignVertical, Status::Missing);
    // Shrink-to-fit, and its three bounds, which only mean anything together. The text is
    // laid out again at smaller whole pixel sizes until it stops overflowing either the box's
    // height or maximumNumberOfLines, and every fragment comes down by the same factor so
    // their sizes stay in proportion. All four are read in TextSupport's fitFontToBox.
    //
    // minimumFontSize and maximumFontSize have no <Text> prop of their own in React Native's
    // JavaScript - only adjustsFontSizeToFit and minimumFontScale are in Text's view config -
    // but conversions.h parses all four out of the raw props, so an app can set them and this
    // audit is about what arrives rather than about what is documented.
    AUDIT_IN(attributes, adjustsFontSizeToFit, Status::Handled);
    AUDIT_IN(attributes, minimumFontSize, Status::Handled);
    AUDIT_IN(attributes, maximumFontSize, Status::Handled);
    AUDIT_IN(attributes, minimumFontScale, Status::Handled);

    // Android's own typesetting, named for it in ReactCommon.
    AUDIT_IN(attributes, includeFontPadding, Status::NotApplicable);
    AUDIT_IN(attributes, android_hyphenationFrequency, Status::NotApplicable);
}

}  // namespace

void auditParagraphProps(const char *component, const ParagraphProps &props) {
    static const ParagraphProps defaults{};

    auditTextAttributes(component, props.textAttributes);
    auditParagraphAttributes(component, props.paragraphAttributes);
    // Selecting text needs a gesture and a remote has none - no shift to hold with an
    // arrow, no drag over glyphs, no long-press convention. Same reason <TextInput> has no
    // selection; see the caret_ note in WebOSTextInputView.h.
    AUDIT(isSelectable, Status::NotApplicable);
    AUDIT(onTextLayout, Status::Handled);
}

void auditScrollViewProps(const char *component, const ScrollViewProps &props) {
    static const ScrollViewProps defaults{};

    AUDIT(contentOffset, Status::Handled);
    AUDIT(horizontal, Status::Handled);

    AUDIT(automaticallyAdjustContentInsets, Status::Missing);
    // Unimplementable until #28, and only because of what #28 turned out to be: this port
    // had no idea where LG's on-screen keyboard was, so a scroll view could not get out
    // from under a panel whose rectangle nothing had ever read. It reaches C++ now
    // (keyboardPanelRect(), platform/ReactHost.h) and WebOSScrollView acts on it - the
    // covered part of the view's own rectangle becomes a content inset, which both widens
    // the scrollable range and shortens the band a focused row is revealed into, and a
    // panel that appears over an already focused row lifts it.
    //
    // Handled in the sense this enum means it, with two things named rather than left for
    // someone to discover. The INVERTED case - the panel covering what the mirror puts at
    // the item's top - is reasoned from mirrorParity() and has not been watched on a set;
    // #28's device work was a form, not an inverted list. And the scroll INDICATOR is not
    // inset with the content, deliberately: that is a different prop, the one immediately
    // below, and it is still Missing.
    AUDIT(automaticallyAdjustKeyboardInsets, Status::Handled);
    AUDIT(automaticallyAdjustsScrollIndicatorInsets, Status::Missing);
    AUDIT(centerContent, Status::Handled);
    AUDIT(contentInset, Status::Handled);
    AUDIT(contentInsetAdjustmentBehavior, Status::Missing);
    // Both halves of it: how FAR a release coasts, which is the retention factor read as
    // React Native reads it - the sum of a decaying series, so 'normal' (0.998) travels
    // five times as far as 'fast' (0.99) from the same speed - and how long the coast
    // takes, which is that same decay solved for time. See WebOSScrollView::flickProjection.
    AUDIT(decelerationRate, Status::Handled);
    // The axis is fixed when the drag slop breaks and held until release, which is what
    // makes it a lock rather than a preference. See WebOSScrollView::beginOrContinueDrag.
    AUDIT(directionalLockEnabled, Status::Handled);
    // It has something to disable now. While a release only ever settled to the nearest
    // snap point this prop asked for what already happened; a flick projects past that
    // point, sometimes several of them, so "stop at the next one however hard the gesture
    // was" is a real instruction and settleTarget carries it out by measuring from the
    // release position rather than from the end of the coast.
    AUDIT(disableIntervalMomentum, Status::Handled);
    AUDIT(indicatorStyle, Status::Handled);
    AUDIT(isInvertedVirtualizedList, Status::Missing);
    // NOT NotApplicable, which is what it looks like from a distance: a television is all
    // remote and no finger, so "dismiss the keyboard when the viewer drags" sounds like a
    // prop about a gesture this platform does not have. It has one. LG's Magic Remote is a
    // pointer, the desktop host has a mouse, and WebOSScrollView implements a real drag on
    // both - so `on-drag` names a moment that exists here, and the renderer acts on it by
    // blurring the focused field, which is the only thing that lowers LG's panel and is
    // also what dismissal means on iOS. `interactive` is answered as `on-drag`, because the
    // half of it that tracks the finger needs to move a panel another process draws.
    //
    // Handled in the same qualified sense as <TextInput>'s keyboard-facing props above -
    // the renderer reads it and acts, and nobody has watched a set obey. The specific
    // unknown is written out in WebOSScrollView::dismissKeyboardForDrag: while the panel is
    // up the ARROWS drive it rather than the app (measured), and if the pointer is captured
    // the same way then the trigger cannot be reached on a television and this is inert.
    // Inert, not wrong - it does nothing at all unless a panel is actually up.
    AUDIT(keyboardDismissMode, Status::Handled);
    AUDIT(maintainVisibleContentPosition, Status::Missing);
    AUDIT(pagingEnabled, Status::Handled);
    // Android-only in React Native's own view config, and this platform falls to the iOS
    // branch - so it never reaches C++ and the indicators fade, as they do on iOS.
    AUDIT(persistentScrollbar, Status::Unreachable);
    AUDIT(scrollEnabled, Status::Handled);
    AUDIT(scrollEventThrottle, Status::Handled);
    AUDIT(scrollIndicatorInsets, Status::Handled);
    AUDIT(scrollToOverflowEnabled, Status::Missing);
    AUDIT(scrollsToTop, Status::Missing);
    AUDIT(showsHorizontalScrollIndicator, Status::Handled);
    AUDIT(showsVerticalScrollIndicator, Status::Handled);
    AUDIT(snapToAlignment, Status::Handled);
    AUDIT(snapToEnd, Status::Handled);
    AUDIT(snapToInterval, Status::Handled);
    // react-native-tvos' focus-scroll knobs, on BaseScrollViewProps rather than a TV-only
    // header - so they reach every ScrollView, and this port answers both.
    AUDIT(scrollAnimationEnabled, Status::Handled);
    AUDIT(snapToItemPadding, Status::Handled);
    AUDIT(snapToOffsets, Status::Handled);
    AUDIT(snapToStart, Status::Handled);

    // A television has no rubber band to stretch, no pinch to zoom, and no mouse whose
    // drag could be cancelled. Named rather than left silent, so that nobody implements
    // them and nobody wonders why they were skipped.
    AUDIT(alwaysBounceHorizontal, Status::NotApplicable);
    AUDIT(alwaysBounceVertical, Status::NotApplicable);
    AUDIT(bounces, Status::NotApplicable);
    AUDIT(bouncesZoom, Status::NotApplicable);
    AUDIT(canCancelContentTouches, Status::NotApplicable);
    AUDIT(endDraggingSensitivityMultiplier, Status::NotApplicable);
    AUDIT(maximumZoomScale, Status::NotApplicable);
    AUDIT(minimumZoomScale, Status::NotApplicable);
    AUDIT(pinchGestureEnabled, Status::NotApplicable);
    AUDIT(zoomScale, Status::NotApplicable);
}

void reportPropAudit() {
    if (!propAuditEnabled() || findings().empty()) {
        return;
    }
    std::map<Status, int> counts;
    for (const Finding &finding : findings()) {
        ++counts[finding.status];
    }

    // Assembled and then logged once, rather than written in three or four pieces. It
    // was one sentence built up by successive fprintfs, and glog gives every LOG() its own
    // prefixed line - so the same code written the same way would arrive as four lines with
    // three of them starting mid-sentence.
    std::string summary = "[props] " + std::to_string(counts[Status::Missing]) +
                          " set by the app and not implemented";
    if (counts[Status::Unreachable] > 0) {
        summary += ", " + std::to_string(counts[Status::Unreachable]) +
                   " that cannot reach this platform";
    }
    if (counts[Status::NotApplicable] > 0) {
        summary += ", " + std::to_string(counts[Status::NotApplicable]) +
                   " not applicable to this platform";
    }
    LOG(INFO) << summary;

    for (const Finding &finding : findings()) {
        const char *note = "";
        switch (finding.status) {
            case Status::NotApplicable:
                note = " (not applicable on a television)";
                break;
            case Status::Unreachable:
                note = " (cannot reach this platform)";
                break;
            default:
                break;
        }
        LOG(INFO) << "[props] " << finding.component << ": " << finding.prop << note;
    }
    fflush(stderr);
}

}  // namespace facebook::react::webos
