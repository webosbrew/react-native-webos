#include "Networking.h"

#include "AsciiText.h"

#include <QtCore/QBuffer>

#include <QtCore/QByteArray>
#include <QtCore/QDateTime>
#include <QtCore/QFile>
#include <QtCore/QtGlobal>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include "QtEventLoop.h"

#include <folly/dynamic.h>
#include <glog/logging.h>
#include <jsi/JSIDynamic.h>

#include <cctype>
#include <cstdio>
#include <vector>

namespace facebook::react::webos {

namespace {

// The names RCTNetworking's JavaScript listens for. Spelling them wrong fails silently:
// the transfer happens and nobody hears about it.
constexpr const char *kResponseEvent = "didReceiveNetworkResponse";
constexpr const char *kDataEvent = "didReceiveNetworkData";
constexpr const char *kIncrementalDataEvent = "didReceiveNetworkIncrementalData";
constexpr const char *kCompleteEvent = "didCompleteNetworkResponse";
constexpr const char *kUploadEvent = "didSendNetworkData";

// Per-request tracing, off unless asked for - RN_WEBOS_NET=1, the same shape as
// RN_WEBOS_PROPS and RN_WEBOS_FOCUS.
//
// It used to be unconditional, and there was a lot of it: twelve lines a request, including
// one per header and three saying which event had just been sent. On a desktop that is
// noise; on a television it is a leak. app/main.cpp sends stdout and stderr to
// /tmp/<exe>.log, /tmp is tmpfs, and 258 bytes a request is ~22 MB of RAM a day for an app
// polling once a second - none of it reclaimable while the app runs. What survives here is
// one line in and one line out, and only when someone asked to see them; a request that
// FAILED still says so unconditionally, because that is a diagnostic rather than a trace.
//
// Read once: this is on the path of every request, and getenv is not free.
bool tracing() {
    static const bool on = qEnvironmentVariableIsSet("RN_WEBOS_NET");
    return on;
}

folly::dynamic headersOf(QNetworkReply *reply) {
    folly::dynamic headers = folly::dynamic::object();
    for (const auto &pair : reply->rawHeaderPairs()) {
        headers[pair.first.toStdString()] = pair.second.toStdString();
    }
    return headers;
}

std::string stringProperty(jsi::Runtime &runtime, const jsi::Object &object, const char *name) {
    const auto value = object.getProperty(runtime, name);
    return value.isString() ? value.asString(runtime).utf8(runtime) : std::string();
}

int intProperty(jsi::Runtime &runtime, const jsi::Object &object, const char *name,
                int fallback) {
    const auto value = object.getProperty(runtime, name);
    return value.isNumber() ? static_cast<int>(value.asNumber()) : fallback;
}

// Promise.resolve(value) / Promise.reject(reason). The same two lines as in
// platform/CoreModules.cpp, and duplicated rather than shared for the reason that file
// gives: they are three lines each, and a header shared between two modules to hold them
// would be more machinery than the thing it holds.
jsi::Value resolved(jsi::Runtime &runtime, jsi::Value value) {
    auto promise = runtime.global().getPropertyAsObject(runtime, "Promise");
    return promise.getPropertyAsFunction(runtime, "resolve")
            .callWithThis(runtime, promise, std::move(value));
}

jsi::Value rejected(jsi::Runtime &runtime, const std::string &reason) {
    auto promise = runtime.global().getPropertyAsObject(runtime, "Promise");
    return promise.getPropertyAsFunction(runtime, "reject")
            .callWithThis(runtime, promise, jsi::String::createFromUtf8(runtime, reason));
}

// An id for bytes this side minted. Opaque to JavaScript - it is only ever a key back
// into the store - so this is a counter and a clock rather than a real uuid, which would
// need a random source Qt 5.0 does not offer without QUuid.
std::string mintBlobId() {
    static quint64 counter = 0;
    return "webos-" + std::to_string(QDateTime::currentMSecsSinceEpoch()) + "-" +
           std::to_string(++counter);
}

// Whatever the reply says its body is, for the Blob's `type`. Content-Type carries
// parameters (`; charset=utf-8`) that a MIME type should not, and Blob.type is compared
// against bare types by app code.
std::string mimeTypeOf(QNetworkReply *reply) {
    const QByteArray raw = reply->rawHeader("Content-Type");
    const int semicolon = raw.indexOf(';');
    const QByteArray type = semicolon < 0 ? raw : raw.left(semicolon);
    return asciiLower(asciiTrimmed(type)).toStdString();
}

// Released when JavaScript drops the last reference to a blob.
//
// WHY THIS EXISTS AT ALL. Nothing in whatwg-fetch ever calls Blob.close(): it reads a
// response body and forgets the blob. Without a collector the bytes of every fetched
// response would stay in this process for as long as it runs, which for an app polling a
// JSON API is a leak measured in megabytes an hour - the same arithmetic the tracing note
// above does for log lines. React Native's own platforms solve it exactly this way, with
// a jsi::HostObject hung off the BlobData object (Libraries/Blob/BlobManager.js
// createBlobCollector), so that Hermes' finalizer is what frees the bytes.
class BlobCollector : public jsi::HostObject {
public:
    explicit BlobCollector(std::string blobId) : blobId_(std::move(blobId)) {}

