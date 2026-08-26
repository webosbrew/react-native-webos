/*
 * WebSocket, spoken directly over a socket.
 *
 * A TV has libQt5Network but not libQt5WebSockets - the firmware dumps have no such
 * library on any release - so there is nothing to delegate to. What it does have is
 * QSslSocket, which is a QTcpSocket that can also speak TLS, and RFC 6455 on top of that
 * is a handshake and a frame codec. Both are small enough to be worth writing rather than
 * shipping a library to avoid.
 *
 * React Native's side of this is its own WebSocket implementation in JavaScript talking to
 * a module by id: connect a socket under an id, then push what arrives back as device
 * events named websocketOpen, websocketMessage, websocketClosed and websocketFailed.
 */
#pragma once

#include <FBReactNativeSpecJSI.h>

#include <QtCore/QByteArray>
#include <QtCore/QObject>

#include <folly/dynamic.h>

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class QSslSocket;

namespace facebook::react::webos {

class WebSocketModule : public QObject, public NativeWebSocketModuleCxxSpec<WebSocketModule> {
public:
    using EventSender = std::function<void(const std::string &name, folly::dynamic payload)>;

    WebSocketModule(std::shared_ptr<CallInvoker> jsInvoker, EventSender sendEvent);
    ~WebSocketModule() override;

    void connect(jsi::Runtime &runtime, const std::string &url, std::optional<jsi::Array> protocols,
                 jsi::Object options, double socketID);
    void send(jsi::Runtime &runtime, const std::string &message, double socketID);
    void sendBinary(jsi::Runtime &runtime, const std::string &base64String, double socketID);
    void ping(jsi::Runtime &runtime, double socketID);
    void close(jsi::Runtime &runtime, double code, const std::string &reason, double socketID);

    void addListener(jsi::Runtime &runtime, const std::string &eventName);
    void removeListeners(jsi::Runtime &runtime, double count);

private:
    // One connection: the socket, plus where the handshake and the frame parser have got to.
    struct Connection {
        QSslSocket *socket{nullptr};
        QByteArray incoming;      // bytes not yet consumed by the parser
        QByteArray messageBody;   // a message being assembled across continuation frames
        std::string expectedAccept;
        bool handshakeDone{false};
        bool binaryMessage{false};
        // Whether a message is still waiting for the frame with FIN set. This is tracked
        // rather than inferred from messageBody being non-empty, because a first fragment is
        // allowed to be empty and a continuation frame that arrives with nothing to continue
        // has to be told apart from one that continues an empty message.
        bool fragmentedMessage{false};
        // Frames written before the handshake finished. The WebSocket API lets a caller
        // send as soon as it has a socket object, and the specification requires those to
        // be delivered once the connection opens - dropping them is silent data loss, and
        // the sender has no way to know.
        std::vector<QByteArray> pending;
    };

    void onReadyRead(int id);
    bool readHandshake(int id, Connection &connection);
    void readFrames(int id, Connection &connection);
    void writeFrame(int id, quint8 opcode, const QByteArray &payload);
    void flushPending(int id, Connection &connection);
    void fail(int id, const std::string &message);
    // Ends the connection over a violation of RFC 6455 rather than a socket problem: the peer
    // is owed a Close frame naming the status code it earned before the socket goes away.
    void failProtocol(int id, int code, const char *why);
    void closeConnection(int id, int code, const std::string &reason, bool notify);

    std::unordered_map<int, std::unique_ptr<Connection>> connections_;
    EventSender sendEvent_;
};

}  // namespace facebook::react::webos
