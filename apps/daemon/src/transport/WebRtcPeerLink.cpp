#include "transport/WebRtcPeerLink.h"
#include "transport/SelectedPath.h"

#include <QDebug>
#include <QJsonObject>
#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <optional>
#include <rtc/rtc.hpp>
#include <utility>
#include <vector>

namespace faifocode::daemon::transport {
namespace {
// Received messages that may wait for the link's thread. The link reads no more from SCTP while
// that many do, which closes the peer's send window.
constexpr int queueLimit = 64;

// Only SHA-2 digests of at least 256 bits are accepted as an expected fingerprint.
QString fingerprintText(const rtc::CertificateFingerprint& value) {
    using Algorithm = rtc::CertificateFingerprint::Algorithm;
    if (!value.isValid() ||
        (value.algorithm != Algorithm::Sha256 && value.algorithm != Algorithm::Sha384 &&
         value.algorithm != Algorithm::Sha512))
        return {};
    return QString::fromStdString(
               rtc::CertificateFingerprint::AlgorithmIdentifier(value.algorithm)) +
           QLatin1Char(' ') + QString::fromStdString(value.value).toUpper();
}
} // namespace

struct WebRtcPeerLink::Impl {
    enum class Role { None, Answerer, Offerer };
    struct Delivery {
        std::mutex mutex;
        WebRtcPeerLink* owner{nullptr};
        std::atomic<int> pending{0}; // received messages the Qt thread has not taken yet
        std::atomic<bool> closing{false};
        std::atomic<int> channels{0};
        std::atomic<bool> oversized{false};
    };
    std::shared_ptr<Delivery> delivery = std::make_shared<Delivery>();
    std::shared_ptr<rtc::PeerConnection> peer;
    std::array<std::shared_ptr<rtc::DataChannel>, 3> channels;
    bool open{false};
    bool stopped{false};
    bool iceConnected{false};
    bool iceFailed{false};
    SelectedPathDecision pathDecision;
    Role role{Role::None};
    QString localFingerprint;
    // Offerer only: the caller's expected fingerprint, checked against the answer and then
    // against the certificate DTLS actually verified before any frame passes either way.
    QString expectedFingerprint;
    bool answered{false};
    bool verified{false};
    std::vector<rtc::Candidate> pendingCandidates;

    bool trusted(WebRtcPeerLink* owner) {
        if (role != Role::Offerer || verified)
            return true;
        QString actual;
        try {
            if (peer && answered)
                actual = fingerprintText(peer->remoteFingerprint());
        } catch (const std::exception&) {
        }
        if (actual.isEmpty() || actual != expectedFingerprint) {
            owner->closeFor("untrusted_fingerprint");
            return false;
        }
        verified = true;
        return true;
    }

    // Both roles use the same bounded configuration. Returns nothing for refused ICE servers.
    std::optional<rtc::Configuration> configuration(const QJsonArray& iceServers) const {
        rtc::Configuration config;
        // No library thread waits for the Qt thread: this one may itself wait for them.
        config.receiveGate = [state = delivery] {
            return state->closing || state->pending < queueLimit;
        };
        config.disableFingerprintVerification = false;
        config.maxMessageSize = FrameCodec::messageLimit;
        if (iceServers.size() > 8)
            return std::nullopt;
        for (const auto& value : iceServers) {
            const auto server = value.toObject();
            auto urls = server.value("urls").toArray();
            if (server.value("urls").isString())
                urls = QJsonArray{server.value("urls")};
            if (urls.size() > 8)
                return std::nullopt;
            for (const auto& url : urls) {
                const auto text = url.toString();
                if (text.size() > 2048 || (!text.startsWith("stun:") && !text.startsWith("turn:")))
                    continue; // libjuice supports UDP only; the relay supplies host-specific URLs.
                rtc::IceServer ice(text.toStdString());
                ice.username = server.value("username").toString().toStdString();
                ice.password = server.value("credential").toString().toStdString();
                config.iceServers.push_back(std::move(ice));
            }
        }
        return config;
    }

