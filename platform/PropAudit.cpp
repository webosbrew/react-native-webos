#include "PropAudit.h"

#include <QtCore/QtGlobal>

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
// work. Assuming otherwise is how a duplicate onLayout got written; see docs/PORTING.md.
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

// Compares one field against the same field of a default-constructed instance. A field that
// still holds its default was never set by the app, so it is not evidence of anything.
#define AUDIT(field, status)                                    \
    do {                                                        \
        if (!(props.field == defaults.field)) {                 \
            record(component, #field, status);                  \
        }                                                       \
    } while (false)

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
    // Still reported, and deliberately, even though isolation IS read - see
    // WebOSView::effectiveBlendMode. What it is for is giving a subtree a backdrop of its
    // own, and that needs the render target this port does not have; bounding an inherited
    // mode is a side effect, not the feature. An app that sets it should hear so.
    AUDIT(isolation, Status::Missing);
    AUDIT(mixBlendMode, Status::Handled);
    // Emitted by React Native's own shadow tree (ShadowTree.cpp), not by this renderer -
    // which is why it was in this table as missing until someone implemented it a second
    // time and got duplicate events. See docs/PORTING.md.
    AUDIT(onLayout, Status::Handled);
    AUDIT(outlineColor, Status::Handled);
    AUDIT(outlineOffset, Status::Handled);
    // Implemented and not arriving - see WebOSView::updateOutline. borderStyle, which is
    // the same three values through the same shader, does work.
    AUDIT(outlineStyle, Status::Unreachable);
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

    AUDIT(capInsets, Status::Missing);
    AUDIT(defaultSource, Status::Handled);
    // Implemented, but Android-only in the view config so it never arrives here. Making
    // it live is a view-config change, not a renderer one.
    AUDIT(fadeDuration, Status::Unreachable);
    AUDIT(loadingIndicatorSource, Status::Unreachable);
    AUDIT(overlayColor, Status::Unreachable);
    // Android-only in React Native's view config, and this platform takes the iOS branch
    // where a renderer is expected to emit unconditionally - which it now does.
    AUDIT(shouldNotifyLoadEvents, Status::Unreachable);
    AUDIT(internal_analyticTag, Status::NotApplicable);
    AUDIT(progressiveRenderingEnabled, Status::NotApplicable);
    AUDIT(resizeMethod, Status::NotApplicable);
    AUDIT(resizeMultiplier, Status::NotApplicable);
}

void auditTextInputProps(const char *component, const BaseTextInputProps &props) {
    static const BaseTextInputProps defaults{};

    AUDIT(text, Status::Handled);
    AUDIT(placeholder, Status::Handled);
    AUDIT(placeholderTextColor, Status::Handled);
    AUDIT(editable, Status::Handled);
    AUDIT(multiline, Status::Handled);
    AUDIT(paragraphAttributes, Status::Handled);

    AUDIT(autoCapitalize, Status::Handled);
    AUDIT(autoFocus, Status::Handled);
    AUDIT(cursorColor, Status::Handled);
    // Resolved in JavaScript: TextInput.webos.js sends `value ?? defaultValue` as `text`,
    // so it never reaches C++ as itself.
    AUDIT(defaultValue, Status::Handled);
    AUDIT(maxLength, Status::Handled);
    AUDIT(mostRecentEventCount, Status::Missing);
    AUDIT(readOnly, Status::Handled);
    AUDIT(selectionColor, Status::Handled);
    AUDIT(submitBehavior, Status::Handled);

    AUDIT(acceptDragAndDropTypes, Status::NotApplicable);
    AUDIT(disableKeyboardShortcuts, Status::NotApplicable);
    AUDIT(selectionHandleColor, Status::NotApplicable);
    AUDIT(underlineColorAndroid, Status::NotApplicable);
}

void auditParagraphProps(const char *component, const ParagraphProps &props) {
    static const ParagraphProps defaults{};

    AUDIT(paragraphAttributes, Status::Handled);
    // Selecting text needs a gesture and a remote has none - no shift to hold with an
    // arrow, no drag over glyphs, no long-press convention. Same reason <TextInput> has no
    // selection; see docs/PORTING.md.
    AUDIT(isSelectable, Status::NotApplicable);
    AUDIT(onTextLayout, Status::Handled);
}

void auditScrollViewProps(const char *component, const ScrollViewProps &props) {
    static const ScrollViewProps defaults{};

    AUDIT(contentOffset, Status::Handled);
    AUDIT(horizontal, Status::Handled);

    AUDIT(automaticallyAdjustContentInsets, Status::Missing);
    AUDIT(automaticallyAdjustKeyboardInsets, Status::Missing);
    AUDIT(automaticallyAdjustsScrollIndicatorInsets, Status::Missing);
    AUDIT(centerContent, Status::Handled);
    AUDIT(contentInset, Status::Handled);
    AUDIT(contentInsetAdjustmentBehavior, Status::Missing);
    AUDIT(decelerationRate, Status::Handled);
    AUDIT(directionalLockEnabled, Status::Missing);
    // Nothing to disable: it exists to stop momentum carrying a scroll past the snap point
    // next to where the finger left, and this settles to the nearest point by construction.
    AUDIT(disableIntervalMomentum, Status::Handled);
    AUDIT(indicatorStyle, Status::Handled);
    AUDIT(isInvertedVirtualizedList, Status::Missing);
    AUDIT(keyboardDismissMode, Status::Missing);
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

    fprintf(stderr, "\n[props] %d set by the app and not implemented",
            counts[Status::Missing]);
    if (counts[Status::Unreachable] > 0) {
        fprintf(stderr, ", %d that cannot reach this platform", counts[Status::Unreachable]);
    }
    if (counts[Status::NotApplicable] > 0) {
        fprintf(stderr, ", %d not applicable to this platform",
                counts[Status::NotApplicable]);
    }
    fprintf(stderr, "\n");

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
        fprintf(stderr, "[props] %s: %s%s\n", finding.component.c_str(),
                finding.prop.c_str(), note);
    }
    fflush(stderr);
}

}  // namespace facebook::react::webos
