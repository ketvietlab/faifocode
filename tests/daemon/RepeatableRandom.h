// Repeatable OpenSSL randomness, for shared vectors that come out the same every time.
#pragma once
#define OPENSSL_SUPPRESS_DEPRECATED // RAND_METHOD

#include <QByteArray>
#include <QCryptographicHash>
#include <QString>

#include <openssl/rand.h>

#include <algorithm>

// While one is alive, OpenSSL's random bytes are SHA-256 of a label and a counter. Each envelope
// has its own label, so adding one leaves the others as they are.
class RepeatableRandom final {
  public:
    explicit RepeatableRandom(const QString& label) {
        label_ = label.toUtf8();
        counter_ = 0;
        static const RAND_METHOD method{nullptr, bytes, nullptr, nullptr, bytes, ready};
        RAND_set_rand_method(&method);
    }
    ~RepeatableRandom() { RAND_set_rand_method(nullptr); }
    Q_DISABLE_COPY_MOVE(RepeatableRandom)

  private:
    static int ready() { return 1; }
    static int bytes(unsigned char* target, const int size) {
        for (int written = 0; written < size;) {
            const auto block = QCryptographicHash::hash(
                label_ + ':' + QByteArray::number(counter_++), QCryptographicHash::Sha256);
            const int part = std::min(size - written, int(block.size()));
            std::copy_n(block.constData(), part, target + written);
            written += part;
        }
        return 1;
    }
    static inline QByteArray label_;
    static inline int counter_{0};
};