    // Connection-level callbacks shared by both roles. Each only enqueues onto the Qt thread.
    void wire() {
        const auto state = delivery;
        peer->onLocalDescription([state](rtc::Description description) {
            const auto sdp = QString::fromStdString(std::string(description));
            const auto own = description.fingerprint();
            const auto print = own ? fingerprintText(*own) : QString();
            post(state, [sdp, print](auto* target) {
                target->impl_->localFingerprint = print;
                emit target->localDescription(sdp);
            });
        });
        peer->onLocalCandidate([state](rtc::Candidate candidate) {
            const auto text = QString::fromStdString(std::string(candidate));
            const auto mid = QString::fromStdString(candidate.mid());
            post(state, [text, mid](auto* target) { emit target->localCandidate(text, mid); });
        });
        peer->onGatheringStateChange([state](rtc::PeerConnection::GatheringState value) {
            if (value == rtc::PeerConnection::GatheringState::Complete)
                post(state, [](auto* target) { emit target->localCandidate({}, {}); });
        });
        peer->onStateChange([state](rtc::PeerConnection::State value) {
            if (value == rtc::PeerConnection::State::Failed) {
                // Reported after the ICE failure that caused it; without one, DTLS or SCTP failed.
                post(state, [](auto* target) {
                    target->closeFor(target->impl_->iceFailed ? "ice_failed" : "connection_failed");
                });
            } else if (value == rtc::PeerConnection::State::Closed) {
                post(state, [](auto* target) { target->closeFor("connection_closed"); });
            }
        });
        peer->onIceStateChange([state](rtc::PeerConnection::IceState value) {
            post(state, [value](auto* target) {
                auto& impl = *target->impl_;
                const bool connected = value == rtc::PeerConnection::IceState::Connected ||
                                       value == rtc::PeerConnection::IceState::Completed;
                if (connected && impl.open)
                    impl.reportPath(target, !impl.iceConnected,
                                    value == rtc::PeerConnection::IceState::Completed);
                impl.iceConnected = connected;
                impl.iceFailed = value == rtc::PeerConnection::IceState::Failed;
            });
        });
    }

    void reportPath(WebRtcPeerLink* owner, bool reopened, bool completed = false) {
        rtc::Candidate local, remote;
        auto localType = rtc::Candidate::Type::Unknown;
        auto remoteType = rtc::Candidate::Type::Unknown;
        try {
            if (peer && peer->getSelectedCandidatePair(&local, &remote)) {
                localType = local.type();
                remoteType = remote.type();
            }
        } catch (const std::exception&) {
            // Native exceptions can contain private candidate data. Do not log them.
        }
        const bool changed = pathDecision.logged && completed && !reopened;
        if (!pathDecision.shouldLog(localType, remoteType, reopened, completed))
            return;
        qInfo().noquote() << selectedPathLog(localType, remoteType, owner->diagnosticEpoch(),
                                             reopened, QDateTime::currentDateTimeUtc(), changed);
    }

