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

void WebOSTextInputView::applyTextInputProps(const BaseTextInputProps &props) {
    placeholder_ = QString::fromStdString(props.placeholder);
    placeholderColor_ = toQColor(props.placeholderTextColor, defaults::kForegroundSub);
    textAttributes_ = props.textAttributes;
    textColor_ = toQColor(props.textAttributes.foregroundColor, defaults::kForeground);
    // secureTextEntry is not in the shared props - it is one of the things each platform's
    // own class adds - so a password field shows its characters until this platform grows
    // its own prop for it.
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
    multiline_ = props.multiline;
    maximumNumberOfLines_ = multiline_
                                    ? static_cast<int>(
                                              props.paragraphAttributes.maximumNumberOfLines)
                                    : 1;

    // The text prop is what JavaScript believes the value is. It only wins when it differs
    // from what is here - an app that re-renders on every keystroke would otherwise fight
    // the keyboard for the caret.
    const QString incoming = QString::fromStdString(props.text);
    if (incoming != text_) {
        setText(incoming, false);
    }

    // autoFocus is recorded rather than acted on: focus belongs to FocusManager, and
    // Qt's own forceActiveFocus() sets a flag nothing on this platform reads. MountingManager
    // grants it after the transaction, which is also the only moment the view is certainly
    // mounted and laid out.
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
void WebOSTextInputView::buildLayout(QTextLayout &layout, qreal contentWidth) const {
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
    layoutText(layout, multiline_ ? contentWidth : 1.0e7, multiline_ ? maximumNumberOfLines_ : 1,
               textAttributes_.alignment.value_or(TextAlignment::Natural),
               std::numeric_limits<Float>::quiet_NaN(), EllipsizeMode::Clip, FontFit(),
               contentWidth);
}

// Where the caret lands one line up or down, keeping its horizontal position - the way a
// caret behaves in every text box, rather than jumping to the start of the next line.
int WebOSTextInputView::caretLineDelta(int delta) const {
    const QMarginsF &insets = contentInsets();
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
        applySubmit();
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

// What Enter does, in one place - it arrives by two routes, from the focus manager and
// from an ordinary key event, and they must not disagree.
void WebOSTextInputView::applySubmit() {
    switch (effectiveSubmitBehavior()) {
        case SubmitBehavior::Newline:
            appendTyped(QStringLiteral("\n"));
            break;
        case SubmitBehavior::BlurAndSubmit:
            if (const auto *events = emitter()) {
                events->onSubmitEditing(text_.toStdString());
            }
            setFocused(false);
            break;
        case SubmitBehavior::Submit:
        case SubmitBehavior::Default:
            if (const auto *events = emitter()) {
                events->onSubmitEditing(text_.toStdString());
            }
            break;
    }
}

// One place where typed text becomes stored text, so that autoCapitalize and maxLength
// cannot be applied on one path and forgotten on another.
void WebOSTextInputView::appendTyped(const QString &incoming) {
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
        return;
    }
    QString next = text_;
    next.insert(caret_, piece);
    caret_ += piece.length();
    setText(next, true);
}

void WebOSTextInputView::setText(const QString &text, bool notify) {
    if (text_ == text) {
        return;
    }
    text_ = text;
    caret_ = std::clamp(caret_, 0, text_.length());
    textDirty_ = true;
    update();
    if (notify) {
        if (const auto *events = emitter()) {
            events->onChange(text_.toStdString());
        }
    }
}

void WebOSTextInputView::setFocused(bool focused) {
    WebOSView::setFocused(focused);
    if (!editable_) {
        return;
    }

    if (focused) {
        forceActiveFocus();
        QGuiApplication::inputMethod()->show();
    } else {
        if (const auto *events = emitter()) {
            events->onEndEditing(text_.toStdString());
        }
        QGuiApplication::inputMethod()->hide();
    }
}

void WebOSTextInputView::inputMethodEvent(QInputMethodEvent *event) {
    // Two halves: preedit is what the keyboard is still composing and is drawn but not
    // committed; commitString is what it decided on. Both arrive here, sometimes together.
    if (!event->commitString().isEmpty() || event->replacementLength() > 0) {
        QString updated = text_;
        if (event->replacementLength() > 0) {
            const int start = std::max(0, updated.length() + event->replacementStart());
            updated.remove(start, event->replacementLength());
        }
        updated += event->commitString();
        preedit_.clear();
        setText(updated, true);
    }

    if (event->preeditString() != preedit_) {
        preedit_ = event->preeditString();
        textDirty_ = true;
        update();
    }
    event->accept();
}

QVariant WebOSTextInputView::inputMethodQuery(Qt::InputMethodQuery query) const {
    // The input context asks these to place its own candidate window and to know what it
    // is editing. Answering them badly is what makes a keyboard behave oddly.
    switch (query) {
        case Qt::ImEnabled:
            return QVariant(editable_);
        case Qt::ImSurroundingText:
            return QVariant(text_);
        case Qt::ImCursorPosition:
            return QVariant(text_.length());
        case Qt::ImAnchorPosition:
            return QVariant(text_.length());
        case Qt::ImHints:
            return QVariant(static_cast<int>(secure_ ? Qt::ImhHiddenText : Qt::ImhNone));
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
            // Deletes what is before the caret, not what is at the end - the difference
            // only shows once the caret can move, which it now can.
            if (caret_ > 0) {
                QString next = text_;
                next.remove(caret_ - 1, 1);
                --caret_;
                setText(next, true);
            }
            event->accept();
            return;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            applySubmit();
            event->accept();
            return;
        default:
            break;
    }

    // A physical keyboard, or the parts of the on-screen one that arrive as plain keys.
    if (!event->text().isEmpty() && event->text().at(0).isPrint()) {
        appendTyped(event->text());
        event->accept();
        return;
    }
    QQuickItem::keyPressEvent(event);
}

void WebOSTextInputView::geometryChanged(const QRectF &newGeometry, const QRectF &oldGeometry) {
    WebOSView::geometryChanged(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size()) {
        textDirty_ = true;
        update();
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
        // Sandstone's InputField carries .625rem either side. An app that sets its own
        // padding gets that instead; this only fills the gap where there is none, so the
        // text does not sit against the border of the box drawn behind it.
        QMarginsF insets = contentInsets();
        if (insets.left() <= 0 && insets.right() <= 0) {
            insets.setLeft(defaults::kInputPaddingX);
            insets.setRight(defaults::kInputPaddingX);
        }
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
        layout.draw(&painter, QPointF(contentLeft, originY));

        // The caret, drawn only while this input has focus - on a television the focus
        // ring says which field is active, and the caret says where the next letter goes.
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
            painter.fillRect(QRectF(caretX, caretTop, caretWidth, metrics.height()),
                             caretColour);
        }
        painter.end();

        textureNode_->replaceTexture(window()->createTextureFromImage(image));
        textDirty_ = false;
    }

    textureNode_->setRect(boundingRect());
    return root;
}

}  // namespace facebook::react::webos
