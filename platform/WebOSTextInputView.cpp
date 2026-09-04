#include "WebOSTextInputView.h"

#include <algorithm>
#include <limits>

#include "TextSupport.h"
#include "WebOSDefaults.h"

#include <QtGui/QGuiApplication>
#include <QtGui/QImage>
#include <QtGui/QInputMethod>
#include <QtGui/QInputMethodEvent>
#include <QtGui/QKeyEvent>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QTextLayout>
#include <QtQuick/QQuickWindow>
#include <QtQuick/QSGSimpleTextureNode>

#include <react/renderer/graphics/ColorComponents.h>

namespace facebook::react::webos {

namespace defaults = facebook::react::webos::defaults;

namespace {

QColor toQColor(const SharedColor &color, const QColor &fallback) {
    if (!color) {
        return fallback;
    }
    const auto components = colorComponentsFromColor(color);
    return QColor::fromRgbF(components.red, components.green, components.blue, components.alpha);
}

}  // namespace

WebOSTextInputView::WebOSTextInputView(QQuickItem *parent) : WebOSView(parent) {
    // Both flags are needed: the first lets Qt route input method events here at all, the
    // second lets the item take active focus, which is what the input context follows.
    setFlag(ItemAcceptsInputMethod, true);
    setFlag(ItemIsFocusScope, true);
    // By property rather than by setter: QQuickItem::setActiveFocusOnTab arrived in
    // Qt 5.1 and webOS 1 predates it, but the PROPERTY is on the metaobject in every
    // version, so this reaches the same place without the symbol.
    setProperty("activeFocusOnTab", true);
}

QColor WebOSTextInputView::defaultBackgroundColor() const {
    return defaults::kSurface;
}

float WebOSTextInputView::defaultBorderRadius() const {
    return defaults::kControlRadius;
}

void WebOSTextInputView::applyTextInputProps(const WebOSTextInputProps &props) {
    // Read before anything is assigned, so that a change to ANY of the fields they are built
    // from - secureTextEntry included - is seen at the bottom of this function.
    const Qt::InputMethodHints previousHints = inputHints();
    const Qt::EnterKeyType previousEnterKey = enterKeyType();

    placeholder_ = QString::fromStdString(props.placeholder);
    placeholderColor_ = toQColor(props.placeholderTextColor, defaults::kForegroundSub);
    textAttributes_ = props.textAttributes;
    textColor_ = toQColor(props.textAttributes.foregroundColor, defaults::kForeground);
    // secureTextEntry was not in the shared props for as long as this class read the shared
    // props, and a password field showed its characters on a television screen because of it
    // (#29). WebOSTextInputProps is this platform's own class - the thing every other
    // platform has and this one lacked - and the masking itself is in displayText(): the
    // VALUE is never touched, only what is drawn.
    secure_ = props.secureTextEntry;
    editable_ = props.editable;
    readOnly_ = props.readOnly;
    autoFocus_ = props.autoFocus;
    // React Native's default is INT_MAX, which is its way of saying no limit.
    maxLength_ = props.maxLength == std::numeric_limits<int>::max() ? -1 : props.maxLength;
    autoCapitalize_ = QString::fromStdString(props.autoCapitalize);
    submitBehavior_ = props.submitBehavior;
    // cursorColor is the caret; selectionColor is Android's spelling and covers the caret
    // too when cursorColor is absent, which is what an app written for Android expects.
    caretColor_ = toQColor(props.cursorColor, toQColor(props.selectionColor, QColor()));
    selectionColor_ = toQColor(props.selectionColor, QColor());
    multiline_ = props.multiline;
    // `rows` is the web spelling of numberOfLines and wins where it is set; the same
    // resolution happens in WebOSTextInputShadowNode::measureContent, so the box Yoga sized
    // and the lines laid out here agree.
    const int requestedLines =
            props.rows > 0 ? props.rows
                           : static_cast<int>(props.paragraphAttributes.maximumNumberOfLines);
    maximumNumberOfLines_ = multiline_ ? requestedLines : 1;

    // The keyboard-facing traits. None of them changes a pixel here: they become
    // Qt::ImHints and Qt::ImEnterKeyType, which Qt hands to whichever input context is
    // loaded - on a television LG's Maliit server, over the wayland text-input protocol.
    // What that server does with a hint is its business; this end's job is to state the
    // field's intent rather than to leave every field looking like free-form text. That
    // matters more here than on a phone, because the on-screen keyboard is the ONLY
    // keyboard: keyboardType="numeric" is the difference between a PIN pad and a QWERTY
    // grid the viewer has to arrow around.
    keyboardType_ = QString::fromStdString(props.keyboardType);
    inputMode_ = QString::fromStdString(props.inputMode);
    returnKeyType_ = QString::fromStdString(props.returnKeyType);
    enterKeyHint_ = QString::fromStdString(props.enterKeyHint);
    autoCorrect_ = props.autoCorrect;
    spellCheck_ = props.spellCheck;
    showSoftInputOnFocus_ = props.showSoftInputOnFocus;

    caretHidden_ = props.caretHidden;
    selectTextOnFocus_ = props.selectTextOnFocus;
    clearTextOnFocus_ = props.clearTextOnFocus;
    enablesReturnKeyAutomatically_ = props.enablesReturnKeyAutomatically;

    // The text prop is what JavaScript believes the value is. It only wins when it differs
    // from what is here - an app that re-renders on every keystroke would otherwise fight
    // the keyboard for the caret - and, now, only when JavaScript's belief is not out of
    // date.
    //
    // `mostRecentEventCount` is how it says so. Every change this view originates is
    // stamped with eventCount_ and sent to JavaScript with the onChange it produced;
    // js/TextInput.webos.js records the last one it saw and hands it straight back as this
    // prop. So `props.mostRecentEventCount == eventCount_` reads as "the render that
    // produced this value had already seen every change I have made", and anything less
    // means the render happened before a change that is already in text_ - the value was
    // computed from a state this field has since moved past, and applying it would undo
    // what the viewer typed. That is the classic controlled-input defect: hold a key down
    // and the characters go in and come back out again.
    //
    // Two cases the rule has to get right, and it is worth writing out WHY it does, because
    // they look alike from here - both are a `text` that differs from text_:
    //
    //   the first render          both counts are 0. Nothing has been typed, so JavaScript
    //                             has trivially seen everything, and value/defaultValue
    //                             lands exactly as it did before this guard existed.
    //   a deliberate change       an app clearing its own field with value="" renders from
    //                             a state that already accounts for every onChange it was
    //                             sent, so it arrives with the count CURRENT and is
    //                             applied. What makes it distinguishable from a stale
    //                             value is not the text - "" is a perfectly ordinary stale
    //                             value too - but the count that came with it. That is the
    //                             whole reason the count exists rather than some
    //                             comparison of the strings, and it is React Native's own
    //                             rule: RCTBaseTextInputView applies a new attributed text
    //                             only at eventLag == 0.
    //
    // >= rather than ==, though they cannot differ: eventCount_ only ever goes up and
    // JavaScript only ever echoes a value it was given, so a count AHEAD of this one is not
    // a state that exists. Written as the inequality anyway, because "JavaScript is not
    // behind" is the condition being expressed, and an == here would silently start
    // refusing everything if that invariant were ever broken.
    const QString incoming = QString::fromStdString(props.text);
    if (incoming != text_ && props.mostRecentEventCount >= eventCount_) {
        setText(incoming, false);
    }

    // A prop can arrive in a later transaction than the focus did - an app that computes
    // keyboardType from state does exactly that - and the input context has already read the
    // hints by then. Telling it to re-ask is the whole of the fix; without it the field keeps
    // whichever keyboard it was given when it first took focus.
    if (isFocused() && (inputHints() != previousHints || enterKeyType() != previousEnterKey)) {
        refreshInputMethod();
    }

    // autoFocus is recorded rather than acted on: focus belongs to FocusManager, and
    // Qt's own forceActiveFocus() sets a flag nothing on this platform reads. MountingManager
    // grants it after the transaction, which is also the only moment the view is certainly
    // mounted and laid out.

    // Last, because almost everything above can change how the text lays out - the font, the
    // padding, multiline, the number of lines, the mask a secure field draws instead of the
    // value - and the size reported has to be the one that comes out of all of them together.
    updateContentSize();
}

// The keyboard a field asks for, as the one thing the protocol between here and LG's
// keyboard can carry.
//
// Two spellings arrive for the same question, because React Native accepts both: the older
// `keyboardType`, whose values are iOS's, and the web `inputMode`. React Native's own
// TextInput resolves inputMode last and lets it win, so this does too - an app that sets
// both meant the newer one.
//
// Everything below is a REQUEST. Nothing here can make a keyboard show a number pad; it can
// only say that the field holds a number. Whether the television's keyboard honours a given
// hint has not been verified from this side and cannot be without a set.
Qt::InputMethodHints WebOSTextInputView::inputHints() const {
    Qt::InputMethodHints hints = Qt::ImhNone;

    if (secure_) {
        // Four flags for one idea, because they ask four different things: do not echo, do
        // not learn the word, do not offer it back as a prediction, and do not helpfully
        // capitalise the first letter of somebody's password.
        hints |= Qt::ImhHiddenText | Qt::ImhSensitiveData | Qt::ImhNoPredictiveText |
                 Qt::ImhNoAutoUppercase;
    }

    if (!inputMode_.isEmpty()) {
        // The web values. "none" is not a keyboard at all - it means the app has its own
        // input surface - and is answered in wantsSoftInput() rather than here.
        if (inputMode_ == QLatin1String("numeric")) {
            hints |= Qt::ImhDigitsOnly;
        } else if (inputMode_ == QLatin1String("decimal")) {
            hints |= Qt::ImhFormattedNumbersOnly;
        } else if (inputMode_ == QLatin1String("tel")) {
            hints |= Qt::ImhDialableCharactersOnly;
        } else if (inputMode_ == QLatin1String("email")) {
            hints |= Qt::ImhEmailCharactersOnly;
        } else if (inputMode_ == QLatin1String("url")) {
            hints |= Qt::ImhUrlCharactersOnly;
        }
    } else if (!keyboardType_.isEmpty()) {
        // iOS's values, which is what keyboardType has always taken. "numeric" and
        // "decimal-pad" allow a separator and a sign; "number-pad" is digits and nothing
        // else, which is what a PIN field wants.
        if (keyboardType_ == QLatin1String("number-pad")) {
            hints |= Qt::ImhDigitsOnly;
        } else if (keyboardType_ == QLatin1String("numeric") ||
                   keyboardType_ == QLatin1String("decimal-pad")) {
            hints |= Qt::ImhFormattedNumbersOnly;
        } else if (keyboardType_ == QLatin1String("phone-pad")) {
            hints |= Qt::ImhDialableCharactersOnly;
        } else if (keyboardType_ == QLatin1String("email-address")) {
            hints |= Qt::ImhEmailCharactersOnly;
        } else if (keyboardType_ == QLatin1String("url")) {
            hints |= Qt::ImhUrlCharactersOnly;
        } else if (keyboardType_ == QLatin1String("numbers-and-punctuation")) {
            hints |= Qt::ImhPreferNumbers;
        } else if (keyboardType_ == QLatin1String("ascii-capable")) {
            hints |= Qt::ImhLatinOnly;
        } else if (keyboardType_ == QLatin1String("visible-password")) {
            // A password the viewer can read: sensitive, but not hidden. On a television
            // that is a real request rather than a curiosity - typing a password blind with
            // a five-key remote is how a wrong character goes unnoticed to the third try.
            hints |= Qt::ImhSensitiveData | Qt::ImhNoPredictiveText | Qt::ImhNoAutoUppercase;
        }
    }

    // Correction is asked off, never on: an unset autoCorrect means "whatever the keyboard
    // does by default", which is the behaviour every field had before this prop was read.
    if (!autoCorrect_ || !spellCheck_) {
        hints |= Qt::ImhNoPredictiveText;
    }
    // autoCapitalize is applied here as text is committed, so a keyboard that also does it
    // would capitalise twice. Saying so is the only way to stop that.
    if (autoCapitalize_ == QLatin1String("none")) {
        hints |= Qt::ImhNoAutoUppercase;
    }
    return hints;
}

// What the keyboard's confirm key should say. `enterKeyHint` is the web spelling and wins,
// for the same reason inputMode does.
Qt::EnterKeyType WebOSTextInputView::enterKeyType() const {
    const QString &key = !enterKeyHint_.isEmpty() ? enterKeyHint_ : returnKeyType_;
    if (key.isEmpty()) {
        // Nothing said, but a search field has still said something: both spellings of "this
        // is a search box" imply a Search key, which is the difference between a return key
        // that submits and one that inserts a newline nobody wanted.
        if (inputMode_ == QLatin1String("search") ||
            keyboardType_ == QLatin1String("web-search")) {
            return Qt::EnterKeySearch;
        }
        return Qt::EnterKeyDefault;
    }
    if (key == QLatin1String("done")) {
        return Qt::EnterKeyDone;
    }
    if (key == QLatin1String("go")) {
        return Qt::EnterKeyGo;
    }
    if (key == QLatin1String("next")) {
        return Qt::EnterKeyNext;
    }
    if (key == QLatin1String("previous")) {
        return Qt::EnterKeyPrevious;
    }
    if (key == QLatin1String("search")) {
        return Qt::EnterKeySearch;
    }
    if (key == QLatin1String("send")) {
        return Qt::EnterKeySend;
    }
    // "enter", "return", "default", "none", and Android's "join"/"route"/"emergency-call",
    // none of which Qt has a value for. A plain return key is the honest answer.
    return Qt::EnterKeyReturn;
}

// Whether landing on this field should raise the keyboard.
//
// `showSoftInputOnFocus={false}` is a field that is typed into from somewhere else - a
// barcode scanner, a game pad, an app's own on-screen keys - and on a television that is not
// the curiosity it is on a phone, because the keyboard here follows focus and covers a third
// of the screen when it arrives. `inputMode="none"` is the web spelling of the same wish.
bool WebOSTextInputView::wantsSoftInput() const {
    return showSoftInputOnFocus_ && inputMode_ != QLatin1String("none");
}

// The input context caches what it has read. This is how it is told to read again.
void WebOSTextInputView::refreshInputMethod() {
    if (QInputMethod *method = QGuiApplication::inputMethod()) {
        method->update(Qt::ImQueryAll);
    }
}

// Enter's meaning. submitBehavior decides it outright when the app says so; otherwise a
// multiline box takes a newline and a single-line field submits, which is what both other
// platforms do.
SubmitBehavior WebOSTextInputView::effectiveSubmitBehavior() const {
    if (submitBehavior_ != SubmitBehavior::Default) {
        return submitBehavior_;
    }
    return multiline_ ? SubmitBehavior::Newline : SubmitBehavior::Submit;
}

// autoCapitalize, applied as the text is typed. A physical keyboard has no shift state to
// drive and the television's on-screen one does not expose its own, so the alternative is
// nothing at all.
QString WebOSTextInputView::capitalized(const QString &incoming) const {
    if (incoming.isEmpty() || autoCapitalize_.isEmpty() ||
        autoCapitalize_ == QLatin1String("none")) {
        return incoming;
    }
    if (autoCapitalize_ == QLatin1String("characters")) {
        // Per character rather than QString::toUpper(), which pulls in
        // QString::toUpper_helper - a symbol webOS 2.2.3 through 3.9.2 lack. QChar's own
        // toUpper is inline and older than all of them.
        QString upper = incoming;
        for (int i = 0; i < upper.length(); ++i) {
            upper.replace(i, 1, upper.at(i).toUpper());
        }
        return upper;
    }
    // Both remaining modes capitalise the first letter after a boundary; they differ only
    // in what counts as one.
    const bool perWord = autoCapitalize_ == QLatin1String("words");
    QString out = incoming;
    for (int i = 0; i < out.length(); ++i) {
        // The very start of an empty field is a boundary in both modes: "words"
        // capitalises the first word as well as the rest, and a sentence starts a
        // sentence. Only after that do the two rules differ.
        const bool atStart = i == 0 && text_.isEmpty();
        const QChar previous = i > 0 ? out.at(i - 1) : (text_.isEmpty() ? QChar() : text_.back());
        const bool boundary = atStart ||
                              (perWord ? previous.isSpace()
                                       : (previous == QLatin1Char('.') ||
                                          previous == QLatin1Char('!') ||
                                          previous == QLatin1Char('?') ||
                                          previous == QLatin1Char('\n')));
        if (boundary) {
            // replace(), not out[i] = ...: operator[] hands back a QCharRef, whose
            // deprecation machinery calls QtPrivate::DeprecatedRefClassBehavior::warn -
            // a symbol Qt 5.15 has and the television's 5.12 does not. It links on the
            // host and fails on the device, which is what the device build is for.
            out.replace(i, 1, out.at(i).toUpper());
        }
    }
    return out;
}

// Where the caret sits within the laid-out text. Asking the layout rather than measuring a
// substring is what makes this correct on a wrapped line: the caret after the last
// character of a wrapped word belongs at the end of that line, not the start of the next.
QSizeF WebOSTextInputView::buildLayout(QTextLayout &layout, qreal contentWidth) const {
    QTextOption option = layout.textOption();
    option.setWrapMode(multiline_ ? QTextOption::WrapAtWordBoundaryOrAnywhere
                                  : QTextOption::NoWrap);
    layout.setTextOption(option);
    // TWO widths, and they are deliberately different for a single line.
    //
    // The first is where lines break, and 1.0e7 is a stand-in for infinity that suppresses
    // wrapping. The NoWrap just set above does not survive: layoutText replaces the whole
    // text option to impose its own wrap mode, so an enormous budget is what is left to say
    // "one line, however long it is" - and it must stay finite, because an infinite width
    // switches off eliding inside layoutText.
    //
    // The second is the width textAlign aligns WITHIN, which is the field the viewer can
    // see and never the sentinel. Collapsing the two back into one argument is exactly the
    // bug this shape exists to prevent: alignment measured against 1.0e7 puts a
    // right-aligned value ten million pixels to the right of a field that then renders
    // blank - not misaligned, empty - which is issue #10.
    // The size comes back rather than being dropped on the floor, because it is the one
    // thing onContentSizeChange needs and laying the text out twice to get it would be two
    // layouts that can disagree.
    return layoutText(layout, multiline_ ? contentWidth : 1.0e7,
                      multiline_ ? maximumNumberOfLines_ : 1,
                      textAttributes_.alignment.value_or(TextAlignment::Natural),
                      std::numeric_limits<Float>::quiet_NaN(), EllipsizeMode::Clip, FontFit(),
                      contentWidth);
}

// Sandstone's InputField carries .625rem either side, and an app that sets its own padding
// gets that instead; this only fills the gap where there is none, so the text does not sit
// against the border of the box drawn behind it.
//
// It lived inline in the paint pass, which meant the paint pass was the only thing that knew
// where the content box was: caretLineDelta wrapped its text at the full width of a field
// with no padding while updatePaintNode wrapped it ten pixels narrower, and on a multiline
// box the two picked different line breaks. One function, so they cannot.
QMarginsF WebOSTextInputView::effectiveContentInsets() const {
    QMarginsF insets = contentInsets();
    if (insets.left() <= 0 && insets.right() <= 0) {
        insets.setLeft(defaults::kInputPaddingX);
        insets.setRight(defaults::kInputPaddingX);
    }
    return insets;
}

// Where the caret lands one line up or down, keeping its horizontal position - the way a
// caret behaves in every text box, rather than jumping to the start of the next line.
int WebOSTextInputView::caretLineDelta(int delta) const {
    const QMarginsF insets = effectiveContentInsets();
    const qreal contentWidth = std::max(qreal(0), width() - insets.left() - insets.right());
    QTextLayout layout(displayText(), fontFor(textAttributes_, defaults::kInputFontSize));
    buildLayout(layout, contentWidth);
    if (layout.lineCount() == 0) {
        return caret_;
    }
    const QTextLine line = layout.lineForTextPosition(caret_);
    if (!line.isValid()) {
        return caret_;
    }
    const int target = line.lineNumber() + delta;
    if (target < 0 || target >= layout.lineCount()) {
        return -1;  // no line that way: let the key move focus instead
    }
    const qreal x = line.cursorToX(caret_);
    return layout.lineAt(target).xToCursor(x);
}

// Which character a point inside the field is nearest, as an index into text_ - the inverse
// of what the paint pass does with caret_, and the whole of clicking into a field.
//
// Two things have to agree with updatePaintNode or the caret lands where the text is not.
// The LAYOUT, which is buildLayout's job and the reason that function exists: a click on the
// second visual line of a wrapped paragraph is only the second line if this wraps the text at
// the same width the painter did. And the ORIGIN, which is the block below - a single line is
// centred in the content box, a multiline box starts at its top and is scrolled by
// scrollOffset_, and both of those move every glyph on screen.
//
// scrollOffset_ is a VERTICAL offset and multiline-only: revealCaret zeroes it for a single
// line, which has no scrolling of its own - a value too long for its field simply runs past
// the edge and the caret is clamped into the box by the paint pass. So there is nothing to
// add back on x, and a click beyond the visible end of a long single-line value finds the
// character under the pointer rather than the one the viewer meant. That is the same
// limitation the field already has for drawing, not a new one introduced here.
int WebOSTextInputView::caretForPoint(const QPointF &point) const {
    // A field showing its placeholder has no characters to land between, and displayText()
    // hands back the placeholder itself - hit-testing that would map the click into an index
    // in a string the value does not contain.
    if ((text_ + preedit_).isEmpty()) {
        return 0;
    }
    const QMarginsF insets = effectiveContentInsets();
    const qreal contentWidth = std::max(qreal(0), width() - insets.left() - insets.right());
    const qreal contentHeight = std::max(qreal(0), height() - insets.top() - insets.bottom());
    QTextLayout layout(displayText(), fontFor(textAttributes_, defaults::kInputFontSize));
    const QSizeF laid = buildLayout(layout, contentWidth);
    if (layout.lineCount() == 0) {
        return caret_;
    }
    const qreal originY = multiline_ ? insets.top() - scrollOffset_
                                     : insets.top() + (contentHeight - laid.height()) / 2;
    // Layout coordinates: x from the left of the content box, y from the top of the first
    // line. cursorToX and xToCursor both work in this space with the line's own alignment
    // offset folded in, which is what makes them exact inverses of each other - and of the
    // caret the paint pass draws at contentLeft + cursorToX(caret_).
    const qreal x = point.x() - insets.left();
    const qreal y = point.y() - originY;

    // The line the click is on, or the nearest one to it. xToCursor clamps along a line by
    // itself; nothing clamps ACROSS them, and the two places a click lands outside every line
    // are both ordinary - the padding above the first line, and the empty space below the
    // last, which is most of a half-filled multiline box. So the first line takes everything
    // above it and the last takes everything below.
    //
    // A line owns the strip from its own top down to the TOP OF THE NEXT one rather than down
    // to its own height, because the two are not the same number once lineHeight is set: the
    // line box is then taller than the glyphs and layoutLines centres the natural line inside
    // it, leaving a band of leading between one line and the next that belongs to one of them
    // rather than to neither.
    QTextLine line = layout.lineAt(0);
    for (int i = 0; i + 1 < layout.lineCount(); ++i) {
        if (y < layout.lineAt(i + 1).y()) {
            break;
        }
        line = layout.lineAt(i + 1);
    }

    // Back into the VALUE's indices. displayText() is text_ + preedit_, so a click that found
    // its way into a composition still in progress belongs at the end of the value as far as
    // the caret is concerned: a preedit is not text yet, and putting the caret inside one
    // would hand the input context a cursor within a string it believes it owns.
    return std::clamp(line.xToCursor(x), 0, text_.length());
}

bool WebOSTextInputView::handleFocusKey(const std::string &key) {
    if (!isFocused()) {
        return false;
    }
    const int length = text_.length();

    // Enter belongs to the field, not to the focus manager's "activate this" - otherwise a
    // multiline box can never take a newline and onSubmitEditing never fires at all.
    if (key == "Enter") {
        if (!canEdit()) {
            return false;
        }
        // Before the submit, so that an app sees onKeyPress ahead of whatever the Enter
        // went on to do - the order every other platform reports these in.
        if (const auto *events = emitter()) {
            events->onKeyPress("Enter");
        }
        applySubmit();
        emitSelectionIfChanged();
        return true;
    }
    // No onKeyPress for the arrow keys, deliberately. React Native documents the event as
    // carrying "Enter", "Backspace" or the typed character, and an arrow does not type
    // anything; where the caret went is onSelectionChange's business, which is emitted from
    // every path below. Adding them here would send apps keys their handlers do not expect.
    // Moving the caret collapses a select-all rather than moving within it, which is what
    // an arrow key does to a selection everywhere else. Left collapses to the start and right
    // to the end, and neither leaves the field - the whole value was highlighted, so there is
    // somewhere to go in both directions.
    if (selectAll_ && (key == "ArrowLeft" || key == "ArrowRight")) {
        selectAll_ = false;
        caret_ = key == "ArrowLeft" ? 0 : length;
        textDirty_ = true;
        update();
        emitSelectionIfChanged();
        return true;
    }

    if (key == "ArrowLeft") {
        if (caret_ <= 0) {
            return false;
        }
        --caret_;
    } else if (key == "ArrowRight") {
        if (caret_ >= length) {
            return false;
        }
        ++caret_;
    } else if (multiline_ && (key == "ArrowUp" || key == "ArrowDown")) {
        const int moved = caretLineDelta(key == "ArrowUp" ? -1 : 1);
        if (moved < 0) {
            return false;
        }
        caret_ = std::clamp(moved, 0, length);
    } else {
        return false;
    }
    textDirty_ = true;
    update();
    emitSelectionIfChanged();
    return true;
}

QPointF WebOSTextInputView::caretPosition(const QTextLayout &layout, int position) const {
    if (layout.lineCount() == 0) {
        return {};
    }
    const QTextLine line = layout.lineForTextPosition(position);
    if (!line.isValid()) {
        const QTextLine last = layout.lineAt(layout.lineCount() - 1);
        return QPointF(last.x() + last.naturalTextWidth(), last.y());
    }
    return QPointF(line.cursorToX(position), line.y());
}

void WebOSTextInputView::revealCaret(qreal caretTop, qreal caretBottom,
                                     qreal viewportHeight) {
    if (!multiline_) {
        scrollOffset_ = 0;
        return;
    }
    if (caretBottom - scrollOffset_ > viewportHeight) {
        scrollOffset_ = caretBottom - viewportHeight;
    } else if (caretTop - scrollOffset_ < 0) {
        scrollOffset_ = caretTop;
    }
    scrollOffset_ = std::max<qreal>(0, scrollOffset_);
}

const WebOSTextInputEventEmitter *WebOSTextInputView::emitter() const {
    return dynamic_cast<const WebOSTextInputEventEmitter *>(eventEmitter().get());
}

// Where the caret is right now, in the shape onSelectionChange reports it.
std::pair<int, int> WebOSTextInputView::currentSelection() const {
    // A position, not a range - see the note on caret_ in the header. The whole-field
    // highlight selectTextOnFocus makes is the one exception, and is the only time these
    // two ends differ.
    return {selectAll_ ? 0 : caret_, selectAll_ ? text_.length() : caret_};
}

// Take note of where the caret is WITHOUT telling JavaScript about it, so that the next real
// move is what gets reported.
//
// This exists for one moment: focus arriving. Seeding the caret to the end of the text is not
// a change a viewer made, it is the state the field starts in - and on a television, where
// the remote sweeps focus across every field on a screen, announcing a caret for each one as
// it passes would be noise an app has to filter.
//
// It is also what keeps the event off the mounting transaction. Automatic focus placement
// runs inside the first transaction, BEFORE React has registered this component's own view
// config - registration is deferred until the component first renders, and only the base
// config's events (js/BaseViewConfig.webos.js) are in place before that. An event dispatched
// in that window is fatal: React throws `Unsupported top level event type
// "topSelectionChange" dispatched`, which took the behaviour suite from 116 mounted items to
// 41 and killed two checks that had nothing to do with text. onChange and onEndEditing never
// found this because neither can fire before a viewer has typed; a selection can, because
// focus alone produces one.
void WebOSTextInputView::rememberSelection() {
    const auto selection = currentSelection();
    lastSelectionStart_ = selection.first;
    lastSelectionEnd_ = selection.second;
}

// onSelectionChange, from wherever the caret settled.
//
// Called at the end of everything that consumes a key or a press rather than beside each of
// the many writes to caret_, because most of those writes are one step of a larger edit -
// appendTyped clears a select-all, moves the caret to 0 and then inserts - and reporting
// each of them would send JavaScript positions the caret never visibly occupied. Over-
// calling is free: nothing goes out unless the pair actually differs from the last one.
//
// Unfocused fields say nothing at all. An unfocused caret is not a caret anyone can see, and
// this is also what stops every field on a screen announcing {0, 0} as it mounts, since
// applyTextInputProps seeds the value through setText before focus has been anywhere near it.
void WebOSTextInputView::emitSelectionIfChanged() {
    if (!isFocused()) {
        return;
    }
    const auto [start, end] = currentSelection();
    if (start == lastSelectionStart_ && end == lastSelectionEnd_) {
        return;
    }
    const auto *events = emitter();
    if (events == nullptr) {
        return;
    }
    // Recorded only once it has actually gone out. A view whose emitter has not been
    // attached yet would otherwise remember a selection nobody was told about, and never
    // send it once there was somebody to tell.
    lastSelectionStart_ = start;
    lastSelectionEnd_ = end;
    events->onSelectionChange(start, end);
}

// onContentSizeChange: how big the text laid out, padding included.
//
// The layout is built here rather than taken from the paint pass because the paint pass runs
// on the render thread; see the note on the declaration. It costs one extra QTextLayout per
// edit, which is the price of not dispatching into the JavaScript runtime from a thread that
// has no business being there.
//
// Not gated on focus, unlike the selection: an auto-growing box has to report its height
// whether or not anyone is editing it, since the app sizing itself around that number is
// laying out a screen rather than following a caret.
void WebOSTextInputView::updateContentSize() {
    // Nothing useful to say before the item has been laid out. A multiline box measured
    // against a zero content width wraps every character onto its own line and would report
    // a height of the whole text; geometryChanged calls back here the moment there is a real
    // width to measure against.
    if (width() <= 0) {
        return;
    }
    const QMarginsF insets = effectiveContentInsets();
    const qreal contentWidth = std::max(qreal(0), width() - insets.left() - insets.right());
    QTextLayout layout(displayText(), fontFor(textAttributes_, defaults::kInputFontSize));
    const QSizeF laid = buildLayout(layout, contentWidth);
    // React Native's contentSize for a TextInput is the padding box, not the text box - an
    // app that sets the height it is handed straight back onto the field would otherwise
    // lose its own padding on every keystroke and shrink until the text was clipped.
    const QSizeF size(laid.width() + insets.left() + insets.right(),
                      laid.height() + insets.top() + insets.bottom());
    if (size == lastContentSize_) {
        return;
    }
    const auto *events = emitter();
    if (events == nullptr) {
        return;
    }
    lastContentSize_ = size;
    events->onContentSizeChange(size.width(), size.height());
}

QString WebOSTextInputView::displayText() const {
    const QString whole = text_ + preedit_;
    if (whole.isEmpty()) {
        return placeholder_;
    }
    if (secure_) {
        return QString(whole.length(), QChar(u'\u2022'));
    }
    if (!multiline_) {
        return whole;
    }
    // QTextLayout lays out one paragraph and does not break on '\n' - a newline is just
    // another character to it, which is why a multiline box showed its lines run together.
    // U+2028 LINE SEPARATOR is the character it does break on, and swapping one for the
    // other keeps the string the same length, so every caret index stays valid.
    QString shown = whole;
    shown.replace(QLatin1Char('\n'), QChar(0x2028));
    return shown;
}

// enablesReturnKeyAutomatically, which iOS implements by greying its return key while the
// field is empty. There is no key here to grey - LG's keyboard draws its own and takes no
// instruction about it - so the SUBMIT is what is suppressed, which is the behaviour the
// prop exists to produce: a viewer who presses Enter on an empty field gets nothing, exactly
// as they would on a phone. A newline in a multiline box is not a submit and is left alone.
bool WebOSTextInputView::returnKeyIsDead() const {
    return enablesReturnKeyAutomatically_ && text_.isEmpty();
}

// What Enter does, in one place - it arrives by two routes, from the focus manager and
// from an ordinary key event, and they must not disagree.
void WebOSTextInputView::applySubmit() {
    switch (effectiveSubmitBehavior()) {
        case SubmitBehavior::Newline:
            appendTyped(QStringLiteral("\n"));
            break;
        case SubmitBehavior::BlurAndSubmit:
            if (returnKeyIsDead()) {
                break;
            }
            if (const auto *events = emitter()) {
                events->onSubmitEditing(text_.toStdString());
            }
            setFocused(false);
            break;
        case SubmitBehavior::Submit:
        case SubmitBehavior::Default:
            if (returnKeyIsDead()) {
                break;
            }
            if (const auto *events = emitter()) {
                events->onSubmitEditing(text_.toStdString());
            }
            break;
    }
}

// One place where typed text becomes stored text, so that autoCapitalize and maxLength
// cannot be applied on one path and forgotten on another.
void WebOSTextInputView::appendTyped(const QString &incoming) {
    // A select-all is consumed by the first character typed into it - that is what selecting
    // the whole value was FOR. Cleared without telling JavaScript, because the insert below
    // notifies once with the final value and two onChange events for one keystroke is worse
    // than none.
    if (selectAll_) {
        selectAll_ = false;
        caret_ = 0;
        setText(QString(), false);
    }
    const QString piece = capitalized(incoming);
    if (maxLength_ >= 0 && text_.length() + piece.length() > maxLength_) {
        const int room = maxLength_ - text_.length();
        if (room <= 0) {
            return;
        }
        QString next = text_;
        next.insert(caret_, piece.left(room));
        caret_ += room;
        setText(next, true);
        emitSelectionIfChanged();
        return;
    }
    QString next = text_;
    next.insert(caret_, piece);
    caret_ += piece.length();
    setText(next, true);
    emitSelectionIfChanged();
}

void WebOSTextInputView::setText(const QString &text, bool notify) {
    if (text_ == text) {
        return;
    }
    // Any change to the value ends a select-all. The paths that consume one clear it first
    // and get here with it already false; this catches the other direction, where JavaScript
    // pushes a new value into a field whose whole contents were highlighted and the highlight
    // would otherwise be left standing over text nobody selected.
    selectAll_ = false;
    text_ = text;
    caret_ = std::clamp(caret_, 0, text_.length());
    textDirty_ = true;
    update();
    if (notify) {
        // Incremented BEFORE the event goes out, and only for a change this view
        // originated: the count JavaScript receives has to include the change it is being
        // told about, or echoing it back would always leave the view one ahead of the
        // JavaScript that has, in fact, seen everything.
        //
        // A change pushed IN from JavaScript arrives with notify false and does not count.
        // That is the whole distinction the counter encodes - it measures what this end
        // knows that the other end might not - and counting a value JavaScript itself sent
        // would make the field permanently ahead of a JavaScript that could never catch up,
        // which is the guard in applyTextInputProps refusing every prop from then on.
        //
        // Inside the emitter check for that same reason: a count raised for an event that
        // was never dispatched is a count JavaScript can never reach, and this field would
        // refuse every value prop for the rest of its life.
        if (const auto *events = emitter()) {
            ++eventCount_;
            events->onChange(text_.toStdString(), eventCount_);
        }
    }
    // Both of these regardless of `notify`: a value pushed in from JavaScript moves the
    // caret and changes how tall the text lays out just as surely as a keystroke does, and
    // an app that grows a box around its own controlled value has to hear about it. The
    // selection one gates itself on focus, which is what keeps a mounting field - where
    // applyTextInputProps calls this with notify false - from announcing a caret nobody put
    // anywhere.
    emitSelectionIfChanged();
    updateContentSize();
}

void WebOSTextInputView::setFocused(bool focused) {
    WebOSView::setFocused(focused);
    if (!editable_) {
        return;
    }

    if (focused) {
        forceActiveFocus();
        // The caret goes to the END of whatever is already there. This is what every other
        // platform does when a field takes focus, and not doing it was #30's second half:
        // caret_ kept the 0 it was constructed with, so a field with defaultValue="plain
        // default" turned the first two keystrokes into "XYplain default" - a prefilled edit
        // form or a search box holding the last query had its value corrupted by the first
        // thing the viewer typed. Seeded BEFORE the two props below, which are the cases
        // where focus means something other than "carry on from the end" and still override
        // it exactly as they did.
        caret_ = text_.length();
        // What focus does to the value it found. clearTextOnFocus empties the field and says
        // so, because JavaScript owns the value and a controlled input would put it straight
        // back otherwise. selectTextOnFocus highlights the whole of it instead, so the next
        // character replaces it - checked second, since a field that asks for both has
        // nothing left to select.
        if (clearTextOnFocus_ && !text_.isEmpty()) {
            caret_ = 0;
            setText(QString(), true);
        } else if (selectTextOnFocus_ && !text_.isEmpty()) {
            selectAll_ = true;
            caret_ = text_.length();
            textDirty_ = true;
            update();
        }
        // The keyboard covers a third of a television screen, so a field that says it is
        // typed into from elsewhere is taken at its word rather than raising it anyway.
        if (wantsSoftInput()) {
            QGuiApplication::inputMethod()->show();
        }
        // Remembered rather than emitted - see rememberSelection for why focus is the one
        // moment this event must NOT go out.
        rememberSelection();
    } else {
        selectAll_ = false;
        if (const auto *events = emitter()) {
            events->onEndEditing(text_.toStdString());
        }
        QGuiApplication::inputMethod()->hide();
    }
}

// The half of focus that needs a scene, done once there is one.
//
// A mounting transaction creates a view, gives it its props and only THEN inserts it into
// the tree - see the Insert case in MountingManager - and an autoFocus field is granted its
// focus from that same transaction, by MountingManager::grantAutoFocus. So setFocused(true)
// runs on an item whose window() and parentItem() are both null, and the parts of it that
// need a scene have nowhere to land. Measured on the host with
// examples/apps/basic/probe-oskfocus.js.
//
// What that actually costs is narrower than it looks, and worth writing down so that the
// next reader does not come here to fix the wrong half:
//
//   forceActiveFocus() is NOT lost, which is the surprise. With no window it cannot make
//   the item the window's active focus item, but QQuickItem::setFocus(true) records the
//   wish on the item itself and Qt hands it to the window when the item is parented into a
//   scene. Measured with the probe: through the whole of setFocused the field has
//   hasFocus() true and hasActiveFocus() false, and by two milliseconds later it has active
//   focus - it answers inputMethodQuery, which Qt asks of nothing but the focus object, and
//   a typed 'Q' arrives at keyPressEvent. So an autoFocus field is NOT unreachable from a
//   USB keyboard, whatever the shape of the bug suggests; do not go looking for that.
//
//   It is asked for again below all the same, and for one concrete reason: the replay
//   happens AFTER this point, and the two calls that follow need it to have happened
//   already. Measured - hasActiveFocus() is false on entry here and true immediately after
//   the call, in the same stack. It is also what covers an item that leaves the scene and
//   comes back, which is how Fabric expresses a reorder: Remove then Insert, carried out in
//   MountingManager as setParentItem(nullptr) and setParentItem(parent), with FocusManager
//   still holding the field as focused throughout because viewDetached deliberately treats
//   a reparent as something other than a blur. forceActiveFocus() on an item that already
//   has active focus is a no-op, so being sure costs nothing.
//
//   The two input-method calls ARE lost, and they are why this override exists. Both
//   QInputMethod::show() and QInputMethod::update() act on the application's focus OBJECT,
//   and an item that is in no window cannot be the focus object of one - so the panel is
//   asked to appear for nobody, and the context is asked to re-read a field it was never
//   pointed at. That is invisible on a desktop, where nothing answers either call, and it
//   is the whole of text entry on a television: LG's on-screen keyboard is MaliitServer
//   over wayland, and what it is never told it cannot use. A panel with no
//   ImSurroundingText and no ImCursorPosition still appears to work, because it appends
//   blindly - but predictive correction and any replacement range behind the caret are
//   applied against a cursor it was never given, which is #30's commit-at-caret bug one
//   layer up.
//
// Deliberately NOT the rest of setFocused(true). The caret seeding and the
// clearTextOnFocus / selectTextOnFocus branches are what focus does to the VALUE, they
// have already happened by now, and doing them again on a reparent would empty a field the
// viewer has typed into or throw their cursor back to the end of it while they look at it.
// This re-applies only what the missing window swallowed.
void WebOSTextInputView::itemChange(ItemChange change, const ItemChangeData &value) {
    WebOSView::itemChange(change, value);
    // Both directions arrive here. Leaving a scene is somebody else's business: an unmount
    // reaches setFocused(false) through FocusManager::viewUnmounted, which is what lowers
    // the panel, and a reparent is followed by the Insert this is waiting for.
    if (change != ItemSceneChange || value.window == nullptr) {
        return;
    }
    // Only for a field that believes it is focused, so that arriving in a scene never
    // raises the keyboard for a field the viewer is not in - every other <TextInput> on
    // the screen enters the same scene in the same transaction. editable_ rather than
    // canEdit(), to match exactly the guard setFocused uses: a readOnly field still takes
    // focus and still shows a caret, and it is the same field here as it is there.
    if (!isFocused() || !editable_) {
        return;
    }
    forceActiveFocus();
    // Before show(), not after: the panel is being raised for THIS field, and it should
    // read the field it is being raised for rather than whatever it last held.
    refreshInputMethod();
    if (wantsSoftInput()) {
        QGuiApplication::inputMethod()->show();
    }
}

void WebOSTextInputView::inputMethodEvent(QInputMethodEvent *event) {
    // Two halves: preedit is what the keyboard is still composing and is drawn but not
    // committed; commitString is what it decided on. Both arrive here, sometimes together.
    if (!event->commitString().isEmpty() || event->replacementLength() > 0) {
        // One onKeyPress per character of the commit, before the text moves - React Native's
        // contract is that onKeyPress precedes onChange. On a television the on-screen
        // keyboard is the primary input and a commit is normally one character, so this is
        // normally one event; a multi-character IME conversion has no single "key" that was
        // pressed, and one event per character is the closest honest reading of "the
        // character that was typed in".
        if (const auto *events = emitter()) {
            const QString commit = event->commitString();
            for (int i = 0; i < commit.length(); ++i) {
                events->onKeyPress(QString(commit.at(i)).toStdString());
            }
        }
        // A commit over a whole-field highlight replaces it, the way a typed character does.
        // appendTyped collapses a select-all the same way and for the same reason: the
        // highlight is what selectTextOnFocus put there, and typing over it is what it is for.
        if (selectAll_) {
            selectAll_ = false;
            caret_ = 0;
            setText(QString(), false);
        }

        // Both halves of this are measured against the CARET, which is what
        // QInputMethodEvent means by them and what this did not do.
        //
        // setCommitString(commit, replaceFrom, replaceLength) documents replaceFrom as an
        // offset relative to the cursor - the start of the preedit - and the commit itself as
        // text to insert there. This appended to the end of the value instead, and resolved
        // the replacement range from the end of the value as well
        // (`updated.length() + replacementStart()`). The two agree with the contract in
        // exactly one case: the caret already at the end of the text.
        //
        // Which is why it survived. Before the caret was seeded on focus (#30) it was always
        // 0, so honouring it would have inserted every keystroke at the START; ignoring it
        // and appending was right for the only thing a viewer could do, and the two faults
        // hid each other. Measured on uh6100 (webOS 3.4.0): a field holding "hello", caret
        // drawn at 0, "xy" typed on the on-screen keyboard, value "helloxy".
        //
        // The replacement half is the one that corrupts rather than misplaces. inputMethodQuery
        // hands Maliit ImSurroundingText and ImCursorPosition, so it computes a range against a
        // cursor we advertise; applying that range from the end of the string deletes different
        // characters than the ones it named. A predictive keyboard correcting a word behind the
        // caret is exactly that case.
        QString updated = text_;
        int caret = std::clamp(caret_, 0, updated.length());
        if (event->replacementLength() > 0) {
            const int from = std::clamp(caret + event->replacementStart(), 0, updated.length());
            const int length = std::min(event->replacementLength(), updated.length() - from);
            updated.remove(from, length);
            // Text removed from before the caret drags it back by however much of the removal
            // was actually behind it.
            if (caret > from) {
                caret = std::max(from, caret - length);
            }
        }
        const QString commit = event->commitString();
        updated.insert(caret, commit);
        caret_ = caret + commit.length();
        preedit_.clear();
        setText(updated, true);
    }

    if (event->preeditString() != preedit_) {
        preedit_ = event->preeditString();
        textDirty_ = true;
        update();
        // A composition in progress is drawn, so it is part of the content size even though
        // it is not yet part of the value - a multiline box being dictated into has to grow
        // as the candidate string does, not once it is committed.
        updateContentSize();
    }
    emitSelectionIfChanged();
    event->accept();
}

QVariant WebOSTextInputView::inputMethodQuery(Qt::InputMethodQuery query) const {
    // The input context asks these to place its own candidate window and to know what it
    // is editing. Answering them badly is what makes a keyboard behave oddly.
    switch (query) {
        case Qt::ImEnabled:
            return QVariant(editable_);
        case Qt::ImSurroundingText:
            // Withheld for a password. The input context is another process on a television -
            // Maliit, over wayland - and handing it the plaintext so that it can offer better
            // predictions is precisely what a field marked secure is asking not to happen.
            // Qt's own QLineEdit withholds it in Password echo mode for the same reason.
            return QVariant(secure_ ? QString() : text_);
        case Qt::ImCursorPosition:
            // The caret, not the end of the text. It was the end because the caret could not
            // move; it can now, and an input context told the wrong position places its
            // candidate window in the wrong place and replaces the wrong characters.
            return QVariant(secure_ ? 0 : caret_);
        case Qt::ImAnchorPosition:
            // Equal to the cursor unless the whole value is selected, which is the one
            // selection this platform can have - see selectTextOnFocus.
            return QVariant(secure_ ? 0 : (selectAll_ ? 0 : caret_));
        case Qt::ImHints:
            return QVariant(static_cast<int>(inputHints()));
        case Qt::ImEnterKeyType:
            return QVariant(static_cast<int>(enterKeyType()));
        case Qt::ImCursorRectangle:
            return QVariant(QRectF(0, 0, 2, height()));
        default:
            return QQuickItem::inputMethodQuery(query);
    }
}

void WebOSTextInputView::keyPressEvent(QKeyEvent *event) {
    if (!canEdit()) {
        QQuickItem::keyPressEvent(event);
        return;
    }

    switch (event->key()) {
        case Qt::Key_Backspace:
            // Unconditionally, and before anything is deleted. The field consumed the key
            // even when the caret is at 0 and there is nothing behind it to remove, and an
            // app watching for Backspace on an empty field - the chip-input pattern, where
            // it deletes the previous token - needs to hear about exactly that keystroke.
            if (const auto *events = emitter()) {
                events->onKeyPress("Backspace");
            }
            // Backspace over a select-all takes the whole value, not one character - the
            // other half of what selecting it meant.
            if (selectAll_) {
                selectAll_ = false;
                caret_ = 0;
                setText(QString(), true);
                emitSelectionIfChanged();
                event->accept();
                return;
            }
            // Deletes what is before the caret, not what is at the end - the difference
            // only shows once the caret can move, which it now can.
            if (caret_ > 0) {
                QString next = text_;
                next.remove(caret_ - 1, 1);
                --caret_;
                setText(next, true);
            }
            emitSelectionIfChanged();
            event->accept();
            return;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            if (const auto *events = emitter()) {
                events->onKeyPress("Enter");
            }
            applySubmit();
            emitSelectionIfChanged();
            event->accept();
            return;
        default:
            break;
    }

    // A physical keyboard, or the parts of the on-screen one that arrive as plain keys.
    if (!event->text().isEmpty() && event->text().at(0).isPrint()) {
        // The character itself, which for the space bar is " " - React Native reports the
        // typed character rather than a name for it, and an app matching on ' ' is how a
        // tag field commits a tag.
        if (const auto *events = emitter()) {
            events->onKeyPress(event->text().toStdString());
        }
        appendTyped(event->text());
        emitSelectionIfChanged();
        event->accept();
        return;
    }
    QQuickItem::keyPressEvent(event);
}

// A click puts the caret where it landed, rather than leaving it wherever focus dropped it.
//
// The base implementation runs FIRST, and both halves of that matter. It is what moves the
// highlight - FocusManager::pointerPressed, which is #23's rule that the pointer and the
// remote agree about where focus is - and it is what sends React the touch the responder
// system is waiting for; a text field has no business changing either, so it calls the base
// rather than replicating it. And focus arriving through that call is what seeds caret_ to
// the end of the text (see setFocused), so the hit test has to happen AFTER the seeding in
// order to overwrite it. That single ordering is the whole of "one click focuses the field
// AND positions the caret", instead of a first click that focuses and a second that places.
void WebOSTextInputView::mousePressEvent(QMouseEvent *event) {
    WebOSView::mousePressEvent(event);
    // editable_ rather than canEdit(), which is the same guard setFocused and itemChange
    // use: a readOnly field still takes focus, still draws a caret and still lets the arrow
    // keys move it in handleFocusKey, so a click is entitled to move it too. Only
    // editable={false} says this is not a place a caret goes.
    //
    // pointerEvents needs nothing here. "none" and "box-none" clear the accepted mouse
    // buttons in WebOSView::applyProps, so a press on such a field never reaches this
    // function at all - which is why there is no third check for it.
    if (!editable_) {
        return;
    }
    // The point the base just stored, mirror already undone.
    caret_ = caretForPoint(lastTouchPoint());
    // A click into a whole-field highlight replaces it with a caret, which is what pointing
    // at one character of a selected value does everywhere else. selectTextOnFocus makes
    // that the common case rather than a corner: the press being handled here is the same
    // one that focused the field two lines ago and so highlighted the whole of it.
    selectAll_ = false;
    // Unconditionally repainted, even where the caret has not actually moved - a repeat
    // click on the same character. The caret is drawn INTO the text image, so textDirty_ is
    // what makes it appear at all, and a press that focused a field which then landed its
    // caret exactly where it already was would otherwise show no cursor.
    textDirty_ = true;
    update();
    // Through the same path everything else uses, which is what keeps the event off the
    // mounting transaction and out of the noise: nothing goes out unless the pair differs
    // from the last one reported. A press arrives long after mounting, so this is a moment
    // where emitting is allowed - see rememberSelection for the moment where it is not.
    emitSelectionIfChanged();
}

void WebOSTextInputView::geometryChanged(const QRectF &newGeometry, const QRectF &oldGeometry) {
    WebOSView::geometryChanged(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size()) {
        textDirty_ = true;
        update();
        // A narrower box wraps the same text into more lines, so the content is a different
        // size even though not a character of it changed.
        updateContentSize();
    }
}

QSGNode *WebOSTextInputView::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) {
    QSGNode *root = WebOSView::updatePaintNode(oldNode, data);
    if (nodeWasRebuilt()) {
        textureNode_ = nullptr;
        textDirty_ = true;
    }

    if (width() <= 0 || height() <= 0) {
        return root;
    }

    if (textureNode_ == nullptr) {
        textureNode_ = new OwningTextureNode();
        insertContentNode(root, textureNode_);
        textDirty_ = true;
    }

    if (textDirty_) {
        QImage image(static_cast<int>(width()), static_cast<int>(height()),
                     QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);

        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::TextAntialiasing, true);

        const QString shown = displayText();
        const bool isPlaceholder = (text_ + preedit_).isEmpty();
        // Sandstone sets an input's text at 1.25rem, where React Native's cross-platform
        // default is 14 - a size chosen for a phone held at arm's length. The same number
        // is used to measure the field, in WebOSTextInputShadowNode::measureContent.
        QFont font = fontFor(textAttributes_, defaults::kInputFontSize);
        painter.setFont(font);
        painter.setPen(isPlaceholder ? placeholderColor_ : textColor_);

        const QFontMetricsF metrics(font);
        // Inside the padding, not on top of it. The text used to be drawn at x = 0 and
        // centred in the whole frame, so a field with any horizontal padding had its text
        // against the border and a field with uneven vertical padding had it off centre -
        // which is what RNTester's search box looked like.
        // The gap-filling is in effectiveContentInsets() rather than here, so that the box
        // this pass paints into is the same box updateContentSize measures and caretLineDelta
        // wraps against.
        const QMarginsF insets = effectiveContentInsets();
        const qreal contentLeft = insets.left();
        const qreal contentTop = insets.top();
        const qreal contentWidth = std::max(qreal(0), width() - insets.left() - insets.right());
        const qreal contentHeight = std::max(qreal(0), height() - insets.top() - insets.bottom());

        // One layout for both shapes. A single-line field is the same machinery with
        // wrapping switched off, which keeps the caret arithmetic identical rather than
        // having two versions of it that can disagree.
        QTextLayout layout(shown, font);
        QTextOption option = layout.textOption();
        option.setWrapMode(multiline_ ? QTextOption::WrapAtWordBoundaryOrAnywhere
                                      : QTextOption::NoWrap);
        layout.setTextOption(option);
        // The layout width is the sentinel and the alignment width is the real field; see
        // buildLayout, which must lay the same text out the same way or the caret arithmetic
        // done there describes a different layout from the one painted here.
        const QSizeF laid = layoutText(layout, multiline_ ? contentWidth : 1.0e7,
                                       multiline_ ? maximumNumberOfLines_ : 1,
                                       textAttributes_.alignment.value_or(
                                               TextAlignment::Natural),
                                       std::numeric_limits<Float>::quiet_NaN(),
                                       EllipsizeMode::Clip, FontFit(), contentWidth);

        // A single line is centred in the box, the way a form field looks everywhere. A
        // multiline box starts at the top and scrolls, the way a text area does.
        const qreal originY =
                multiline_ ? contentTop - scrollOffset_
                           : contentTop + (contentHeight - laid.height()) / 2;
        painter.setClipRect(QRectF(contentLeft, contentTop, contentWidth, contentHeight));

        // The whole-field highlight selectTextOnFocus asks for, drawn as a band behind each
        // laid-out line rather than through QTextLayout's own selection formats. Two reasons:
        // the format path wants a QTextCharFormat per range, which is a symbol surface this
        // port would then have to justify against a 5.12 firmware, and a TRANSLUCENT band
        // keeps the text legible where an opaque one would need a contrasting foreground
        // colour chosen for it. A viewer has to be able to read what they are about to
        // replace.
        if (selectAll_ && isFocused() && !isPlaceholder) {
            QColor band = selectionColor_.isValid() ? selectionColor_ : defaults::kFocusRing;
            // Translucent so the text stays readable through it. An app that already gave
            // its selection colour an alpha meant that alpha, so only an opaque one is
            // softened.
            if (band.alpha() == 255) {
                band.setAlpha(90);
            }
            for (int i = 0; i < layout.lineCount(); ++i) {
                const QTextLine line = layout.lineAt(i);
                painter.fillRect(QRectF(contentLeft + line.x(), originY + line.y(),
                                        line.naturalTextWidth(), line.height()),
                                 band);
            }
        }

        layout.draw(&painter, QPointF(contentLeft, originY));

        // The caret, drawn only while this input has focus - on a television the focus
        // ring says which field is active, and the caret says where the next letter goes.
        // caretHidden takes the BAR away and nothing else: the position is still computed,
        // because a multiline box scrolls to keep the caret in view and a hidden caret still
        // has to be somewhere for that to work.
        if (isFocused()) {
            // preedit sits at the caret while the on-screen keyboard is composing, so the
            // caret shows at the end of what is being composed.
            const int caretIndex = isPlaceholder ? 0 : caret_ + preedit_.length();
            const QPointF caret = caretPosition(layout, caretIndex);
            // Typing past the bottom of a multiline box scrolls it, which is the only way
            // a box with more text than height stays usable.
            const qreal previousOffset = scrollOffset_;
            revealCaret(caret.y(), caret.y() + metrics.height(), contentHeight);
            if (!qFuzzyCompare(previousOffset, scrollOffset_)) {
                painter.end();
                // Hand the texture over before leaving, even though this image was drawn
                // against an origin that has just been superseded - the repaint scheduled
                // on the next line draws it again properly.
                //
                // Returning without it is a SIGSEGV, not a missing frame: the node is
                // already in the scene graph, and a node whose texture was never set is one
                // the render thread dereferences through a null pointer
                // (QSGTexture::setFiltering, address 0x8). Nothing reached this on a FIRST
                // paint while the caret began at 0, because position 0 is on the first line
                // and a first line is never scrolled out of view. Seeding the caret to the
                // end of the text when focus arrives (#30) made a prefilled multiline box
                // scroll on the very first paint, and it crashed every time.
                textureNode_->replaceTexture(window()->createTextureFromImage(image));
                textureNode_->setRect(boundingRect());
                textDirty_ = true;
                update();
                return root;
            }
            const qreal caretTop = originY + caret.y();
            const QColor caretColour = caretColor_.isValid()
                                              ? caretColor_
                                              : (isPlaceholder ? placeholderColor_
                                                               : textColor_);
            // Kept inside the content box, because the clip rectangle is that box and a
            // caret one pixel outside it is not drawn at all.
            //
            // Which is what a right-aligned field does with every value it holds: the text
            // ends ON the right edge, so the caret that belongs after the last character
            // sits a pixel past it and disappears - a field that takes every keystroke and
            // shows no cursor. The same thing happens at the end of a full line in a
            // multiline box, and to a single line longer than its field, which has nowhere
            // to scroll to. Clamping rather than widening the clip: the box is the box, and
            // the last two pixels of it are where a caret at the end of a full line goes.
            const qreal caretWidth = 2;
            const qreal caretX = std::clamp(contentLeft + caret.x() + 1, contentLeft,
                                            contentLeft + std::max(qreal(0),
                                                                   contentWidth - caretWidth));
            if (!caretHidden_) {
                painter.fillRect(QRectF(caretX, caretTop, caretWidth, metrics.height()),
                                 caretColour);
            }
        }
        painter.end();

        textureNode_->replaceTexture(window()->createTextureFromImage(image));
        textDirty_ = false;
    }

    textureNode_->setRect(boundingRect());
    return root;
}

}  // namespace facebook::react::webos
