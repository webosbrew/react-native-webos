#include "WebOSTextInputView.h"

#include <algorithm>

#include "TextSupport.h"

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
    setActiveFocusOnTab(true);
}

void WebOSTextInputView::applyTextInputProps(const BaseTextInputProps &props) {
    placeholder_ = QString::fromStdString(props.placeholder);
    placeholderColor_ = toQColor(props.placeholderTextColor, QColor(QStringLiteral("#6e7681")));
    textAttributes_ = props.textAttributes;
    textColor_ = toQColor(props.textAttributes.foregroundColor, QColor(QStringLiteral("#ffffff")));
    // secureTextEntry is not in the shared props - it is one of the things each platform's
    // own class adds - so a password field shows its characters until this platform grows
    // its own prop for it.
    editable_ = props.editable;

    // The text prop is what JavaScript believes the value is. It only wins when it differs
    // from what is here - an app that re-renders on every keystroke would otherwise fight
    // the keyboard for the caret.
    const QString incoming = QString::fromStdString(props.text);
    if (incoming != text_) {
        setText(incoming, false);
    }
}

const WebOSTextInputEventEmitter *WebOSTextInputView::emitter() const {
    return dynamic_cast<const WebOSTextInputEventEmitter *>(eventEmitter().get());
}

QString WebOSTextInputView::displayText() const {
    const QString whole = text_ + preedit_;
    if (whole.isEmpty()) {
        return placeholder_;
    }
    return secure_ ? QString(whole.length(), QChar(u'•')) : whole;
}

void WebOSTextInputView::setText(const QString &text, bool notify) {
    if (text_ == text) {
        return;
    }
    text_ = text;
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
    if (!editable_) {
        QQuickItem::keyPressEvent(event);
        return;
    }

    switch (event->key()) {
        case Qt::Key_Backspace:
            if (!text_.isEmpty()) {
                setText(text_.left(text_.length() - 1), true);
            }
            event->accept();
            return;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            if (const auto *events = emitter()) {
                events->onSubmitEditing(text_.toStdString());
            }
            event->accept();
            return;
        default:
            break;
    }

    // A physical keyboard, or the parts of the on-screen one that arrive as plain keys.
    if (!event->text().isEmpty() && event->text().at(0).isPrint()) {
        setText(text_ + event->text(), true);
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
        textureNode_ = new QSGSimpleTextureNode();
        textureNode_->setOwnsTexture(true);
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
        QFont font = fontFor(textAttributes_);
        painter.setFont(font);
        painter.setPen(isPlaceholder ? placeholderColor_ : textColor_);

        const QFontMetricsF metrics(font);
        // Inside the padding, not on top of it. The text used to be drawn at x = 0 and
        // centred in the whole frame, so a field with any horizontal padding had its text
        // against the border and a field with uneven vertical padding had it off centre -
        // which is what RNTester's search box looked like.
        const QMarginsF &insets = contentInsets();
        const qreal contentTop = insets.top();
        const qreal contentHeight = std::max(0.0, height() - insets.top() - insets.bottom());
        const qreal baseline =
                contentTop + (contentHeight + metrics.ascent() - metrics.descent()) / 2;
        const qreal contentLeft = insets.left();
        painter.drawText(QPointF(contentLeft, baseline), shown);

        // The caret, drawn only while this input has focus - on a television the focus
        // ring says which field is active, and the caret says where the next letter goes.
        if (isFocused() && !isPlaceholder) {
            const qreal caretX = contentLeft + metrics.horizontalAdvance(shown);
            painter.fillRect(QRectF(caretX + 2, baseline - metrics.ascent(), 2, metrics.height()),
                             textColor_);
        } else if (isFocused()) {
            painter.fillRect(QRectF(contentLeft + 2, baseline - metrics.ascent(), 2,
                                    metrics.height()),
                             textColor_);
        }
        painter.end();

        textureNode_->setTexture(window()->createTextureFromImage(image));
        textDirty_ = false;
    }

    textureNode_->setRect(boundingRect());
    return root;
}

}  // namespace facebook::react::webos
