/*
 * What an app asks for that this platform does not do.
 *
 * There was already a check for unimplemented *components* - RN_WEBOS_COMPONENTS=1 prints
 * "plain view for <X>" when a component falls back to a plain view. There was nothing for
 * props, and props are where the gaps actually are: a component either exists or it does
 * not, but a component can exist and quietly ignore two thirds of what is set on it.
 *
 * Finding those by reading the source does not work well. Grepping platform/ for a prop
 * name matches comments as readily as code, so it over-reports; and it cannot see the case
 * that matters most, which is an app using a prop nobody thought to look for.
 *
 * So this asks the app instead. For every mounted view it compares the props against a
 * default-constructed instance of the same type: anything that differs is something the app
 * deliberately set. That is checked against an explicit table of what this platform reads,
 * and anything set-but-not-read is reported once.
 *
 *     [props] View: boxShadow is set but not implemented
 *     [props] ScrollView: pagingEnabled is set but not implemented
 *
 * The table is written by hand because there is no way to observe "the renderer read this
 * field". That is a small maintenance cost with a useful property: implementing a prop
 * means deleting a line from the table, and a line that should have been deleted shows up
 * as a prop reported as missing when it is not.
 *
 * Off unless asked for: `-p propLog=1` on a television, RN_WEBOS_PROPS=1 anywhere.
 */
#pragma once

// This platform's own text input props rather than the shared BaseTextInputProps: the props
// the audit most needs to name - secureTextEntry and the rest of #29 - are the ones the
// shared class does not have.
#include "WebOSTextInputProps.h"

#include <react/renderer/components/image/ImageProps.h>
#include <react/renderer/components/scrollview/ScrollViewProps.h>
#include <react/renderer/components/text/ParagraphProps.h>
#include <react/renderer/components/view/ViewProps.h>

namespace facebook::react::webos {

// Whether the audit is on. Cheap enough to call per view - it reads a static.
bool propAuditEnabled();

// Each takes the component name so the report says what it was on.
void auditViewProps(const char *component, const ViewProps &props);
void auditImageProps(const char *component, const ImageProps &props);
void auditParagraphProps(const char *component, const ParagraphProps &props);
void auditScrollViewProps(const char *component, const ScrollViewProps &props);
void auditTextInputProps(const char *component, const WebOSTextInputProps &props);

// Printed at the end so the result is a list rather than a scroll. Safe to call twice.
void reportPropAudit();

}  // namespace facebook::react::webos
