/*
 * A mounted <TextInput>, and the on-screen keyboard behind it.
 *
 * A television has no physical keyboard, so text entry means LG's virtual one, which is
 * MaliitServer speaking the wayland text-input protocol. Qt reaches it through the
 * platform input context plugin the TV ships - but only when QT_IM_MODULE names it, which
 * app/main.cpp does. Without that Qt loads no input context and QInputMethod::show() is a
 * silent no-op: the call succeeds, nothing appears, and nothing is logged.
 *
 * The item itself is an ordinary QQuickItem that accepts input method events. Qt delivers
 * what the keyboard produces as preedit and commit strings; this turns them into text and
 * tells JavaScript.
 */
#pragma once

#include "WebOSView.h"

#include "TextInputComponent.h"

#include <QtCore/QString>
#include <QtQuick/QSGSimpleTextureNode>

namespace facebook::react::webos {

class WebOSTextInputView : public WebOSView {
public:
    explicit WebOSTextInputView(QQuickItem *parent = nullptr);

    void applyTextInputProps(const BaseTextInputProps &props);

    // Called by the focus manager: a television's focus *is* the caret, so the keyboard
    // follows it rather than waiting for a separate tap.
    void setFocused(bool focused);

protected:
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) override;
    void inputMethodEvent(QInputMethodEvent *event) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;
    void keyPressEvent(QKeyEvent *event) override;
    void geometryChanged(const QRectF &newGeometry, const QRectF &oldGeometry) override;

private:
    void setText(const QString &text, bool notify);
    const WebOSTextInputEventEmitter *emitter() const;
    QString displayText() const;

    QString text_;
    QString preedit_;
    QString placeholder_;
    QColor textColor_{QColor(QStringLiteral("#ffffff"))};
    QColor placeholderColor_{QColor(QStringLiteral("#6e7681"))};
    TextAttributes textAttributes_{};
    bool secure_{false};
    bool editable_{true};
    bool textDirty_{true};
    QSGSimpleTextureNode *textureNode_{nullptr};
};

}  // namespace facebook::react::webos
