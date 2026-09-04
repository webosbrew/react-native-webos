#include "WebSocketModule.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QUrl>
#include <QtNetwork/QSslSocket>

#include <glog/logging.h>

#include <cstdio>
#include <cstring>

namespace facebook::react::webos {

namespace {

constexpr quint8 kOpcodeContinuation = 0x0;
constexpr quint8 kOpcodeText = 0x1;
constexpr quint8 kOpcodeBinary = 0x2;
constexpr quint8 kOpcodeClose = 0x8;
constexpr quint8 kOpcodePing = 0x9;
constexpr quint8 kOpcodePong = 0xA;

// RFC 6455's magic string. The server appends it to the key we sent, hashes the result and
// returns it; checking that is what distinguishes a WebSocket server from anything else
// that happened to answer on that port.
constexpr const char *kHandshakeGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

QByteArray acceptFor(const QByteArray &key) {
    return QCryptographicHash::hash(key + kHandshakeGuid, QCryptographicHash::Sha1).toBase64();
}

// A key is 16 random bytes, base64. Randomness here is not a security property - the
// masking below is not either - but a server is entitled to reject a repeated key.
QByteArray makeKey(int id) {
    QByteArray key(16, 0);
    char *raw = key.data();
    for (int index = 0; index < 16; ++index) {
        raw[index] = static_cast<char>((id * 31 + index * 97 + (index << 3)) & 0xFF);
    }
    return key.toBase64();
}

bool isValidOpcode(quint8 opcode) {
    switch (opcode) {
        case kOpcodeContinuation:
        case kOpcodeText:
        case kOpcodeBinary:
        case kOpcodeClose:
        case kOpcodePing:
        case kOpcodePong:
            return true;
        default:
            return false;
    }
}

// The codes a peer is allowed to put on the wire. 1004 was never assigned, 1005 and 1006 are
// what a local implementation reports when there was no code at all, 1015 describes a TLS
// failure that the peer cannot have survived long enough to tell us about, and the rest of
// the range below 3000 is reserved for revisions of the protocol that do not exist.
bool isValidCloseCode(int code) {
    return (code >= 1000 && code <= 1003) || (code >= 1007 && code <= 1011) ||
           (code >= 3000 && code <= 4999);
}

// UTF-8 as the standard actually defines it, which is narrower than what a decoder will
// usually accept: a code point has exactly one encoding, so an overlong form is rejected
// rather than folded, the surrogate range belongs to UTF-16 and never appears here, and
// nothing above U+10FFFF is a code point at all. QString::fromUtf8 replaces all of those with
// U+FFFD instead of reporting them, which is the opposite of what is needed to answer the
// question "was this valid".
bool isValidUtf8(const QByteArray &bytes) {
    const auto *raw = reinterpret_cast<const quint8 *>(bytes.constData());
    const int size = bytes.size();
    int index = 0;
    while (index < size) {
        const quint8 first = raw[index];
        int continuations = 0;
        quint32 point = 0;
        if (first < 0x80) {
            index += 1;
            continue;
        } else if ((first & 0xE0) == 0xC0) {
            continuations = 1;
            point = first & 0x1F;
        } else if ((first & 0xF0) == 0xE0) {
            continuations = 2;
            point = first & 0x0F;
        } else if ((first & 0xF8) == 0xF0) {
            continuations = 3;
            point = first & 0x07;
        } else {
            return false;  // a stray continuation byte, or a lead byte for a length that
                           // UTF-8 stopped having when it was capped at four bytes
        }
        if (index + continuations >= size) {
            return false;  // truncated: the message ended mid-sequence
        }
        for (int step = 1; step <= continuations; ++step) {
            const quint8 next = raw[index + step];
            if ((next & 0xC0) != 0x80) {
                return false;
            }
            point = (point << 6) | (next & 0x3F);
        }
        if (point < 0x80 || (continuations >= 2 && point < 0x800) ||
            (continuations == 3 && point < 0x10000)) {
            return false;  // encoded in more bytes than the code point needs
        }
        if (point > 0x10FFFF || (point >= 0xD800 && point <= 0xDFFF)) {
            return false;
        }
        index += continuations + 1;
    }
    return true;
}

}  // namespace

WebSocketModule::WebSocketModule(std::shared_ptr<CallInvoker> jsInvoker, EventSender sendEvent)
    : NativeWebSocketModuleCxxSpec<WebSocketModule>(std::move(jsInvoker)),
      sendEvent_(std::move(sendEvent)) {}

WebSocketModule::~WebSocketModule() = default;

void WebSocketModule::connect(jsi::Runtime & /*runtime*/, const std::string &url,
                              std::optional<jsi::Array> /*protocols*/, jsi::Object /*options*/,
                              double socketID) {
    const int id = static_cast<int>(socketID);
    const QUrl target(QString::fromStdString(url));
    // http and https as well as ws and wss: Fast Refresh opens `http://host/hot`, because
    // metro's HMR client derives its socket URL from the dev server's own scheme and never
    // rewrites it. Matching only "wss" would connect to an https dev server in plaintext.
    const QString scheme = target.scheme();
    const bool secure =
            scheme == QLatin1String("wss") || scheme == QLatin1String("https");
    const int port = target.port(secure ? 443 : 80);

    auto connection = std::make_unique<Connection>();
    connection->socket = new QSslSocket(this);

    const QByteArray key = makeKey(id);
    connection->expectedAccept = acceptFor(key).toStdString();

    QString resource = target.path().isEmpty() ? QStringLiteral("/") : target.path();
    if (target.hasQuery()) {
        resource += QLatin1Char('?') + target.query();
    }

    QByteArray request;
    request += "GET " + resource.toUtf8() + " HTTP/1.1\r\n";
    // The port belongs in Host unless it is the scheme's default. Leaving it out is the
    // kind of omission that works against every server on port 80 or 443 and fails against
    // every other one - a dev server on 8081, a test server on 9001 - with a 400 that says
    // "missing port in HTTP Host header". Both of this port's own WebSocket consumers run
    // on non-standard ports, so this was broken for both of them.
    const bool defaultPort = (secure && port == 443) || (!secure && port == 80);
    request += "Host: " + target.host().toUtf8();
    if (!defaultPort) {
        request += ":" + QByteArray::number(port);
    }
    request += "\r\n";
    request += "Upgrade: websocket\r\n";
    request += "Connection: Upgrade\r\n";
    request += "Sec-WebSocket-Key: " + key + "\r\n";
    request += "Sec-WebSocket-Version: 13\r\n";
    request += "\r\n";

    auto *socket = connection->socket;
    connections_.emplace(id, std::move(connection));

    QObject::connect(socket, &QSslSocket::readyRead, this, [this, id]() { onReadyRead(id); });
    QObject::connect(socket, &QSslSocket::disconnected, this,
                     [this, id]() { closeConnection(id, 1006, "connection closed", true); });
    // The error signal is overloaded in Qt 5.12, so the cast names which one.
    QObject::connect(socket,
                     static_cast<void (QAbstractSocket::*)(QAbstractSocket::SocketError)>(
                             &QAbstractSocket::error),
                     this, [this, id, socket](QAbstractSocket::SocketError) {
                         fail(id, socket->errorString().toStdString());
                     });

    LOG(INFO) << "[ws] " << id << " connecting to " << qPrintable(target.host()) << ":"
              << port << qPrintable(resource) << " (" << (secure ? "wss" : "ws") << ")";

    auto sendHandshake = [socket, request, id]() {
        LOG(INFO) << "[ws] " << id << " connected, sending handshake";
        socket->write(request);
    };
    if (secure) {
        QObject::connect(socket, &QSslSocket::encrypted, this, sendHandshake);
        socket->connectToHostEncrypted(target.host(), static_cast<quint16>(port));
    } else {
        QObject::connect(socket, &QSslSocket::connected, this, sendHandshake);
        socket->connectToHost(target.host(), static_cast<quint16>(port));
    }
}

void WebSocketModule::onReadyRead(int id) {
    auto found = connections_.find(id);
    if (found == connections_.end()) {
        return;
    }
    Connection &connection = *found->second;
    connection.incoming += connection.socket->readAll();

    if (!connection.handshakeDone && !readHandshake(id, connection)) {
        return;
    }
    readFrames(id, connection);
}

bool WebSocketModule::readHandshake(int id, Connection &connection) {
    const int end = connection.incoming.indexOf("\r\n\r\n");
    if (end < 0) {
        return false;  // headers still arriving
    }

    const QByteArray headers = connection.incoming.left(end);
    connection.incoming.remove(0, end + 4);

    if (!headers.startsWith("HTTP/1.1 101")) {
        // The whole status line, not a prefix of it: the reason a server refuses a
        // handshake is the one thing worth reporting, and truncating it hid a plain
        // English explanation of this very bug for one debugging session.
        const int endOfLine = headers.indexOf('\r');
        fail(id, "handshake refused: " +
                         (endOfLine > 0 ? headers.left(endOfLine) : headers.left(200)).toStdString());
        return false;
    }
    if (!headers.contains(QByteArray::fromStdString(connection.expectedAccept))) {
        fail(id, "handshake accept mismatch");
        return false;
    }

    LOG(INFO) << "[ws] " << id << " handshake accepted";
    connection.handshakeDone = true;
    // Anything the caller sent while the handshake was in flight goes out now, before the
    // open event, so that message order matches the order they were sent in.
    flushPending(id, connection);
    sendEvent_("websocketOpen", folly::dynamic::object("id", id)("protocol", ""));
    return true;
}

void WebSocketModule::readFrames(int id, Connection &connection) {
    while (true) {
        QByteArray &buffer = connection.incoming;
        if (buffer.size() < 2) {
            return;
        }

        const auto *bytes = reinterpret_cast<const quint8 *>(buffer.constData());
        const bool fin = (bytes[0] & 0x80) != 0;
        // The handshake asks for no extension, so nothing has been agreed that would give a
        // reserved bit a meaning. A frame that sets one is being read under rules this parser
        // was never told, and carrying on with the bytes as if they were ordinary payload is
        // worse than refusing them.
        if ((bytes[0] & 0x70) != 0) {
            failProtocol(id, 1002, "reserved bit set with no extension negotiated");
            return;
        }
        const quint8 opcode = bytes[0] & 0x0F;
        if (!isValidOpcode(opcode)) {
            failProtocol(id, 1002, "unassigned opcode");
            return;
        }
        const bool control = (opcode & 0x08) != 0;
        const bool masked = (bytes[1] & 0x80) != 0;
        quint64 length = bytes[1] & 0x7F;
        // A control frame has to be deliverable in the middle of a fragmented message, which
        // is only possible if it is complete on its own and short enough to never be split:
        // hence no fragmentation, and a length that fits in the seven bits here without the
        // extended fields. Both are checked on the raw length nibble, before 126 and 127 are
        // read as escapes, because for a control frame those values are themselves the error.
        if (control && (length > 125 || !fin)) {
            failProtocol(id, 1002,
                         length > 125 ? "control frame longer than 125 bytes"
                                      : "fragmented control frame");
            return;
        }
        int offset = 2;

        if (length == 126) {
            if (buffer.size() < offset + 2) {
                return;
            }
            length = (quint64(bytes[2]) << 8) | bytes[3];
            offset += 2;
        } else if (length == 127) {
            if (buffer.size() < offset + 8) {
                return;
            }
            length = 0;
            for (int index = 0; index < 8; ++index) {
                length = (length << 8) | bytes[offset + index];
            }
            offset += 8;
        }

        // A server must not mask, but handling it costs four bytes of bookkeeping.
        quint8 mask[4] = {0, 0, 0, 0};
        if (masked) {
            if (buffer.size() < offset + 4) {
                return;
            }
            std::memcpy(mask, bytes + offset, 4);
            offset += 4;
        }

        if (static_cast<quint64>(buffer.size()) < offset + length) {
            return;  // payload still arriving
        }

        QByteArray payload = buffer.mid(offset, static_cast<int>(length));
        if (masked) {
            // data(), not operator[]: Qt 5.15's headers turn a mutable QByteArray's
            // operator[] into a QByteRef whose deprecation warning calls a symbol the TV's
            // 5.12 does not export, so the app fails to link.
            char *raw = payload.data();
            for (int index = 0; index < payload.size(); ++index) {
                raw[index] = static_cast<char>(raw[index] ^ mask[index % 4]);
            }
        }
        buffer.remove(0, offset + static_cast<int>(length));

        switch (opcode) {
            case kOpcodePing:
                writeFrame(id, kOpcodePong, payload);
                break;
            case kOpcodeClose: {
                int code = 1005;
                std::string reason;
                if (payload.size() == 1) {
                    // A status code is two bytes or it is absent. One byte is half of one,
                    // and there is no reading of it that is not a guess.
                    failProtocol(id, 1002, "close frame carrying a one-byte payload");
                    return;
                }
                if (payload.size() >= 2) {
                    const auto *raw = reinterpret_cast<const quint8 *>(payload.constData());
                    code = (raw[0] << 8) | raw[1];
                    if (!isValidCloseCode(code)) {
                        failProtocol(id, 1002, "close frame carrying a reserved status code");
                        return;
                    }
                    const QByteArray reasonText = payload.mid(2);
                    if (!isValidUtf8(reasonText)) {
                        failProtocol(id, 1007, "close reason is not valid UTF-8");
                        return;
                    }
                    reason = reasonText.toStdString();
                }
                closeConnection(id, code, reason, true);
                return;
            }
            case kOpcodePong:
                break;
            case kOpcodeText:
            case kOpcodeBinary:
                if (connection.fragmentedMessage) {
                    // The previous message has not seen its FIN yet, and the two would be
                    // indistinguishable once their payloads were appended to each other.
                    failProtocol(id, 1002, "data frame arrived inside a fragmented message");
                    return;
                }
                connection.binaryMessage = opcode == kOpcodeBinary;
                connection.messageBody = payload;
                [[fallthrough]];
            case kOpcodeContinuation: {
                if (opcode == kOpcodeContinuation) {
                    if (!connection.fragmentedMessage) {
                        failProtocol(id, 1002, "continuation frame with no message to continue");
                        return;
                    }
                    connection.messageBody += payload;
                }
                if (!fin) {
                    connection.fragmentedMessage = true;
                    break;  // more frames belong to this message
                }
                connection.fragmentedMessage = false;
                // The whole message is checked here, at completion, rather than each fragment
                // as it lands. A fully incremental validator would reject a bad byte at the
                // moment it arrives, which is what the standard permits and what a stricter
                // implementation does, but it has to carry the state of a multi-byte sequence
                // across a fragment boundary. The verdict is identical either way; only the
                // timing differs, so this takes the simpler correct version.
                if (!connection.binaryMessage && !isValidUtf8(connection.messageBody)) {
                    failProtocol(id, 1007, "text message is not valid UTF-8");
                    return;
                }
                // React Native's WebSocket expects binary as base64 and says so with the
                // `type` field; text goes as-is.
                sendEvent_("websocketMessage",
                           folly::dynamic::object("id", id)(
                                   "type", connection.binaryMessage ? "binary" : "text")(
                                   "data", connection.binaryMessage
                                           ? connection.messageBody.toBase64().toStdString()
                                           : connection.messageBody.toStdString()));
                connection.messageBody.clear();
                break;
            }
            default:
                break;
        }
    }
}

void WebSocketModule::writeFrame(int id, quint8 opcode, const QByteArray &payload) {
    auto found = connections_.find(id);
    if (found == connections_.end()) {
        return;
    }

    QByteArray frame;
    frame.append(static_cast<char>(0x80 | opcode));  // FIN, one frame per message

    const int size = payload.size();
    // Client frames must be masked - servers close the connection over this - so the
    // length byte always has its top bit set.
    if (size < 126) {
        frame.append(static_cast<char>(0x80 | size));
    } else if (size <= 0xFFFF) {
        frame.append(static_cast<char>(0x80 | 126));
        frame.append(static_cast<char>((size >> 8) & 0xFF));
        frame.append(static_cast<char>(size & 0xFF));
    } else {
        frame.append(static_cast<char>(0x80 | 127));
        for (int shift = 56; shift >= 0; shift -= 8) {
            frame.append(static_cast<char>((static_cast<quint64>(size) >> shift) & 0xFF));
        }
    }

    const quint8 mask[4] = {0x37, 0xFA, 0x21, 0x3D};
    frame.append(reinterpret_cast<const char *>(mask), 4);
    QByteArray masked = payload;
    char *raw = masked.data();
    for (int index = 0; index < masked.size(); ++index) {
        raw[index] = static_cast<char>(raw[index] ^ mask[index % 4]);
    }
    frame += masked;

    // Queued rather than dropped when the handshake is still in flight. A caller that
    // sends immediately after connecting is doing something the WebSocket API allows, and
    // silently discarding those frames is the kind of bug that looks like the *other* end
    // being broken.
    if (!found->second->handshakeDone) {
        found->second->pending.push_back(frame);
        return;
    }
    found->second->socket->write(frame);
}

void WebSocketModule::flushPending(int id, Connection &connection) {
    for (const QByteArray &frame : connection.pending) {
        connection.socket->write(frame);
    }
    connection.pending.clear();
}

void WebSocketModule::send(jsi::Runtime & /*runtime*/, const std::string &message,
                           double socketID) {
    writeFrame(static_cast<int>(socketID), kOpcodeText, QByteArray::fromStdString(message));
}

void WebSocketModule::sendBinary(jsi::Runtime & /*runtime*/, const std::string &base64String,
                                 double socketID) {
    writeFrame(static_cast<int>(socketID), kOpcodeBinary,
               QByteArray::fromBase64(QByteArray::fromStdString(base64String)));
}

void WebSocketModule::ping(jsi::Runtime & /*runtime*/, double socketID) {
    writeFrame(static_cast<int>(socketID), kOpcodePing, {});
}

void WebSocketModule::close(jsi::Runtime & /*runtime*/, double code, const std::string &reason,
                            double socketID) {
    const int id = static_cast<int>(socketID);
    QByteArray payload;
    const int closeCode = static_cast<int>(code);
    payload.append(static_cast<char>((closeCode >> 8) & 0xFF));
    payload.append(static_cast<char>(closeCode & 0xFF));
    payload += QByteArray::fromStdString(reason);
    writeFrame(id, kOpcodeClose, payload);
    closeConnection(id, closeCode, reason, true);
}

void WebSocketModule::fail(int id, const std::string &message) {
    LOG(ERROR) << "[ws] " << id << " failed: " << message;
    sendEvent_("websocketFailed", folly::dynamic::object("id", id)("message", message));
    closeConnection(id, 1006, message, false);
}

void WebSocketModule::failProtocol(int id, int code, const char *why) {
    QByteArray payload;
    payload.append(static_cast<char>((code >> 8) & 0xFF));
    payload.append(static_cast<char>(code & 0xFF));
    // The Close frame goes out first and fail() only afterwards: a peer that broke the
    // protocol is still owed the code that says which rule it broke, and fail() takes the
    // socket away. Reported as a failure rather than a clean close because nothing the caller
    // asked for is what ended the connection.
    writeFrame(id, kOpcodeClose, payload);
    fail(id, std::string(why) + " (closing with " + std::to_string(code) + ")");
}

void WebSocketModule::closeConnection(int id, int code, const std::string &reason, bool notify) {
    auto found = connections_.find(id);
    if (found == connections_.end()) {
        return;
    }
    auto connection = std::move(found->second);
    connections_.erase(found);

    if (connection->socket != nullptr) {
        // Disconnected first: closing the socket re-enters this function otherwise, and
        // the connection is already gone from the map.
        connection->socket->disconnect();
        connection->socket->close();
        connection->socket->deleteLater();
    }
    if (notify) {
        sendEvent_("websocketClosed",
                   folly::dynamic::object("id", id)("code", code)("reason", reason));
    }
}

void WebSocketModule::addListener(jsi::Runtime & /*runtime*/, const std::string & /*eventName*/) {}

void WebSocketModule::removeListeners(jsi::Runtime & /*runtime*/, double /*count*/) {}

}  // namespace facebook::react::webos