    // Taking the mutex only protects the short enqueue operation against destruction. Queued
    // callbacks are cancelled by Qt.
    static void post(const std::shared_ptr<Delivery>& state,
                     std::function<void(WebRtcPeerLink*)> fn) {
        std::lock_guard lock(state->mutex);
        if (!state->owner)
            return;
        QMetaObject::invokeMethod(
            state->owner,
            [state, fn = std::move(fn)] {
                auto* owner = state->owner; // Qt thread owns pointer mutation/destruction.
                if (owner && !owner->impl_->stopped)
                    fn(owner);
            },
            Qt::QueuedConnection);
    }
    static void postReady(const std::shared_ptr<Delivery>& state) {
        post(state, [](auto* target) {
            auto& impl = *target->impl_;
            if (!impl.open && std::all_of(impl.channels.begin(), impl.channels.end(),
                                          [](const auto& ch) { return ch && ch->isOpen(); })) {
                if (!impl.trusted(target))
                    return;
                impl.open = true;
                impl.reportPath(target, false);
                emit target->opened();
            }
        });
    }
    // Checks a channel and gives it its callbacks, on the thread that announced it, so that the
    // library keeps nothing it received uncounted. Returns its index, or -1 for a refused one.
    static int bind(const std::shared_ptr<Delivery>& state, rtc::DataChannel& channel) {
        const auto label = channel.label();
        const int index = label == "control" ? 0 : label == "events" ? 1 : label == "bulk" ? 2 : -1;
        const auto reliability = channel.reliability();
        if (index < 0 || reliability.unordered || reliability.maxPacketLifeTime ||
            reliability.maxRetransmits) {
            channel.close(); // nothing it still receives is kept
            return -1;
        }
        channel.onOpen([state] { postReady(state); });
        channel.onClosed(
            [state] { post(state, [](auto* target) { target->closeFor("channel_closed"); }); });
        channel.setBufferedAmountLowThreshold(64 * 1024);
        channel.onBufferedAmountLow(
            [state] { post(state, [](auto* target) { emit target->writable(); }); });
        channel.onMessage([state, index](rtc::message_variant message) {
            const bool binary = std::holds_alternative<rtc::binary>(message);
            const auto size = std::visit([](const auto& bytes) { return bytes.size(); }, message);
            if (size > size_t(FrameCodec::messageLimit)) {
                // Only one close notification for this can be pending at a time.
                if (!state->oversized.exchange(true))
                    post(state, [](auto* target) { target->closeFor("message_too_large"); });
                return;
            }
            if (state->closing)
                return;
            ++state->pending; // before this thread asks the gate for more
            const auto bytes = std::visit(
                [](const auto& data) {
                    return QByteArray(reinterpret_cast<const char*>(data.data()),
                                      qsizetype(data.size()));
                },
                message);
            post(state, [state, index, bytes, binary](auto* target) {
                if (state->pending.fetch_sub(1) == queueLimit && target->impl_->peer)
                    target->impl_->peer->resumeReceive();
                if (!target->impl_->trusted(target))
                    return;
                emit target->received(static_cast<Channel>(index), bytes, binary);
            });
        });
        return index;
    }
    // Takes a bound channel into the link, on the Qt thread.
    void keep(WebRtcPeerLink* owner, int index, const std::shared_ptr<rtc::DataChannel>& channel) {
        if (index < 0 || channels[size_t(index)]) {
            channel->close();
            owner->closeFor("unexpected_channel");
            return;
        }
        channels[size_t(index)] = channel;
        postReady(delivery); // it may have opened before the link held it
    }
};

WebRtcPeerLink::WebRtcPeerLink(QObject* parent)
    : PeerLink(parent), impl_(std::make_unique<Impl>()) {
    impl_->delivery->owner = this;
}

WebRtcPeerLink::~WebRtcPeerLink() {
    {
        std::lock_guard lock(impl_->delivery->mutex);
        impl_->delivery->owner = nullptr;
    }
    close();
}

bool WebRtcPeerLink::answer(const QString& offer, const QJsonArray& iceServers) {
    if (impl_->peer || impl_->stopped || offer.toUtf8().size() > 16 * 1024)
        return false;
    try {
        auto config = impl_->configuration(iceServers);
        if (!config)
            return false;
        const auto state = impl_->delivery;
        impl_->role = Impl::Role::Answerer;
        impl_->peer = std::make_shared<rtc::PeerConnection>(*config);
        impl_->wire();
        impl_->peer->onDataChannel([state](std::shared_ptr<rtc::DataChannel> channel) {
            if (state->channels.fetch_add(1) >= 3) {
                channel->close();
                if (state->channels.load() == 4)
                    Impl::post(state, [](auto* target) { target->closeFor("unexpected_channel"); });
                return;
            }
            const int index = Impl::bind(state, *channel);
            Impl::post(state, [index, channel](auto* target) {
                target->impl_->keep(target, index, channel);
            });
        });
        impl_->peer->setRemoteDescription(rtc::Description(offer.toStdString(), "offer"));
        return true;
    } catch (const std::exception&) {
        // Native exception messages can contain IPs, SDP or credentials. Never log them.
        closeFor("invalid_description");
        return false;
    }
}

bool WebRtcPeerLink::offer(const QJsonArray& iceServers) {
    if (impl_->peer || impl_->stopped)
        return false;
    try {
        auto config = impl_->configuration(iceServers);
        if (!config)
            return false;
        // One explicit offer after all three channels exist, not one per channel.
        config->disableAutoNegotiation = true;
        const auto state = impl_->delivery;
        impl_->role = Impl::Role::Offerer;
        impl_->peer = std::make_shared<rtc::PeerConnection>(*config);
        impl_->wire();
        // The answering side never opens channels of its own.
        impl_->peer->onDataChannel([state](std::shared_ptr<rtc::DataChannel> channel) {
            channel->close();
            Impl::post(state, [](auto* target) { target->closeFor("unexpected_channel"); });
        });
        for (const char* label : {"control", "events", "bulk"}) {
            const auto channel = impl_->peer->createDataChannel(label);
            impl_->keep(this, Impl::bind(state, *channel), channel);
            if (impl_->stopped)
                return false;
        }
        impl_->peer->setLocalDescription(rtc::Description::Type::Offer);
        return true;
    } catch (const std::exception&) {
        closeFor("offer_failed");
        return false;
    }
}

bool WebRtcPeerLink::acceptAnswer(const QString& answer, const QString& expectedRemoteFingerprint) {
    if (impl_->role != Impl::Role::Offerer || impl_->answered || impl_->stopped)
        return false;
    const auto expected = normalizedFingerprint(expectedRemoteFingerprint);
    const auto refuse = [this] {
        closeFor("answer_refused");
        return false;
    };
    if (expected.isEmpty() || answer.toUtf8().size() > 16 * 1024)
        return refuse();
    try {
        rtc::Description description(answer.toStdString(), "answer");
        const auto offered = description.fingerprint();
        // Refused before the answer is applied, so ICE and DTLS never start with that peer.
        if (!offered || fingerprintText(*offered) != expected)
            return refuse();
        impl_->expectedFingerprint = expected;
        impl_->answered = true;
        impl_->peer->setRemoteDescription(std::move(description));
        for (auto& pending : std::exchange(impl_->pendingCandidates, {}))
            impl_->peer->addRemoteCandidate(std::move(pending));
        return true;
    } catch (const std::exception&) {
        // Native exception messages can contain IPs, SDP or credentials. Never log them.
        return refuse();
    }
}

bool WebRtcPeerLink::candidate(const QString& candidate, const QString& mid) {
    if (!impl_->peer || impl_->stopped || candidate.size() > 1024 || mid.size() > 64)
        return false;
    if (candidate.isEmpty())
        return true;
    try {
        rtc::Candidate remote(candidate.toStdString(), mid.toStdString());
        // An offerer may hear candidates before the answer; keep a bounded few until then.
        if (impl_->role == Impl::Role::Offerer && !impl_->answered) {
            if (impl_->pendingCandidates.size() >= 32)
                return false;
            impl_->pendingCandidates.push_back(std::move(remote));
            return true;
        }
        impl_->peer->addRemoteCandidate(std::move(remote));
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

bool WebRtcPeerLink::send(const Packet& packet) {
    const auto& channel = impl_->channels.at(size_t(packet.channel));
    if (impl_->stopped || !channel || !channel->isOpen())
        return false;
    // The offerer sends nothing before the peer's certificate matched the expected fingerprint.
    if (impl_->role == Impl::Role::Offerer && !impl_->open)
        return false;
    try {
        if (packet.binary)
            channel->send(reinterpret_cast<const std::byte*>(packet.bytes.constData()),
                          size_t(packet.bytes.size()));
        else
            channel->send(packet.bytes.toStdString());
        // libdatachannel false means accepted into its send buffer, not rejected.
        return true;
    } catch (const std::exception&) {
        closeFor("send_failed");
        return false;
    }
}

QString WebRtcPeerLink::localFingerprint() const { return impl_->localFingerprint; }

QString WebRtcPeerLink::normalizedFingerprint(const QString& fingerprint) {
    const auto parts = fingerprint.trimmed().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (parts.size() != 2 || parts.at(1).size() > 256)
        return {};
    using Algorithm = rtc::CertificateFingerprint::Algorithm;
    const auto name = parts.at(0).toLower().toStdString();
    for (const auto algorithm : {Algorithm::Sha256, Algorithm::Sha384, Algorithm::Sha512})
        if (name == rtc::CertificateFingerprint::AlgorithmIdentifier(algorithm))
            return fingerprintText({algorithm, parts.at(1).toStdString()});
    return {};
}

int WebRtcPeerLink::queuedMessages() const { return impl_->delivery->pending; }

quint64 WebRtcPeerLink::buffered(Channel channel) const {
    const auto& ch = impl_->channels.at(size_t(channel));
    return ch ? ch->bufferedAmount() : 0;
}

void WebRtcPeerLink::close() { closeFor("closed_here"); }

void WebRtcPeerLink::closeFor(const char* reason) {
    if (std::exchange(impl_->stopped, true))
        return;
    noteCloseReason(QString::fromLatin1(reason));
    // The library's own close finishes only while it reads from SCTP, so a full link reads on
    // and drops what arrives.
    impl_->delivery->closing = true;
    if (impl_->peer) {
        impl_->peer->close();
        impl_->peer->resumeReceive();
    }
    emit closed();
}
} // namespace faifocode::daemon::transport
