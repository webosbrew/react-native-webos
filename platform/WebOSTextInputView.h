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

#include <utility>

#include <QtCore/QMarginsF>
#include <QtCore/QPointF>
#include <QtCore/QSizeF>
#include <QtCore/QString>
#include <QtGui/QTextLayout>
#include <QtQuick/QSGSimpleTextureNode>

namespace facebook::react::webos {

// A textured node that owns what it draws.
//
// QSGSimpleTextureNode::setOwnsTexture arrived in Qt 5.4 and webOS 1 predates it. Owning
// the texture on the ITEM instead is not an option - that is exactly the use-after-free
// fixed in db7aa48, where an item freed a texture on the GUI thread while its node was
// still queued to draw. A node that deletes its own texture keeps the guarantee without
// the API: the scene graph destroys the node on the render thread with the context
// current, which is when a texture wants to go.
class OwningTextureNode : public QSGSimpleTextureNode {
public:
    ~OwningTextureNode() override { delete texture(); }

    void replaceTexture(QSGTexture *next) {
        if (texture() == next) {
            return;
        }
        delete texture();
        setTexture(next);
    }
};

class WebOSTextInputView : public WebOSView {
public:
    explicit WebOSTextInputView(QQuickItem *parent = nullptr);

    void applyTextInputProps(const WebOSTextInputProps &props);

    // Called by the focus manager: a television's focus *is* the caret, so the keyboard
    // follows it rather than waiting for a separate tap.
    void setFocused(bool focused) override;

    // Left and right move the caret; up and down move between lines in a multiline box.
    // Declined at the ends, so the key falls through to the focus manager and the viewer
    // leaves the field.
    bool handleFocusKey(const std::string &key) override;

protected:
    // Sandstone's InputField: a #4c5059 body with a .25rem corner. Without these an
    // unstyled input is a transparent rectangle with a placeholder floating in it, which
    // is not what an unstyled input looks like anywhere else.
    QColor defaultBackgroundColor() const override;
    float defaultBorderRadius() const override;

    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) override;
    void inputMethodEvent(QInputMethodEvent *event) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;
    void keyPressEvent(QKeyEvent *event) override;
    // A click - or a tap, or the Magic Remote's pointer - puts the caret where it landed
    // rather than at the end of the text. See the definition for why the base runs first.
    void mousePressEvent(QMouseEvent *event) override;
    void geometryChanged(const QRectF &newGeometry, const QRectF &oldGeometry) override;
    // Focus granted during the mounting transaction is granted to an item that is not in a
    // scene yet, and the input-method half of what that focus means needs one. This is
    // where that half is done, once there is a window. See the definition.
    void itemChange(ItemChange change, const ItemChangeData &value) override;

private:
    void setText(const QString &text, bool notify);
    void appendTyped(const QString &incoming);
    void applySubmit();
    const WebOSTextInputEventEmitter *emitter() const;
    QString displayText() const;
    // Where the caret sits, in content coordinates, given a laid-out text.
    QPointF caretPosition(const QTextLayout &layout, int position) const;
    // Scrolls so the caret is inside the visible box. Multiline only.
    void revealCaret(qreal caretTop, qreal caretBottom, qreal viewportHeight);
    // What Enter should do, once submitBehavior and multiline have both had their say.
    SubmitBehavior effectiveSubmitBehavior() const;
    // enablesReturnKeyAutomatically: whether Enter should submit nothing right now.
    bool returnKeyIsDead() const;
    // What to tell the input context about the keyboard this field wants. keyboardType,
    // inputMode, secureTextEntry, autoCorrect, spellCheck and autoCapitalize all fold into
    // one flags value, because Qt::ImHints is the only thing the wayland text-input protocol
    // carries and the on-screen keyboard is the only thing that can act on it.
    Qt::InputMethodHints inputHints() const;
    // And what its confirm key should say - returnKeyType, or enterKeyHint where the app used
    // the web spelling.
    Qt::EnterKeyType enterKeyType() const;
    // Tells the input context to re-ask, when a prop changed something it has already read.
    // Without this a field whose keyboardType arrives in a later transaction than its focus
    // keeps whatever keyboard it was first given.
    void refreshInputMethod();
    // Whether landing on this field should raise the on-screen keyboard at all.
    bool wantsSoftInput() const;
    // autoCapitalize, applied to text about to be appended.
    QString capitalized(const QString &incoming) const;
    // Builds the layout the way the paint pass does, so that caret arithmetic outside
    // updatePaintNode agrees with what is on screen. Returns the size the text laid out to,
    // which is what onContentSizeChange reports.
    QSizeF buildLayout(QTextLayout &layout, qreal contentWidth) const;
    // contentInsets(), with Sandstone's horizontal padding filled in where the app set
    // none. The paint pass and every measurement outside it have to agree on where the
    // content box is, and they did not while this arithmetic lived inline in
    // updatePaintNode - a field with no padding of its own wrapped its text at one width
    // and computed its caret at another.
    QMarginsF effectiveContentInsets() const;
    int caretLineDelta(int delta) const;
    // Which character a point inside this field is nearest, as an index into text_. The
    // inverse of what the paint pass does with caret_, and built from the same layout so
    // that it cannot describe a different one.
    int caretForPoint(const QPointF &point) const;
    // Sends onSelectionChange if the caret has actually moved since the last one. caret_ is
    // written from every path that edits the value or moves through it - a count this
    // comment used to state and that has grown past it twice - and most of those writes are
    // a step in something larger, so this is called liberally at the end of whatever
    // consumed the key or the press rather than next to each assignment; the comparison
    // below is what keeps that from being noisy.
    // {start, end} as onSelectionChange reports it, from whatever the caret is doing now.
    std::pair<int, int> currentSelection() const;
    // Record the current selection as already-reported, without reporting it. Focus uses
    // this; see the definition for why that moment in particular must stay silent.
    void rememberSelection();
    void emitSelectionIfChanged();
    // Sends onContentSizeChange if the laid-out text is a different size than last time.
    //
    // GUI THREAD ONLY. The paint pass computes this same size and throws it away, and
    // reaching for it there is the tempting version of this - but updatePaintNode runs on
    // the RENDER thread, and dispatching a JavaScript event from there is the same class of
    // bug as #52, where scene-graph textures were freed with no barrier between the two
    // threads. So it is laid out a second time, here, where an event is allowed to go out.
    void updateContentSize();
    bool canEdit() const { return editable_ && !readOnly_; }

