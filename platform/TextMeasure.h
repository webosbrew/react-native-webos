/*
 * The one place the neutral side has to call into Qt.
 *
 * Fabric measures text during layout: ParagraphShadowNode asks TextLayoutManager, which is
 * a React class this port implements with QTextLayout. Everywhere else the dependency runs
 * the other way - the Qt layer calls React - and that direction needs nothing special,
 * because a universal build's two Qt halves both call the same single copy of React.
 *
 * This one runs backwards, and in a universal build that is a problem: the measurement has
 * to happen in whichever half is running, and neither half's copy can be the one the
 * neutral side links against. So the neutral side calls through a pointer, and the half
 * installs its own on the way up. One indirect call per paragraph measured, which is
 * nothing next to laying the text out.
 *
 * With RN_WEBOS_UNIVERSAL off there is only ever one half and the pointer is set once by
 * the same code that would otherwise have been called directly - kept identical rather
 * than compiled away, so the two configurations run the same path.
 */
#pragma once

#include <react/renderer/attributedstring/AttributedStringBox.h>
#include <react/renderer/attributedstring/ParagraphAttributes.h>
#include <react/renderer/textlayoutmanager/TextLayoutManager.h>

namespace facebook::react::webos {

using TextMeasureFn = TextMeasurement (*)(const AttributedStringBox &,
                                          const ParagraphAttributes &,
                                          const LayoutConstraints &);

// Called by the Qt half as it starts, before any surface exists. Not thread-safe and does
// not need to be: it happens once, on the way to running the application.
void setTextMeasureFn(TextMeasureFn measure);

// The Qt half's own installation, defined in TextMeasure.cpp beside the measuring itself.
// ReactHost calls it, so every entry point gets it without having to remember.
void installQtTextMeasurement();

}  // namespace facebook::react::webos
