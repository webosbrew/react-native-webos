/*
 * Qt symbols older firmware never exported, supplied once for the whole binary.
 *
 * All three are the same story: a function that used to be INLINE in Qt's headers, so the
 * library of that era exported nothing for it, and the 5.15 headers this port compiles
 * against now call it by name. Compiling the old header's copy back in is exactly what a
 * build against those sets' own headers produced.
 *
 * Unconditional, and that is a deliberate correction rather than laziness. The tempting
 * version asks the floor firmware whether it exports each one and defines only what is
 * missing - but the floor is what the LINKER is held to, and the range the binary CLAIMS
 * reaches below it. webOS 6.4 has all three; webOS 2.2.3 through 3.9.2 have none of them,
 * and they are inside `>=2`. A probe of the floor answers a narrower question than the one
 * that matters, and answering it lost `_ZTI9QRunnable` on exactly those sets - where it is
 * a data relocation, resolved at load, so the app would not have started at all.
 *
 * Being here rather than in the Qt layer is the other half of it. A universal build
 * compiles that layer twice and seals the halves apart, so anything defined there exists
 * twice; these are ABI-neutral - QRunnable and QString contain no qreal, so their layout
 * and their code are the same whichever way the build was compiled - and one definition
 * serves both. Anything that is NOT ABI-neutral must stay in the halves. ~QSGMaterialShader
 * is next door in Qt50Compat.cpp for that reason: not because its layout differs, but
 * because it must exist for webOS 1 and must NOT for anything newer.
 *
 * Where the firmware does export them, our definition shadows an equivalent one. QRunnable's
 * destructor is empty in every Qt. The QString thunks reach the same conversion by the
 * older route, one call further round.
 */
#include <QtCore/QByteArray>
#include <QtCore/QRunnable>
#include <QtCore/QString>

// Inline in qrunnable.h until Qt 5.6, so every user emitted the vtable and typeinfo into
// its own object file and libQt5Core exported neither. The destructor is the key function,
// which is why defining this one thing brings the typeinfo back with it.
QRunnable::~QRunnable() = default;

// QString::toUtf8() and friends were out-of-line members until Qt 5.4 turned them into
// inline wrappers around private static helpers.
//
// The members are named here by their mangled symbols because the header in scope no longer
// declares them: writing s.toUtf8() would inline straight back into the helper being
// defined. A const member function returning by value takes (return slot, this), so a free
// function taking a reference and returning the same type calls it correctly - the
// declaration below IS the old member, spelled the only way that reaches it.
namespace {
QByteArray legacyToUtf8(const QString &) asm("_ZNK7QString6toUtf8Ev");
QByteArray legacyToLatin1(const QString &) asm("_ZNK7QString8toLatin1Ev");
QByteArray legacyToLocal8Bit(const QString &) asm("_ZNK7QString11toLocal8BitEv");
}  // namespace

QByteArray QString::toUtf8_helper(const QString &string) {
    return legacyToUtf8(string);
}

// The inplace overload exists so a temporary can be converted without a second allocation.
// The old Qt has no such thing, so this is the ordinary conversion; the caller was going to
// throw the string away either way.
QByteArray QString::toLatin1_helper_inplace(QString &string) {
    return legacyToLatin1(string);
}

// The only one that is not the same call under a different name: this helper takes the
// characters rather than the string, so the string has to be put back together. The
// QChar-and-length constructor is Qt 5.0 and does not route through any helper.
QByteArray QString::toLocal8Bit_helper(const QChar *data, int size) {
    return legacyToLocal8Bit(QString(data, size));
}
