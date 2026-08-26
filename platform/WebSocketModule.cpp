#include "WebSocketModule.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QUrl>
#include <QtNetwork/QSslSocket>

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
    const bool secure = target.scheme() == QLatin1String("wss");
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
    request += "Host: " + target.host().toUtf8() + "\r\n";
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

    auto sendHandshake = [socket, request]() { socket->write(request); };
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
        fail(id, "handshake refused: " + headers.left(headers.indexOf('\r')).toStdString());
        return false;
    }
    if (!headers.contains(QByteArray::fromStdString(connection.expectedAccept))) {
        fail(id, "handshake accept mismatch");
        return false;
    }

    connection.handshakeDone = true;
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
        const quint8 opcode = bytes[0] & 0x0F;
        const bool masked = (bytes[1] & 0x80) != 0;
        quint64 length = bytes[1] & 0x7F;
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
                if (payload.size() >= 2) {
                    const auto *raw = reinterpret_cast<const quint8 *>(payload.constData());
                    code = (raw[0] << 8) | raw[1];
                    reason = payload.mid(2).toStdString();
                }
                closeConnection(id, code, reason, true);
                return;
            }
            case kOpcodePong:
                break;
            case kOpcodeText:
            case kOpcodeBinary:
                connection.binaryMessage = opcode == kOpcodeBinary;
                connection.messageBody = payload;
                [[fallthrough]];
            case kOpcodeContinuation: {
                if (opcode == kOpcodeContinuation) {
                    connection.messageBody += payload;
                }
                if (!fin) {
                    break;  // more frames belong to this message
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
    if (found == connections_.end() || !found->second->handshakeDone) {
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

    found->second->socket->write(frame);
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
    sendEvent_("websocketFailed", folly::dynamic::object("id", id)("message", message));
    closeConnection(id, 1006, message, false);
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