    ~BlobCollector() override { BlobStore::instance().release(blobId_); }

private:
    std::string blobId_;
};

// BlobManager.js calls global.__blobCollectorProvider(blobId) if it is there and skips
// collection if it is not, so this is installed rather than assumed. Idempotent: it is
// called from every entry point that has a runtime in hand, because which one runs first
// depends on what the app touches.
void installBlobCollector(jsi::Runtime &runtime) {
    if (!runtime.global().getProperty(runtime, "__blobCollectorProvider").isUndefined()) {
        return;
    }
    runtime.global().setProperty(
            runtime, "__blobCollectorProvider",
            jsi::Function::createFromHostFunction(
                    runtime, jsi::PropNameID::forAscii(runtime, "__blobCollectorProvider"), 1,
                    [](jsi::Runtime &rt, const jsi::Value &, const jsi::Value *args,
                       size_t count) -> jsi::Value {
                        if (count < 1 || !args[0].isString()) {
                            return jsi::Value::null();
                        }
                        return jsi::Object::createFromHostObject(
                                rt, std::make_shared<BlobCollector>(args[0].getString(rt).utf8(rt)));
                    }));
}

// ---------------------------------------------------------------------------------------
// Request bodies.
//
// React Native's convertRequestBody (Libraries/Network/convertRequestBody.js) produces one
// of five shapes and this has to read all of them. It used to read `string` and nothing
// else, and the comment above it claimed the others "said so rather than failing quietly"
// - which they did not: a FormData POST sent a zero-byte body with no Content-Type and the
// server answered 200 on nothing (issue #16). Every branch below either encodes the body
// or prints why it could not.
// ---------------------------------------------------------------------------------------

// A local file named by a `uri` part. Only local ones: `content://` and `ph://` are
// Android and iOS content providers, and a television has neither.
bool readLocalFile(const std::string &uri, QByteArray &out, std::string &why) {
    const QString source = QString::fromStdString(uri);
    QString path;
    if (source.startsWith(QLatin1String("file://"))) {
        path = QUrl(source).toLocalFile();
    } else if (!source.contains(QString::fromLatin1("://"))) {
        // fromLatin1 rather than QLatin1String, and that is a firmware-symbol choice
        // rather than a style one. QString::contains(QLatin1String, Qt::CaseSensitivity)
        // arrived in Qt 5.3 and is an exported symbol; the QString overload is Qt 4 and is
        // what every television has. startsWith above is safe because ITS QLatin1String
        // overload predates Qt 5 - platform/ImageLoader.cpp has relied on it since the
        // first remote image. See platform/TextSupport.cpp's header for the same trap
        // caught the expensive way.
        path = source;
    } else {
        why = "unsupported URI scheme";
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        why = file.errorString().toStdString();
        return false;
    }
    out = file.readAll();
    return true;
}

// Whether the object carries anything that was MEANT to be a body. RCTNetworking always
// passes `trackingName` alongside, so an empty object is not the test; the test is whether
// any own property other than that one is set.
bool hasBodyKey(jsi::Runtime &runtime, const jsi::Object &shape) {
    const auto names = shape.getPropertyNames(runtime);
    const size_t count = names.size(runtime);
    for (size_t index = 0; index < count; ++index) {
        const auto name = names.getValueAtIndex(runtime, index);
        if (!name.isString()) {
            continue;
        }
        const std::string key = name.asString(runtime).utf8(runtime);
        if (key == "trackingName") {
            continue;
        }
        if (!shape.getProperty(runtime, key.c_str()).isUndefined()) {
            return true;
        }
    }
    return false;
}

// What reading a body shape produced. `Absent` is not a failure: a GET carries no body
// at all, and RCTNetworking still passes an object - `{trackingName}` - so a plain
// "nothing here" has to be distinguishable from "something here that this does not
// understand", or every GET in the app prints a diagnostic.
enum class BodyResult { Encoded, Absent, Unknown };

// The bytes of one shape - a whole body or one multipart part, since convertRequestBody
// and FormData.getParts use the same keys. Anything but Encoded leaves `out` empty, and
// `why` says what was asked for.
BodyResult bytesOfShape(jsi::Runtime &runtime, const jsi::Object &shape, QByteArray &out,
                        std::string &why) {
    const auto text = shape.getProperty(runtime, "string");
    if (text.isString()) {
        out = QByteArray::fromStdString(text.asString(runtime).utf8(runtime));
        return BodyResult::Encoded;
    }
    const auto base64 = shape.getProperty(runtime, "base64");
    if (base64.isString()) {
        // What an ArrayBuffer or a typed array becomes on the way through
        // convertRequestBody. Dropped silently before this.
        out = QByteArray::fromBase64(
                QByteArray::fromStdString(base64.asString(runtime).utf8(runtime)));
        return BodyResult::Encoded;
    }
    const auto blob = shape.getProperty(runtime, "blob");
    if (blob.isObject()) {
        std::string blobId;
        int offset = 0;
        int size = 0;
        if (!blobDataFrom(runtime, blob.asObject(runtime), blobId, offset, size)) {
            why = "blob " + blobId + " is not held by this process";
            return BodyResult::Unknown;
        }
        out = BlobStore::instance().slice(blobId, offset, size);
        return BodyResult::Encoded;
    }
    const auto uri = shape.getProperty(runtime, "uri");
    if (uri.isString()) {
        const std::string source = uri.asString(runtime).utf8(runtime);
        std::string reason;
        if (!readLocalFile(source, out, reason)) {
            why = "uri " + source + ": " + reason;
            return BodyResult::Unknown;
        }
        return BodyResult::Encoded;
    }
    // Every key convertRequestBody can produce has been tried. What is left is either an
    // empty body - `{trackingName}` and nothing else, which is what a GET sends - or a
    // shape React Native grew after this was written.
    if (!hasBodyKey(runtime, shape)) {
        return BodyResult::Absent;
    }
    why = "no key this platform understands";
    return BodyResult::Unknown;
}

// A boundary that is guaranteed not to occur in any part, which is the one property a
// multipart boundary has to have. Checked rather than assumed: the parts are already in
// memory, so looking is cheap and a collision would corrupt the upload in a way the
// server would report as malformed form data rather than as anything to do with this.
QByteArray boundaryFor(const std::vector<QByteArray> &parts) {
    static quint64 counter = 0;
    for (int attempt = 0; attempt < 16; ++attempt) {
        QByteArray candidate = "----ReactNativeWebOSFormBoundary" +
                               QByteArray::number(QDateTime::currentMSecsSinceEpoch(), 16) +
                               QByteArray::number(qulonglong(++counter), 16);
        bool clashes = false;
        for (const QByteArray &part : parts) {
            if (part.contains(candidate)) {
                clashes = true;
                break;
            }
        }
        if (!clashes) {
            return candidate;
        }
    }
    return "----ReactNativeWebOSFormBoundaryLastResort";
}

// multipart/form-data, RFC 7578. Each part's headers were built by FormData.getParts and
// turned into [name, value] pairs by js/RCTNetworking.webos.js, so content-disposition and
// content-type are already correct and are copied through rather than reinvented.
QByteArray encodeMultipart(jsi::Runtime &runtime, const jsi::Array &parts, int id,
                           QByteArray &boundary) {
    const size_t count = parts.size(runtime);
    std::vector<QByteArray> headerBlocks;
    std::vector<QByteArray> bodies;
    headerBlocks.reserve(count);
    bodies.reserve(count);

    for (size_t index = 0; index < count; ++index) {
        const auto value = parts.getValueAtIndex(runtime, index);
        if (!value.isObject()) {
            LOG(WARNING) << "[net] " << id << " formData part " << int(index)
                         << " is not an object, skipped";
            continue;
        }
        const auto part = value.asObject(runtime);

        QByteArray body;
        std::string why;
        if (bytesOfShape(runtime, part, body, why) != BodyResult::Encoded) {
            LOG(WARNING) << "[net] " << id << " formData part \""
                         << stringProperty(runtime, part, "fieldName") << "\" dropped: "
                         << why;
            continue;
        }

        QByteArray headers;
        const auto headerValue = part.getProperty(runtime, "headers");
        if (headerValue.isObject() && headerValue.asObject(runtime).isArray(runtime)) {
            const auto pairs = headerValue.asObject(runtime).asArray(runtime);
            const size_t pairCount = pairs.size(runtime);
            for (size_t pairIndex = 0; pairIndex < pairCount; ++pairIndex) {
                const auto entryValue = pairs.getValueAtIndex(runtime, pairIndex);
                if (!entryValue.isObject()) {
                    continue;
                }
                const auto entry = entryValue.asObject(runtime).asArray(runtime);
                if (entry.size(runtime) < 2) {
                    continue;
                }
                const auto name = entry.getValueAtIndex(runtime, 0);
                const auto content = entry.getValueAtIndex(runtime, 1);
                if (name.isString() && content.isString()) {
                    headers += QByteArray::fromStdString(name.asString(runtime).utf8(runtime));
                    headers += ": ";
                    headers += QByteArray::fromStdString(content.asString(runtime).utf8(runtime));
                    headers += "\r\n";
                }
            }
        }
        headerBlocks.push_back(headers);
        bodies.push_back(body);
    }

    boundary = boundaryFor(bodies);

    QByteArray out;
    for (size_t index = 0; index < bodies.size(); ++index) {
        out += "--";
        out += boundary;
        out += "\r\n";
        out += headerBlocks[index];
        out += "\r\n";
        out += bodies[index];
        out += "\r\n";
    }
    out += "--";
    out += boundary;
    out += "--\r\n";
    return out;
}

// Content-Type for a multipart body, without stepping on one the app set deliberately.
// The header loop in sendRequest has already run, so anything present here came from
// JavaScript.
void applyMultipartContentType(QNetworkRequest &request, const QByteArray &boundary, int id) {
    const QByteArray existing = asciiTrimmed(request.rawHeader("Content-Type"));
    if (existing.isEmpty()) {
        request.setRawHeader("Content-Type", "multipart/form-data; boundary=" + boundary);
        return;
    }
    if (asciiLower(existing).startsWith("multipart/")) {
        // An app that wrote `multipart/form-data` by hand cannot have known the boundary,
        // which is generated here. Keep the subtype it chose, replace the parameters.
        const int semicolon = existing.indexOf(';');
        const QByteArray subtype = semicolon < 0 ? existing : existing.left(semicolon);
        request.setRawHeader("Content-Type", subtype + "; boundary=" + boundary);
        return;
    }
    // Not multipart at all. The body is still multipart, so say so rather than send a
    // request no server can parse without a word about why.
    LOG(WARNING) << "[net] " << id << " FormData body sent with Content-Type: "
                 << existing.constData()
                 << ", which is not multipart - the server will not find the boundary";
}

}  // namespace

// ---------------------------------------------------------------------------------------
// BlobStore
// ---------------------------------------------------------------------------------------

BlobStore &BlobStore::instance() {
    static BlobStore store;
    return store;
}

std::string BlobStore::insert(QByteArray data) {
    const std::string blobId = mintBlobId();
    insert(blobId, std::move(data));
    return blobId;
}

void BlobStore::insert(const std::string &blobId, QByteArray data) {
    auto existing = blobs_.find(blobId);
    if (existing != blobs_.end()) {
        bytes_ -= existing->second.size();
    }
    bytes_ += data.size();
    blobs_[blobId] = std::move(data);
}

bool BlobStore::contains(const std::string &blobId) const {
    return blobs_.find(blobId) != blobs_.end();
}

QByteArray BlobStore::slice(const std::string &blobId, int offset, int size) const {
    auto found = blobs_.find(blobId);
    if (found == blobs_.end()) {
        return QByteArray();
    }
    // Clamped rather than trusted: offset and size come from JavaScript, and Blob.slice
    // does its own arithmetic on them before they arrive here.
    const int available = found->second.size();
    const int from = qBound(0, offset, available);
    const int length = qBound(0, size, available - from);
    return found->second.mid(from, length);
}

void BlobStore::release(const std::string &blobId) {
    auto found = blobs_.find(blobId);
    if (found == blobs_.end()) {
        return;
    }
    bytes_ -= found->second.size();
    blobs_.erase(found);
}

bool blobDataFrom(jsi::Runtime &runtime, const jsi::Object &data, std::string &blobId,
                  int &offset, int &size) {
    blobId = stringProperty(runtime, data, "blobId");
    offset = intProperty(runtime, data, "offset", 0);
    size = intProperty(runtime, data, "size", 0);
    return !blobId.empty() && BlobStore::instance().contains(blobId);
}

// ---------------------------------------------------------------------------------------
// BlobModule
// ---------------------------------------------------------------------------------------

BlobModule::BlobModule(std::shared_ptr<CallInvoker> jsInvoker)
    : NativeBlobModuleCxxSpec<BlobModule>(std::move(jsInvoker)) {}

jsi::Object BlobModule::getConstants(jsi::Runtime &runtime) {
    installBlobCollector(runtime);
    jsi::Object constants(runtime);
    // BOTH NULL, and that is a decision rather than an omission.
    //
    // These two are read by exactly one thing: Libraries/Blob/URL.js, which builds
    // `URL.createObjectURL`'s prefix from BLOB_URI_SCHEME and throws "Cannot create URL
    // for blob!" when it is not a string. Nothing in this port can consume such a URL -
    // platform/ImageLoader.cpp knows file, http and https, and a `blob:` URL handed to
    // this module's own transport reaches QNetworkAccessManager as an unsupported scheme.
    // Answering "blob" here would turn a loud throw into an <Image> that silently shows
    // nothing, which is the trade this whole file exists to refuse. When something here
    // can read a blob: URL, this is the line that changes.
    constants.setProperty(runtime, "BLOB_URI_SCHEME", jsi::Value::null());
    constants.setProperty(runtime, "BLOB_URI_HOST", jsi::Value::null());
    return constants;
}

void BlobModule::addNetworkingHandler(jsi::Runtime &runtime) {
    // Nothing to install: Networking::finish writes response bodies straight into the
    // store below, so there is no separate handler to register. This is called by
    // XMLHttpRequest.js at module load, which makes it the earliest moment a runtime is
    // in hand - and the collector has to be installed before the first blob is created,
    // because BlobManager reads __blobCollectorProvider once per blob.
    installBlobCollector(runtime);
}

void BlobModule::addWebSocketHandler(jsi::Runtime &runtime, double /*socketID*/) {
    // THROWS, and that is the point. platform/WebSocketModule.cpp delivers binary frames
    // as base64 strings, not as blobs, and Libraries/WebSocket/WebSocket.js:245 hands
    // whatever arrives to BlobManager.createFromOptions once binaryType is 'blob' - so
    // accepting this call would turn every binary frame into a Blob wrapping a base64
    // string that no reader can make sense of.
    //
    // Before BlobModule was registered, `ws.binaryType = 'blob'` threw an invariant from
    // BlobManager. Registering the module must not quietly downgrade that to a wrong
    // answer, so the same refusal is made here, with a message that says which platform
    // is refusing.
    throw jsi::JSError(runtime,
                       "webOS: WebSocket binaryType 'blob' is not implemented - binary "
                       "frames arrive as base64; use 'arraybuffer'");
}

void BlobModule::removeWebSocketHandler(jsi::Runtime & /*runtime*/, double /*socketID*/) {
    // Reachable only after addWebSocketHandler succeeded, which it never does. Kept
    // because WebSocket.js calls it from close() behind an `isAvailable` test.
}

void BlobModule::sendOverSocket(jsi::Runtime &runtime, jsi::Object /*blob*/,
                                double /*socketID*/) {
    throw jsi::JSError(runtime,
                       "webOS: sending a Blob over a WebSocket is not implemented - send "
                       "a string or an ArrayBuffer");
}

void BlobModule::createFromParts(jsi::Runtime &runtime, jsi::Array parts, jsi::String withId) {
    installBlobCollector(runtime);

    QByteArray joined;
    const size_t count = parts.size(runtime);
    for (size_t index = 0; index < count; ++index) {
        const auto value = parts.getValueAtIndex(runtime, index);
        if (!value.isObject()) {
            continue;
        }
        const auto part = value.asObject(runtime);
        // {data, type} where type is 'string' or 'blob' - see BlobManager.createFromParts.
        const std::string type = stringProperty(runtime, part, "type");
        const auto data = part.getProperty(runtime, "data");
        if (type == "string" && data.isString()) {
            joined += QByteArray::fromStdString(data.asString(runtime).utf8(runtime));
        } else if (type == "blob" && data.isObject()) {
            std::string blobId;
            int offset = 0;
            int size = 0;
            if (blobDataFrom(runtime, data.asObject(runtime), blobId, offset, size)) {
                joined += BlobStore::instance().slice(blobId, offset, size);
            } else {
                LOG(WARNING) << "[net] Blob part " << blobId
                             << " is not held by this process";
            }
        }
    }
    BlobStore::instance().insert(withId.utf8(runtime), joined);
}

void BlobModule::release(jsi::Runtime &runtime, jsi::String blobId) {
    BlobStore::instance().release(blobId.utf8(runtime));
}

// ---------------------------------------------------------------------------------------
// FileReaderModule
// ---------------------------------------------------------------------------------------

FileReaderModule::FileReaderModule(std::shared_ptr<CallInvoker> jsInvoker)
    : NativeFileReaderModuleCxxSpec<FileReaderModule>(std::move(jsInvoker)) {}

jsi::Value FileReaderModule::readAsDataURL(jsi::Runtime &runtime, jsi::Object data) {
    std::string blobId;
    int offset = 0;
    int size = 0;
    if (!blobDataFrom(runtime, data, blobId, offset, size)) {
        return rejected(runtime, "Blob " + blobId + " is no longer available");
    }
    std::string type = stringProperty(runtime, data, "type");
    if (type.empty()) {
        type = "application/octet-stream";
    }
    const QByteArray bytes = BlobStore::instance().slice(blobId, offset, size);
    const std::string url = "data:" + type + ";base64," + bytes.toBase64().toStdString();
    return resolved(runtime, jsi::String::createFromUtf8(runtime, url));
}

jsi::Value FileReaderModule::readAsText(jsi::Runtime &runtime, jsi::Object data,
                                        jsi::String encoding) {
    std::string blobId;
    int offset = 0;
    int size = 0;
    if (!blobDataFrom(runtime, data, blobId, offset, size)) {
        return rejected(runtime, "Blob " + blobId + " is no longer available");
    }
    const QByteArray bytes = BlobStore::instance().slice(blobId, offset, size);

    // THIS IS THE DECODE THAT ISSUE #13 IS ABOUT. `fetch(...).text()` on a Blob body
    // reaches here, and here the bytes are known to be bytes. The path fetch took before
    // this module existed decoded them one byte to one code point in JavaScript, which is
    // Latin-1 - so every accented character became two.
    //
    // QString::fromUtf8 rather than a QTextCodec lookup: QTextCodec's non-built-in codecs
    // are plugins, and a television's Qt build is not something to bet an app's text on.
    // UTF-8 and Latin-1 are what FileReader is actually asked for - React Native's
    // FileReader.readAsText defaults to 'UTF-8' and whatwg-fetch never passes anything
    // else - and anything further is refused rather than silently mis-decoded.
    QString text;
    std::string name = encoding.utf8(runtime);
    for (char &character : name) {
        character = static_cast<char>(::tolower(static_cast<unsigned char>(character)));
    }
    if (name.empty() || name == "utf-8" || name == "utf8") {
        text = QString::fromUtf8(bytes);
    } else if (name == "iso-8859-1" || name == "latin1" || name == "iso8859-1") {
        // NOT windows-1252, which differs from Latin-1 in 0x80-0x9F - the range that
        // carries the curly quotes and the em dash. Decoding it as Latin-1 would produce
        // control characters where an app expected punctuation, which is the same class
        // of quiet wrongness this whole change is about, so it is refused below instead.
        text = QString::fromLatin1(bytes);
    } else {
        return rejected(runtime, "FileReader: unsupported encoding " + name);
    }
    return resolved(runtime,
                    jsi::String::createFromUtf8(runtime, text.toUtf8().toStdString()));
}

// ---------------------------------------------------------------------------------------
// Networking
// ---------------------------------------------------------------------------------------

Networking::Networking(std::shared_ptr<CallInvoker> jsInvoker, EventSender sendEvent)
    : NativeNetworkingAndroidCxxSpec<Networking>(std::move(jsInvoker)),
      manager_(std::make_unique<QNetworkAccessManager>()),
      sendEvent_(std::move(sendEvent)) {}

Networking::~Networking() = default;

void Networking::sendRequest(jsi::Runtime &runtime, const std::string &method,
                             const std::string &url, double requestId, jsi::Array headers,
                             jsi::Object data, const std::string &responseType,
                             bool useIncrementalUpdates, double timeout,
                             bool /*withCredentials*/) {
    const int id = static_cast<int>(requestId);
    if (tracing()) {
        LOG(INFO) << "[net] " << id << " " << method << " " << url;
    }

    const size_t headerCount = headers.size(runtime);

    QNetworkRequest request{QUrl(QString::fromStdString(url))};
    // Redirects are followed, which is what an app expects of fetch and what the JS side
    // has no way to do for itself.
    request.setAttribute(QNetworkRequest::FollowRedirectsAttribute, true);

    // An array of [name, value] pairs. Anything that is not one is skipped rather than
    // trusted: this comes from JavaScript, and a header that is not a string pair is a bug
    // in an app, not a reason to take the app down.
    for (size_t index = 0; index < headerCount; ++index) {
        auto pair = headers.getValueAtIndex(runtime, index);
        if (!pair.isObject()) {
            continue;
        }
        auto entry = pair.asObject(runtime).asArray(runtime);
        if (entry.size(runtime) < 2) {
            continue;
        }
        const auto name = entry.getValueAtIndex(runtime, 0);
        const auto value = entry.getValueAtIndex(runtime, 1);
        if (name.isString() && value.isString()) {
            request.setRawHeader(QByteArray::fromStdString(name.asString(runtime).utf8(runtime)),
                                 QByteArray::fromStdString(value.asString(runtime).utf8(runtime)));
        }
    }

    // The body arrives as one of the shapes convertRequestBody produces. All of them are
    // read now; before this, only `string` was, and a FormData or a Blob became a
    // zero-byte body with no Content-Type and no complaint (issue #16).
    QByteArray payload;
    {
        const auto form = data.getProperty(runtime, "formData");
        if (form.isObject() && form.asObject(runtime).isArray(runtime)) {
            QByteArray boundary;
            payload = encodeMultipart(runtime, form.asObject(runtime).asArray(runtime), id,
                                      boundary);
            applyMultipartContentType(request, boundary, id);
        } else {
            std::string why;
            if (bytesOfShape(runtime, data, payload, why) == BodyResult::Unknown) {
                // A body that could not be built is the failure the old comment claimed to
                // report and did not. It is still sent - refusing would turn a wrong
                // upload into a broken app - but it is never silent again.
                LOG(WARNING) << "[net] " << id << " " << method << " " << url
                             << ": body dropped, " << why;
            }
            // A Blob body carries its own type, which is what a browser sends when a
            // request body is a Blob and no Content-Type was set.
            const auto blob = data.getProperty(runtime, "blob");
            if (blob.isObject() && request.rawHeader("Content-Type").isEmpty()) {
                const std::string type = stringProperty(runtime, blob.asObject(runtime), "type");
                if (!type.empty()) {
                    request.setRawHeader("Content-Type", QByteArray::fromStdString(type));
                }
            }
        }
    }

    // The QIODevice overload, not the QByteArray one. sendCustomRequest(request, verb,
    // QByteArray) arrived in Qt 5.8 and was the single symbol keeping this port off webOS
    // 4.4.2 and 4.10.0; the device overload is Qt 5.0. The buffer is parented to the reply
    // so it outlives the request exactly as long as it needs to and no longer.
    auto *body = new QBuffer();
    body->setData(payload);
    body->open(QIODevice::ReadOnly);
    QNetworkReply *reply =
            manager_->sendCustomRequest(request, QByteArray::fromStdString(method), body);
    body->setParent(reply);
    requests_.emplace(id, reply);

    // Shared with the completion handler so that finish() can tell THIS abort - the port's
    // own timeout - from an app calling xhr.abort(). Qt reports both as
    // OperationCanceledError, and XHR's timeOutError argument is only truthful for one of
    // them (issue #12).
    auto timedOut = std::make_shared<bool>(false);
    if (timeout > 0) {
        // Qt grew its own transfer timeout in 5.15, and the TVs have 5.12.
        SingleShot::call(static_cast<int>(timeout), reply, [reply, timedOut]() {
            if (reply->isRunning()) {
                *timedOut = true;
                reply->abort();
            }
        });
    }

    // Upload progress, which XMLHttpRequest turns into `xhr.upload.onprogress`. Zero
    // events arrived before this was connected, so an app could not draw an upload bar -
    // and with FormData bodies now actually being sent, that is a thing apps will want.
    QObject::connect(reply, &QNetworkReply::uploadProgress, this,
                     [this, id](qint64 sent, qint64 total) {
                         // Qt signals a final uploadProgress(0, 0) once the request is
                         // done with its device, and forwarding that walks an app's
                         // progress bar back to zero at the end of every upload. A
                         // bodyless request has nothing to report either.
                         if (total <= 0) {
                             return;
                         }
                         sendEvent_(kUploadEvent, folly::dynamic::array(id, double(sent),
                                                                       double(total)));
                     });

    QObject::connect(reply, &QNetworkReply::finished, this,
                     [this, id, reply, useIncrementalUpdates, responseType, timedOut]() {
                         finish(id, reply, useIncrementalUpdates, responseType, *timedOut);
                     });
}

void Networking::finish(int requestId, QNetworkReply *reply, bool incremental,
                        const std::string &responseType, bool timedOut) {
    requests_.erase(requestId);

    const int status =
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray payload = reply->readAll();
    const QNetworkReply::NetworkError code = reply->error();

    // WHAT COUNTS AS A FAILURE, and why it is not `error() != NoError`.
    //
    // QNetworkAccessManager sets an error code for a 404 and a 500 exactly as it does for
    // a socket that never opened, so the old test reported a perfectly successful HTTP
    // exchange carrying a 4xx as a transport failure - and XMLHttpRequest.js:421-432 takes
    // a non-empty error as "the request did not happen". `fetch(url).then(r => r.status
    // === 401 ? refresh() : ...)` could therefore never see a 401: the promise rejected
    // before `r` existed (issue #12).
    //
    // A non-zero HttpStatusCodeAttribute means the server answered, whatever it answered
    // with. The three exceptions are errors that can strike AFTER the status line, where a
    // status is not evidence the body is complete: a truncated response is a failure even
    // though 200 arrived. All three enumerators are Qt 5.0, which the firmware floor
    // requires - see platform/TextSupport.cpp's header for what happens when they are not.
    const bool answered = status != 0;
    const bool transportFailure = code == QNetworkReply::TimeoutError ||
                                  code == QNetworkReply::OperationCanceledError ||
                                  code == QNetworkReply::RemoteHostClosedError;
    const bool failed = code != QNetworkReply::NoError && (!answered || transportFailure);

    const std::string error = failed ? reply->errorString().toStdString() : std::string();

    // XHR's timeOutError argument, and the whole of it. `timedOut` is the SingleShot in
    // sendRequest having fired, which is this port's own transfer timeout; TimeoutError is
    // Qt's own, from the connect phase. An app calling xhr.abort() also produces
    // OperationCanceledError and must NOT be reported as a timeout, which is why the flag
    // exists rather than a test on the error code alone.
    const bool timeOutError = failed && (timedOut || code == QNetworkReply::TimeoutError);

    // A failure says so whatever the tracing is set to: an app that gets no answer needs a
    // reason in the log, and there is one line of it per failed request rather than per
    // request. A successful transfer is traffic, not news - and a 404 is now a successful
    // transfer, which is the point of the change above.
    if (failed) {
        LOG(ERROR) << "[net] " << requestId << " " << qPrintable(reply->url().toString())
                   << " failed: " << reply->errorString().toStdString();
    } else if (tracing()) {
        // The blob count is here because it is the only place a leak would show: a
        // response blob is freed by Hermes finalizing the collector, not by any call, so
        // "does this number plateau" is the question, and it is asked once per request.
        LOG(INFO) << "[net] " << requestId << " <- " << status << ", "
                  << int(payload.size()) << " bytes ("
                  << int(BlobStore::instance().count()) << " blob(s), "
                  << int(BlobStore::instance().bytes() / 1024) << " KB held)";
    }

    // 200 stands in only when nothing went wrong and no status was set, which is what a
    // non-HTTP scheme does. A failed request reports the status it really has - 0 - rather
    // than a 200 nobody sent.
    const int reportedStatus = (status == 0 && !failed) ? 200 : status;

    // The order matters: JavaScript builds the response from the header event, then the
    // body, then completes. Sending them out of order loses the body.
    sendEvent_(kResponseEvent,
               folly::dynamic::array(requestId, reportedStatus, headersOf(reply),
                                     reply->url().toString().toStdString()));

    // responseType decides how the body travels, and getting it wrong is not a subtle
    // failure: 'base64' is what XMLHttpRequest asks for when JavaScript wanted an
    // arraybuffer, and sending plain text there produces "Invalid string. Length must be
    // a multiple of 4" from inside base64-js, several layers away from anything that
    // mentions the network.
    //
    // 'blob' is the one fetch actually asks for now that BlobModule is registered: the
    // bytes stay here and JavaScript gets a handle, which is what stops the Latin-1
    // decode described in BlobStore's note. The payload is stored even for an empty body,
    // because XMLHttpRequest.js only takes the `response === ''` shortcut when the
    // response event never arrived.
    folly::dynamic bodyValue;
    if (responseType == "blob") {
        folly::dynamic blob = folly::dynamic::object();
        blob["blobId"] = BlobStore::instance().insert(payload);
        blob["offset"] = 0;
        blob["size"] = static_cast<int64_t>(payload.size());
        blob["type"] = mimeTypeOf(reply);
        bodyValue = std::move(blob);
    } else if (responseType == "text") {
        bodyValue = payload.toStdString();
    } else {
        bodyValue = payload.toBase64().toStdString();
    }
    // A blob NEVER travels on the incremental event, whatever the request asked for.
    // XMLHttpRequest.js's __didReceiveIncrementalData APPENDS - `this._response +=
    // responseText` - which for the object a blob response is means string concatenation
    // and "[object Object][object Object]". __didReceiveData assigns instead. The whole
    // body is delivered in one event here either way, so the incremental flag was never
    // describing anything true about this transport; for a blob it would be actively
    // wrong. Both listeners are registered by XMLHttpRequest.js unconditionally, so
    // choosing the other event costs nothing.
    //
    // progress and total are read only by __didReceiveIncrementalData, which turns them
    // into a `progress` event on the request; passing them means `lengthComputable` is
    // true rather than the `undefined >= 0` that two missing arguments produced.
    // __didReceiveData ignores them.
    const bool incrementalHere = incremental && responseType != "blob";
    sendEvent_(incrementalHere ? kIncrementalDataEvent : kDataEvent,
               folly::dynamic::array(requestId, std::move(bodyValue),
                                     static_cast<int64_t>(payload.size()),
                                     static_cast<int64_t>(payload.size())));

    sendEvent_(kCompleteEvent, folly::dynamic::array(requestId, error, timeOutError));

    reply->deleteLater();
}

void Networking::abortRequest(jsi::Runtime & /*runtime*/, double requestId) {
    auto found = requests_.find(static_cast<int>(requestId));
    if (found != requests_.end()) {
        found->second->abort();
    }
}

void Networking::clearCookies(jsi::Runtime &runtime, jsi::Function callback) {
    // No cookie jar is configured, so there is nothing to clear - and saying so truthfully
    // is better than reporting success.
    callback.call(runtime, jsi::Value(false));
}

void Networking::addListener(jsi::Runtime & /*runtime*/, const std::string & /*eventName*/) {}

void Networking::removeListeners(jsi::Runtime & /*runtime*/, double /*count*/) {}

}  // namespace facebook::react::webos