    QString text_;
    // How many changes this view has ORIGINATED - a typed character, a Backspace, an input
    // method commit, a clearTextOnFocus - which is to say how many times it has sent
    // onChange. Every one of those goes through setText(…, notify=true), so that is the one
    // place it is incremented and the count and the events cannot drift apart.
    //
    // It exists to date the `text` prop coming the other way. JavaScript echoes the last
    // count it saw back as `mostRecentEventCount`, and a value prop arriving with a count
    // behind this one was rendered from a state that predates a change already accepted
    // here. See applyTextInputProps, which is the only reader.
    //
    // Never reset. A view is constructed per mounted node (MountingManager.cpp:111 - there
    // is no view recycling on this platform), so the count belongs to one field's whole
    // life, and monotonicity is the only property the comparison needs.
    int eventCount_{0};
    QString preedit_;
    QString placeholder_;
    QColor textColor_{QColor(QStringLiteral("#ffffff"))};
    QColor placeholderColor_{QColor(QStringLiteral("#6e7681"))};
    TextAttributes textAttributes_{};
    // secureTextEntry: what is DRAWN becomes bullets and nothing else changes. The value in
    // text_ is the real one, onChange carries the real one, and caret_ still counts in
    // characters of it - displayText() returns a mask of exactly the same length, so every
    // index computed from the laid-out text still describes the same character.
    bool secure_{false};
    bool editable_{true};
    // multiline turns this from a field into a box: the text wraps, Enter inserts a
    // newline instead of submitting, and the content scrolls within the frame rather than
    // sitting on one centred baseline.
    bool multiline_{false};
    int maximumNumberOfLines_{0};
    // How far the content is scrolled up, so that a caret past the bottom stays visible.
    qreal scrollOffset_{0};
    // Where the next character goes, as an index into text_. There is no selection a viewer
    // can MAKE, because a remote has no gesture to spare for one - no shift to hold with an
    // arrow, no drag over glyphs, no long-press convention for text on a television - and
    // React Native's `selection` prop is not in the shared props either, being a platform
    // command on iOS and Android, so nothing would arrive from JavaScript to render even if
    // there were a way to show it. So this is a position rather than a range; the
    // whole-field highlight selectTextOnFocus produces is the one exception, and it is a
    // flag of its own rather than an anchor.
    int caret_{0};
    // readOnly and editable are two spellings of the same thing; either one being false
    // means the viewer cannot type.
    bool readOnly_{false};
    bool autoFocus_{false};
    bool autoFocusRequested_{false};
    // The keyboard the field asks for, in both of React Native's spellings; inputMode is the
    // web one and wins. Kept as the strings they arrived as rather than as a resolved enum,
    // because inputHints() has to see both to know which one is set.
    QString keyboardType_;
    QString inputMode_;
    QString returnKeyType_;
    QString enterKeyHint_;
    // Only an explicit false does anything - see the note in WebOSTextInputProps.h.
    bool autoCorrect_{true};
    bool spellCheck_{true};
    bool caretHidden_{false};
    bool selectTextOnFocus_{false};
    bool clearTextOnFocus_{false};
    bool showSoftInputOnFocus_{true};
    bool enablesReturnKeyAutomatically_{false};
    // The whole value is highlighted and the next keystroke replaces it. Set by focus when
    // selectTextOnFocus is on, and cleared by the first thing that happens afterwards - this
    // is the one selection a remote can make, because focus makes it rather than a gesture.
    bool selectAll_{false};

public:
    // Whether this input still wants the focus it asked for. Answers true exactly once, so
    // that an input cannot take focus back from wherever the viewer has since moved.
    bool takeAutoFocusRequest() {
        if (!autoFocus_ || autoFocusRequested_) {
            return false;
        }
        autoFocusRequested_ = true;
        return true;
    }

private:
    int maxLength_{-1};
    // "none", "sentences", "words" or "characters" - applied as the text is typed, since
    // there is no on-screen keyboard shift state this can drive instead.
    QString autoCapitalize_;
    SubmitBehavior submitBehavior_{SubmitBehavior::Default};
    QColor caretColor_;
    // The band drawn behind a select-all, kept apart from caretColor_ because that one
    // resolves cursorColor first and a caret colour is a poor highlight.
    QColor selectionColor_;
    bool textDirty_{true};
    // What was last sent to JavaScript, so that nothing is sent twice. The impossible
    // starting values matter: they are what makes the first real selection and the first
    // real content size differ from "nothing yet" and go out.
    int lastSelectionStart_{-1};
    int lastSelectionEnd_{-1};
    QSizeF lastContentSize_{-1, -1};
    OwningTextureNode *textureNode_{nullptr};
};

}  // namespace facebook::react::webos
